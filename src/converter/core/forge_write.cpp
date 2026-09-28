#include "core/forge_write.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>

namespace pop {

static size_t align800(size_t x) { return (x + 0x7ff) & ~size_t(0x7ff); }

void write_converted_forge(const ForgeFile& src, std::map<size_t, Bytes>& converted, const std::string& out_path) {
    const auto& ents = src.entries();
    std::map<std::string, uint32_t> new_payload;         // name -> payloadSize (last entry wins)
    std::vector<std::string> new_payload_order;          // dict insertion order
    std::map<size_t, uint32_t> new_payload_by_idx;
    for (const auto& e : ents) {
        const Bytes& rep = converted.at(e.idx);
        if (rep.size() >= 0x1b8 && std::memcmp(rep.data(), "FILEDATA", 8) == 0) {
            uint32_t ps = rd32(rep, 0x187 + 4);
            new_payload_by_idx[e.idx] = ps;
            if (e.has_name && !e.name.empty()) {
                if (!new_payload.count(e.name)) new_payload_order.push_back(e.name);
                new_payload[e.name] = ps;
            }
        }
    }
    uint64_t container_end = UINT64_MAX;
    for (const auto& e : ents) if (e.offset) container_end = std::min(container_end, e.offset);
    Bytes buf = src.read_at(0, container_end);
    // 1. payloadSize in the container metadata table, found by name needle (first match)
    for (auto& nm : new_payload_order) {
        uint32_t ps = new_payload[nm];
        std::string needle = nm;
        needle.push_back('\0');
        auto it = std::search(buf.begin(), buf.end(), needle.begin(), needle.end());
        if (it == buf.end()) continue;
        size_t idx = static_cast<size_t>(it - buf.begin());
        if (idx < 44) continue;
        set32(buf, idx - 44, nm == "Game Bootstrap" ? ps + 0x1B8 : ps);
    }
    // 2. layout: entries appended 0x800-aligned after the container region
    size_t cur = align800(buf.size());
    size_t container_padded = cur;
    std::map<size_t, uint64_t> new_off;
    for (const auto& e : ents) {
        size_t n = converted.at(e.idx).size();
        if (n == 0) { new_off[e.idx] = 0; continue; }
        new_off[e.idx] = cur;
        cur = align800(cur + n);
    }
    // 3. offsets + sizes in the index (all inside the container region)
    buf.resize(container_padded, 0);
    uint64_t header_base = src.index_off() + 4, table_base = src.index_off() + 0x70;
    for (const auto& e : ents) {
        uint64_t off = new_off[e.idx];
        if (e.header_reloff >= 0) set32(buf, header_base + e.header_reloff, static_cast<uint32_t>(off));
        else set64(buf, table_base + uint64_t(e.table_index) * 16 + 8, off);
        auto ps = new_payload_by_idx.find(e.idx);
        if (ps != new_payload_by_idx.end()) {
            std::optional<uint64_t> size_pos;
            if (e.table_index < 0) {
                if (!(e.has_name && e.name == "GlobalMetaFile")) size_pos = table_base + 0 * 16 + 4;
            } else {
                size_pos = table_base + uint64_t(e.table_index + 1) * 16 + 4;
            }
            if (size_pos && *size_pos + 4 <= buf.size()) {
                uint32_t target = (e.has_name && e.name == "Game Bootstrap") ? ps->second + 0x1B8 : ps->second;
                set32(buf, *size_pos, target);
            }
        }
    }
    // 4. stream it out: container, entries (freed as written), 1 MB trailing pad
    FILE* f = nullptr;
    if (fopen_s(&f, out_path.c_str(), "wb") != 0 || !f) throw FormatError("cannot create " + out_path);
    auto put = [&](const uint8_t* p, size_t n) {
        if (n && fwrite(p, 1, n, f) != n) { fclose(f); throw FormatError("short write on " + out_path); }
    };
    put(buf.data(), buf.size());
    static const Bytes zeros(0x100000, 0);
    size_t pos = buf.size();
    for (const auto& e : ents) {
        Bytes& rep = converted.at(e.idx);
        if (rep.empty()) continue;
        put(rep.data(), rep.size());
        pos += rep.size();
        size_t pad = align800(pos) - pos;
        put(zeros.data(), pad);
        pos += pad;
        Bytes().swap(rep);
    }
    put(zeros.data(), zeros.size());
    fclose(f);
}

Bytes write_converted_forge(const ForgeFile& src, const std::map<size_t, Bytes>& converted) {
    std::map<size_t, Bytes> copy(converted);
    std::string tmp = src.path() + ".tmp_write";
    write_converted_forge(src, copy, tmp);
    Bytes b = read_file(tmp);
    std::remove(tmp.c_str());
    return b;
}

// ---- forge_index -----------------------------------------------------------------------------
namespace {
constexpr size_t HDR = 440;
constexpr size_t CAPACITY = 4999;
constexpr size_t FIRST_DATA = 0x1C2000;
constexpr size_t T1_OFF = 0x13CEE, T1_STRIDE = 188;
constexpr size_t FD_UID = 391, FD_SIZE = 395, FD_HASH = 399, FD_TIME = 431;
}  // namespace

StreamedForge::StreamedForge(const std::string& path) : data(read_file(path)) {
    if (data.size() < 0x15 || std::memcmp(data.data(), "scimitar", 8) != 0) throw FormatError(path + ": not a forge");
    uint64_t io = rd64(data, 0xD);
    for (size_t k = 0;; ++k) {
        uint64_t o = io + 0x68 + k * 16;
        if (o + 16 > data.size()) break;
        uint64_t off = rd64(data, o);
        uint32_t uid = rd32(data, o + 8), size = rd32(data, o + 12);
        if (!off || off + 8 > data.size() || std::memcmp(data.data() + off, "FILEDATA", 8) != 0) break;
        size_t e = off + 8;
        while (e < data.size() && data[e]) ++e;
        entries.push_back({k, off, uid, size, std::string(reinterpret_cast<const char*>(&data[off + 8]), e - (off + 8))});
    }
}

Bytes StreamedForge::payload(const Entry& e) const {
    size_t a = std::min<size_t>(e.off + HDR, data.size()), b = std::min<size_t>(e.off + HDR + e.size, data.size());
    return Bytes(data.begin() + a, data.begin() + b);
}

Bytes build_streamed_forge(const Bytes& tmpl, const std::vector<StreamEntry>& entries) {
    if (entries.size() > CAPACITY) throw FormatError("too many streamed entries");
    Bytes buf(tmpl);
    uint64_t io = rd64(buf, 0xD);
    buf.resize(FIRST_DATA, 0);
    std::fill(buf.begin() + io + 0x68, buf.begin() + io + 0x68 + CAPACITY * 16, 0);
    size_t cur = FIRST_DATA;
    for (size_t k = 0; k < entries.size(); ++k) {
        const StreamEntry& en = entries[k];
        uint32_t size = static_cast<uint32_t>(en.payload.size());
        Bytes fd(HDR, 0);
        std::memcpy(fd.data(), "FILEDATA", 8);
        std::memcpy(fd.data() + 8, en.name.data(), en.name.size());
        set32(fd, FD_UID, en.uid);
        set32(fd, FD_SIZE, size);
        auto h = sha1(en.payload.data(), en.payload.size());
        std::memcpy(fd.data() + FD_HASH, h.data(), 8);
        set32(fd, 419, 4);
        set32(fd, 423, 4);
        set32(fd, FD_TIME, 0x49232FF5);
        set64(buf, io + 0x68 + k * 16, cur);
        set32(buf, io + 0x68 + k * 16 + 8, en.uid);
        set32(buf, io + 0x68 + k * 16 + 12, size);
        buf.insert(buf.end(), fd.begin(), fd.end());
        buf.insert(buf.end(), en.payload.begin(), en.payload.end());
        cur += HDR + size;
        size_t pad = align800(cur) - cur;
        buf.resize(buf.size() + pad, 0);
        cur += pad;
        size_t t1 = T1_OFF + (k + 1) * T1_STRIDE;
        if (t1 + 12 <= buf.size()) {
            set32(buf, t1, size);
            std::memcpy(buf.data() + t1 + 4, fd.data() + FD_HASH, 8);
        }
    }
    uint32_t n = static_cast<uint32_t>(entries.size());
    set32(buf, io + 0x00, n + 1);
    set32(buf, io + 0x28, n + 1);
    buf.resize(buf.size() + 0x100000, 0);
    return buf;
}

// ---- SHA-1 -------------------------------------------------------------------------------------
std::array<uint8_t, 20> sha1(const uint8_t* data, size_t n) {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    auto rol = [](uint32_t x, int c) { return (x << c) | (x >> (32 - c)); };
    auto block = [&](const uint8_t* p) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) w[i] = (uint32_t(p[4 * i]) << 24) | (uint32_t(p[4 * i + 1]) << 16) | (uint32_t(p[4 * i + 2]) << 8) | p[4 * i + 3];
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    };
    size_t full = n / 64;
    for (size_t i = 0; i < full; ++i) block(data + 64 * i);
    uint8_t tail[128] = {};
    size_t rem = n - full * 64;
    std::memcpy(tail, data + full * 64, rem);
    tail[rem] = 0x80;
    size_t tl = rem + 9 <= 64 ? 64 : 128;
    uint64_t bits = uint64_t(n) * 8;
    for (int i = 0; i < 8; ++i) tail[tl - 1 - i] = static_cast<uint8_t>(bits >> (8 * i));
    block(tail);
    if (tl == 128) block(tail + 64);
    std::array<uint8_t, 20> out{};
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j) out[4 * i + j] = static_cast<uint8_t>(h[i] >> (24 - 8 * j));
    return out;
}

}  // namespace pop
