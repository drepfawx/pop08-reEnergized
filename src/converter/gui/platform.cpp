#include "gui/platform.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <io.h>
#include <fcntl.h>
#include <regex>
#include <sstream>
#include <thread>
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>

namespace fs = std::filesystem;

namespace gui {

static std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
static std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string pick_folder(void* owner, const wchar_t* title, const std::string& start) {
    std::string result;
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(title);
    if (!start.empty() && fs::is_directory(fs::path(widen(start)))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(widen(start).c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            dlg->SetFolder(item);
            item->Release();
        }
    }
    if (SUCCEEDED(dlg->Show(static_cast<HWND>(owner)))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                result = narrow(path);
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dlg->Release();
    return result;
}

static std::string find_steam_game() {
    char buf[MAX_PATH] = {};
    DWORD size = sizeof(buf);
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamPath", RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return {};
    const fs::path steam = buf;
    std::vector<fs::path> libraries{steam};
    std::ifstream vdf(steam / "steamapps" / "libraryfolders.vdf");
    std::stringstream ss;
    ss << vdf.rdbuf();
    const std::string text = ss.str();
    const std::regex re("\"path\"\\s+\"([^\"]+)\"");
    for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it) {
        std::string p = (*it)[1].str();
        for (size_t i = 0; (i = p.find("\\\\", i)) != std::string::npos; ++i) p.erase(i, 1);
        libraries.emplace_back(p);
    }
    for (const fs::path& lib : libraries) {
        const fs::path game = lib / "steamapps" / "common" / "Prince of Persia";
        std::error_code ec;
        if (fs::exists(game / "PrinceOfPersia_Launcher.exe", ec)) return game.string();
    }
    return {};
}

static std::string find_gog_game() {
    char buf[MAX_PATH] = {};
    DWORD size = sizeof(buf);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\WOW6432Node\\GOG.com\\Games\\1207659109", "path", RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return {};
    std::error_code ec;
    return fs::exists(fs::path(buf) / "Prince of Persia.exe", ec) ? buf : std::string();
}

std::string find_game() {
    const std::string steam = find_steam_game();
    return steam.empty() ? find_gog_game() : steam;
}

void capture_stdio(std::function<void(std::string)> sink) {
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, nullptr, 0)) return;
    FILE* dummy = nullptr;
    freopen_s(&dummy, "NUL", "w", stdout);
    freopen_s(&dummy, "NUL", "w", stderr);
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(writeEnd), _O_WRONLY | _O_TEXT);
    _dup2(fd, _fileno(stdout));
    _dup2(fd, _fileno(stderr));
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::thread([readEnd, sink = std::move(sink)] {
        std::string line;
        char chunk[4096];
        DWORD got = 0;
        while (ReadFile(readEnd, chunk, sizeof(chunk), &got, nullptr) && got) {
            for (DWORD i = 0; i < got; ++i) {
                const char c = chunk[i];
                if (c == '\r') continue;
                if (c == '\n') { sink(line); line.clear(); }
                else line += c;
            }
        }
    }).detach();
}

static fs::path saved_path() {
    PWSTR appdata = nullptr;
    fs::path p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) {
        p = fs::path(appdata) / "reEnergized" / "gui.ini";
        CoTaskMemFree(appdata);
    }
    return p;
}

Saved load_saved() {
    Saved s;
    std::ifstream f(saved_path());
    std::string line;
    while (std::getline(f, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "ps3_dlc") s.ps3_dlc = v;
        else if (k == "game") s.game = v;
    }
    return s;
}

void store_saved(const Saved& s) {
    const fs::path p = saved_path();
    if (p.empty()) return;
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::trunc);
    f << "ps3_dlc=" << s.ps3_dlc << "\ngame=" << s.game << "\n";
}

}
