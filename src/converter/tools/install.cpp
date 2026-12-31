#include "tools/install.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <windows.h>

namespace fs = std::filesystem;

namespace pop::install {

// The game DLLs packed into the exe as resources of type GAMEDLL. The ids and the order must match
// POP_GAME_DLLS in src/converter/CMakeLists.txt.
struct GameDll { int id; const char* name; bool inDlcDir; };
static const GameDll kGameDlls[] = {
    {201, "dinput8.dll", false},         {202, "chargeclash.dll", true}, {203, "dlcworldcomponent.dll", true},
    {204, "energize.dll", true},         {205, "saveload.dll", true},    {206, "shapeshift.dll", true}};

static bool dll_resource(int id, const void** data, DWORD* size) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), L"GAMEDLL");
    if (!res) return false;
    HGLOBAL mem = LoadResource(nullptr, res);
    *size = SizeofResource(nullptr, res);
    *data = mem ? LockResource(mem) : nullptr;
    return *data && *size;
}

// files a build produces; the ones that exist in a retail install get a one-time *.retail_bak
static const char* const kOutputs[] = {
    "DataPC_DLCWorld.forge", "DataPC_lod_dlc.forge", "DataPC_StreamedSounds_dlc.forge",
    "DataPC_StreamedSoundsEng_dlc.forge", "DataPC_StreamedSoundsFre_dlc.forge", "DataPC_StreamedSoundsGer_dlc.forge",
    "DataPC_StreamedSoundsIta_dlc.forge", "DataPC_StreamedSoundsSpa_dlc.forge", "ekshaderspccompress.bin"};
static const char* const kRetailReplaced[] = {"ekshaderspccompress.bin"};

std::vector<std::string> missing_inputs(const pop::sb::Inputs& in) {
    std::vector<std::string> missing;
    auto need = [&](const fs::path& p) {
        if (!fs::exists(p)) missing.push_back(p.string());
    };
    if (in.x360) {
        for (const char* f : {"Data360_DLCWorld.forge", "Data360_lod_dlc.forge", "Data360_StreamedSounds_dlc.forge",
                              "Data360_StreamedSoundsEng_dlc.forge", "Data360_StreamedSoundsFre_dlc.forge",
                              "Data360_StreamedSoundsGer_dlc.forge", "Data360_StreamedSoundsIta_dlc.forge",
                              "Data360_StreamedSoundsSpa_dlc.forge"})
            need(fs::path(in.ps3_dlc_dir) / f);
    } else {
        for (const char* f : {"dataps3_dlcworld.forge", "dataps3_lod_dlc.forge", "dataps3_streamedsounds_dlc.forge",
                              "dataps3_streamedsoundseng_dlc.forge", "dataps3_streamedsoundsfre_dlc.forge",
                              "dataps3_streamedsoundsger_dlc.forge", "dataps3_streamedsoundsita_dlc.forge",
                              "dataps3_streamedsoundsspa_dlc.forge"})
            need(fs::path(in.ps3_dlc_dir) / f);
    }
    for (const char* f : {"DataPC.forge", "DataPC_StreamedSounds.forge", "DataPC_StreamedSoundsEng.forge",
                          "DataPC_StreamedSoundsFre.forge", "DataPC_StreamedSoundsGer.forge",
                          "DataPC_StreamedSoundsIta.forge", "DataPC_StreamedSoundsSpa.forge"})
        need(fs::path(in.retail_dir) / f);
    if (!in.x360 && !fs::exists(fs::path(in.retail_dir) / "ekshaderspccompress.bin") &&
        !fs::exists(fs::path(in.retail_dir) / "ekshaderspccompress.bin.retail_bak"))
        need(fs::path(in.retail_dir) / "ekshaderspccompress.bin");
    if (in.ps3_base_dir)
        for (const char* f : in.x360 ? std::initializer_list<const char*>{"Data360_StreamedSounds.forge", "Data360_StreamedSoundsEng.forge"}
                                     : std::initializer_list<const char*>{"dataps3_streamedsounds.forge", "dataps3_streamedsoundseng.forge"})
            need(fs::path(*in.ps3_base_dir) / f);
    return missing;
}

fs::path staging_dir(const std::string& game) { return fs::path(game) / "_pop2k8conv_build"; }

bool install(const fs::path& staging, const fs::path& game) {
    std::printf("\ninstalling into %s\n", game.string().c_str());
    for (const char* f : kOutputs) {
        bool optional = false;
        for (const char* r : kRetailReplaced) optional |= std::strcmp(r, f) == 0;   // the Xbox 360 build makes no shader bank
        if (!optional && !fs::exists(staging / f)) { std::fprintf(stderr, "error: the build did not produce %s\n", f); return false; }
    }
    for (const char* f : kRetailReplaced) {
        if (!fs::exists(staging / f)) continue;   // the Xbox 360 build leaves the shader bank alone
        const fs::path cur = game / f, bak = game / (std::string(f) + ".retail_bak");
        if (fs::exists(cur) && !fs::exists(bak)) {
            fs::copy_file(cur, bak);
            std::printf("  backed up the original %s -> %s\n", f, bak.filename().string().c_str());
        }
    }
    // the DLC forges go into <game>/dlc (dinput8.dll finds them there); replaced retail files stay put
    const fs::path dlcDir = game / "dlc";
    std::error_code mk;
    fs::create_directories(dlcDir, mk);
    for (const char* f : kOutputs) {
        if (!fs::exists(staging / f)) continue;
        bool replacesRetail = false;
        for (const char* r : kRetailReplaced) replacesRetail |= std::strcmp(r, f) == 0;
        const fs::path dst = (replacesRetail ? game : dlcDir) / f;
        std::error_code ec;
        fs::rename(staging / f, dst, ec);                // same volume: instant
        if (ec) {
            fs::copy_file(staging / f, dst, fs::copy_options::overwrite_existing, ec);
            if (ec) { std::fprintf(stderr, "error: cannot write %s (%s). Is the game running?\n", f, ec.message().c_str()); return false; }
        }
        std::printf("  %s\n", fs::relative(dst, game).string().c_str());
    }
    std::error_code ec;
    fs::remove_all(staging, ec);
    if (!dlls_embedded()) {
        std::printf("\nnote: this build has no DLLs packed into it -- copy them into the game by hand\n");
        return true;
    }
    return install_dlls(game);
}

bool dlls_embedded() {
    for (const GameDll& d : kGameDlls) {
        const void* data;
        DWORD size;
        if (!dll_resource(d.id, &data, &size)) return false;
    }
    return true;
}

std::vector<std::string> dll_names() {
    std::vector<std::string> names;
    for (const GameDll& d : kGameDlls) names.push_back(d.name);
    return names;
}

bool is_game_folder(const fs::path& game) {
    std::error_code ec;
    return fs::exists(game / "PrinceOfPersia_Launcher.exe", ec) || fs::exists(game / "Prince of Persia.exe", ec);
}

bool dlc_installed(const fs::path& game) {
    std::error_code ec;
    return fs::exists(game / "dlc" / "DataPC_DLCWorld.forge", ec);
}

// A dinput8.dll that is not ours (another mod) is kept once before it is replaced.
static bool is_our_dinput8(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return bytes.find("[epm] Epilogue hooks") != std::string::npos || bytes.find("[dlc] HookMainLoop") != std::string::npos;
}

bool install_dlls(const fs::path& game, const std::function<void()>& afterFile) {
    std::printf("\ninstalling the DLLs into %s\n", game.string().c_str());
    if (!dlls_embedded()) { std::fprintf(stderr, "error: this build has no DLLs packed into it\n"); return false; }
    const fs::path dlcDir = game / "dlc";
    std::error_code ec;
    fs::create_directories(dlcDir, ec);

    const fs::path ourDinput = game / "dinput8.dll", keep = game / "dinput8.dll.pre_reEnergized";
    if (fs::exists(ourDinput) && !fs::exists(keep) && !is_our_dinput8(ourDinput)) {
        fs::copy_file(ourDinput, keep, ec);
        if (ec) { std::fprintf(stderr, "error: cannot back up %s (%s)\n", ourDinput.string().c_str(), ec.message().c_str()); return false; }
        std::printf("  kept the existing dinput8.dll (not reEnergized's) as %s\n", keep.filename().string().c_str());
    }

    // a DLL the game has loaded cannot be replaced: check them all before anything is written
    for (const GameDll& d : kGameDlls) {
        const fs::path dst = (d.inDlcDir ? dlcDir : game) / d.name;
        if (!fs::exists(dst)) continue;
        HANDLE h = CreateFileW(dst.wstring().c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            std::fprintf(stderr, "error: %s is in use. Close the game and try again.\n", fs::relative(dst, game).string().c_str());
            return false;
        }
        CloseHandle(h);
    }

    // write every file as *.new first, so a failure part-way leaves the old set untouched
    std::vector<fs::path> written;
    auto drop_new = [&]() { for (const fs::path& p : written) { std::error_code e; fs::remove(p.string() + ".new", e); } };
    for (const GameDll& d : kGameDlls) {
        const void* data;
        DWORD size;
        dll_resource(d.id, &data, &size);
        const fs::path dst = (d.inDlcDir ? dlcDir : game) / d.name;
        std::ofstream o(dst.string() + ".new", std::ios::binary | std::ios::trunc);
        o.write(static_cast<const char*>(data), size);
        o.close();
        if (!o) {
            std::fprintf(stderr, "error: cannot write %s.new\n", dst.string().c_str());
            drop_new();
            return false;
        }
        written.push_back(dst);
    }
    for (const fs::path& dst : written) {
        const std::wstring from = dst.wstring() + L".new";
        if (!MoveFileExW(from.c_str(), dst.wstring().c_str(), MOVEFILE_REPLACE_EXISTING)) {
            std::fprintf(stderr, "error: cannot replace %s. Is the game running?\n", fs::relative(dst, game).string().c_str());
            drop_new();
            return false;
        }
        std::printf("  %s\n", fs::relative(dst, game).string().c_str());
        if (afterFile) afterFile();
    }
    return true;
}

}  // namespace pop::install
