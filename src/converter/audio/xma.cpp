#include "audio/xma.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>

#include "audio/miniz.h"

namespace fs = std::filesystem;

namespace pop::audio {

namespace {

std::mutex g_mu;
std::string g_exe;       // full path of vgmstream-cli.exe once found

bool try_dir(const fs::path& d) {
    std::error_code ec;
    fs::path exe = fs::is_regular_file(d, ec) ? d : d / "vgmstream-cli.exe";
    if (!fs::is_regular_file(exe, ec)) return false;
    g_exe = fs::absolute(exe).string();
    return true;
}

bool unpack_embedded() {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(106), MAKEINTRESOURCEW(10));
    if (!res) return false;
    HGLOBAL mem = LoadResource(nullptr, res);
    const DWORD bytes = SizeofResource(nullptr, res);
    if (!mem || !bytes) return false;
    const void* data = LockResource(mem);
    if (!data) return false;

    fs::path target;
    PWSTR appdata = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appdata))) {
        target = fs::path(appdata) / "reEnergized" / "vgmstream";
        CoTaskMemFree(appdata);
    } else {
        target = fs::temp_directory_path() / "reEnergized_vgmstream";
    }

    std::error_code ec;
    fs::create_directories(target, ec);
    fs::path exe = target / "vgmstream-cli.exe";

    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, data, bytes, 0)) return false;

    const mz_uint num_files = mz_zip_reader_get_num_files(&zip);
    bool complete = num_files > 0;
    for (mz_uint i = 0; i < num_files && complete; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st)) { complete = false; break; }
        if (mz_zip_reader_is_file_a_directory(&zip, i)) continue;
        complete = fs::is_regular_file(target / st.m_filename, ec) && fs::file_size(target / st.m_filename, ec) == st.m_uncomp_size;
    }

    if (complete) {
        mz_zip_reader_end(&zip);
        g_exe = fs::absolute(exe).string();
        return true;
    }

    for (mz_uint i = 0; i < num_files; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st)) continue;
        if (mz_zip_reader_is_file_a_directory(&zip, i)) continue;
        fs::path out_file = target / st.m_filename;
        mz_zip_reader_extract_to_file(&zip, i, out_file.string().c_str(), 0);
    }
    mz_zip_reader_end(&zip);

    if (fs::is_regular_file(exe, ec)) {
        g_exe = fs::absolute(exe).string();
        return true;
    }
    return false;
}

void locate_default() {
    if (!g_exe.empty()) return;
    if (const char* e = std::getenv("POP2K8_VGMSTREAM"))
        if (try_dir(e)) return;
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n) {
        fs::path here = fs::path(std::string(buf, n)).parent_path();
        if (try_dir(here / "vgmstream")) return;
        if (try_dir(here)) return;
    }
    unpack_embedded();
}

fs::path make_temp_dir() {
    static std::atomic<unsigned> counter{0};
    fs::path d = fs::temp_directory_path() / ("pop2k8conv_vgm_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(counter++));
    fs::create_directories(d);
    return d;
}

bool run(const std::string& exe, const std::string& args, const fs::path& cwd) {
    std::string cmd = "\"" + exe + "\" " + args;
    STARTUPINFOA si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE nul = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_WRITE | FILE_SHARE_READ, &sa, OPEN_EXISTING, 0, nullptr);
    si.hStdOutput = nul;
    si.hStdError = nul;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<char> line(cmd.begin(), cmd.end());
    line.push_back(0);
    BOOL ok = CreateProcessA(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, cwd.string().c_str(), &si, &pi);
    if (!ok) { if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul); return false; }
    WaitForSingleObject(pi.hProcess, 10 * 60 * 1000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    return code == 0;
}

std::optional<XmaDecoded> read_wav(const fs::path& p) {
    FILE* f = nullptr;
    if (fopen_s(&f, p.string().c_str(), "rb") != 0 || !f) return std::nullopt;
    Bytes b;
    uint8_t chunk[1 << 16];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) b.insert(b.end(), chunk, chunk + n);
    fclose(f);
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0) return std::nullopt;
    XmaDecoded d;
    size_t pos = 12;
    bool have_fmt = false;
    while (pos + 8 <= b.size()) {
        uint32_t sz = uint32_t(b[pos + 4]) | (uint32_t(b[pos + 5]) << 8) | (uint32_t(b[pos + 6]) << 16) | (uint32_t(b[pos + 7]) << 24);
        const uint8_t* c = b.data() + pos + 8;
        size_t avail = std::min<size_t>(sz, b.size() - pos - 8);
        if (!std::memcmp(b.data() + pos, "fmt ", 4) && avail >= 16) {
            uint16_t bits = uint16_t(c[14] | (c[15] << 8));
            d.ch = c[2] | (c[3] << 8);
            d.rate = int(uint32_t(c[4]) | (uint32_t(c[5]) << 8) | (uint32_t(c[6]) << 16) | (uint32_t(c[7]) << 24));
            if (bits != 16) return std::nullopt;
            have_fmt = true;
        } else if (!std::memcmp(b.data() + pos, "data", 4)) {
            if (!have_fmt || d.ch < 1) return std::nullopt;
            size_t samples = avail / 2;
            samples -= samples % size_t(d.ch);
            d.pcm.resize(samples);
            std::memcpy(d.pcm.data(), c, samples * 2);
            return d;
        }
        pos += 8 + size_t(sz) + (sz & 1);
    }
    return std::nullopt;
}

}  // namespace

bool set_vgmstream(const std::string& dir_or_exe) {
    std::lock_guard<std::mutex> lk(g_mu);
    return try_dir(dir_or_exe);
}

bool vgmstream_available() {
    std::lock_guard<std::mutex> lk(g_mu);
    locate_default();
    return !g_exe.empty();
}

std::string vgmstream_path() {
    std::lock_guard<std::mutex> lk(g_mu);
    locate_default();
    return g_exe;
}

std::optional<XmaDecoded> vgmstream_decode(const Bytes& record, const Bytes& companion) {
    std::string exe = vgmstream_path();
    if (exe.empty() || record.size() < 0x48 || companion.size() < 0x28) return std::nullopt;
    auto be = [&](const Bytes& b, size_t o) { return (uint32_t(b[o]) << 24) | (uint32_t(b[o + 1]) << 16) | (uint32_t(b[o + 2]) << 8) | b[o + 3]; };
    uint32_t rid = be(record, 0x28), cid = be(record, 0x44);
    fs::path dir = make_temp_dir();
    auto name = [&](uint32_t id) { char t[32]; std::snprintf(t, sizeof t, "%08x.bao", id); return dir / t; };
    auto put = [&](const fs::path& p, const Bytes& d) {
        FILE* f = nullptr;
        if (fopen_s(&f, p.string().c_str(), "wb") != 0 || !f) return false;
        fwrite(d.data(), 1, d.size(), f);
        fclose(f);
        return true;
    };
    std::optional<XmaDecoded> out;
    if (put(name(rid), record) && (cid == rid || put(name(cid), companion))) {
        fs::path wav = dir / "out.wav";
        // vgmstream-cli loads its codec DLLs from its own folder
        bool ran = false;
        for (int attempt = 0; attempt < 6 && !out; ++attempt) {   // retries ride out start-up failures when many run at once
            if (attempt) Sleep(250 * attempt);
            ran = run(exe, "-o \"" + wav.string() + "\" \"" + name(rid).string() + "\"", fs::path(exe).parent_path());
            if (ran) out = read_wav(wav);
        }
        if (!out && std::getenv("POP2K8_XMALOG"))
            std::fprintf(stderr, "vgmstream failed: record %08x companion %08x (%s)\n", rid, cid, ran ? "no usable wav" : "tool failed");
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
    return out;
}

namespace {
// raw XMA1 data (stream.size() - start bytes of packets at `start`) through vgmstream with a TXTH sidecar
std::optional<XmaDecoded> decode_xma1_txth(const Bytes& stream, size_t start, int channels, int rate, size_t samples) {
    std::string exe = vgmstream_path();
    if (exe.empty() || stream.size() <= start) return std::nullopt;
    fs::path dir = make_temp_dir();
    fs::path bin = dir / "stream.bin", txth = dir / "stream.bin.txth", wav = dir / "out.wav";
    auto put = [&](const fs::path& p, const void* d, size_t n) {
        FILE* f = nullptr;
        if (fopen_s(&f, p.string().c_str(), "wb") != 0 || !f) return false;
        fwrite(d, 1, n, f);
        fclose(f);
        return true;
    };
    char t[256];
    int n = std::snprintf(t, sizeof t, "codec = XMA1\r\nchannels = %d\r\nsample_rate = %d\r\nstart_offset = %zu\r\ndata_size = %zu\r\nnum_samples = %zu\r\n",
                          channels, rate, start, stream.size() - start, samples);
    std::optional<XmaDecoded> out;
    if (put(bin, stream.data(), stream.size()) && put(txth, t, size_t(n))) {
        for (int attempt = 0; attempt < 6 && !out; ++attempt) {
            if (attempt) Sleep(250 * attempt);
            if (run(exe, "-o \"" + wav.string() + "\" \"" + bin.string() + "\"", fs::path(exe).parent_path())) out = read_wav(wav);
        }
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
    return out;
}
}  // namespace

std::optional<XmaDecoded> vgmstream_decode_xma1_stream(const Bytes& stream, int channels, int rate, size_t samples) {
    // after the 32-byte XMAWAVEFORMAT comes a seek table (the remainder), then whole 2048-byte XMA packets
    if (stream.size() <= 32) return std::nullopt;
    return decode_xma1_txth(stream, 32 + (stream.size() - 32) % 2048, channels, rate, samples);
}

std::optional<XmaDecoded> vgmstream_decode_xma1_raw(const Bytes& data, int channels, int rate, size_t samples) {
    return decode_xma1_txth(data, data.size() % 2048, channels, rate, samples);
}

}  // namespace pop::audio
