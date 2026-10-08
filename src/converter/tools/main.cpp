// pop2k8conv -- converts the Prince of Persia (2008) "Epilogue" DLC from its PS3 files to PC and
// installs it.
//
//   pop2k8conv <PS3 DLC folder> <PC game folder>                  convert + install into the game
//   pop2k8conv <PS3 DLC folder> <PC game folder> <output folder>  convert only, write elsewhere
//
// One run builds everything: DataPC_DLCWorld.forge, DataPC_lod_dlc.forge, the six
// DataPC_StreamedSounds*_dlc.forge, and ekshaderspccompress.bin (the user's retail shader bank plus the
// DLC permutations it lacks, compiled from the bank's own sources). Nothing of Ubisoft's ships with
// this tool: every output is built from the user's own files.
//
// Install: everything is built into a temporary folder first; only a fully successful build touches
// the game. The one retail file replaced (ekshaderspccompress.bin) is kept once as *.retail_bak, and
// later runs read the retail inputs from that backup.
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>
#include <cstring>
#include <vector>
#include <windows.h>

#include "sb/sb.hpp"

namespace fs = std::filesystem;

static int usage() {
    std::fprintf(stderr,
        "Prince of Persia (2008) Epilogue DLC: PS3 -> PC converter\n\n"
        "usage: pop2k8conv <PS3 DLC folder> <PC game folder> [output folder] [options]\n\n"
        "  PS3 DLC folder   holds dataps3_dlcworld.forge, dataps3_lod_dlc.forge and the\n"
        "                   dataps3_streamedsounds*_dlc.forge files\n"
        "  PC game folder   your PC install. Without an output folder the DLC is installed\n"
        "                   into it: the forges go to its dlc subfolder, the shader bank\n"
        "                   replaces the retail one (backed up first)\n"
        "  output folder    optional: only write the converted files there, install nothing\n\n"
        "options:\n"
        "  --ps3-base <dir> the PS3 base game's folder (dataps3_streamedsounds*.forge). Optional:\n"
        "                   453 DLC voice lines / sounds exist only there; without it they stay\n"
        "                   silent, exactly like the retail PC game already is for most of them.\n"
        "  --threads <n>    worker threads (default: all cores)\n");
    return 2;
}

// started by double-click (no parent console): keep the window open so the result can be read
static void pause_if_own_console() {
    DWORD ids[2];
    if (GetConsoleProcessList(ids, 2) <= 1) {
        std::printf("\npress Enter to close\n");
        (void)std::getchar();
    }
}

// files a build produces; the ones that exist in a retail install get a one-time *.retail_bak
static const char* const kOutputs[] = {
    "DataPC_DLCWorld.forge", "DataPC_lod_dlc.forge", "DataPC_StreamedSounds_dlc.forge",
    "DataPC_StreamedSoundsEng_dlc.forge", "DataPC_StreamedSoundsFre_dlc.forge", "DataPC_StreamedSoundsGer_dlc.forge",
    "DataPC_StreamedSoundsIta_dlc.forge", "DataPC_StreamedSoundsSpa_dlc.forge", "ekshaderspccompress.bin"};
static const char* const kRetailReplaced[] = {"ekshaderspccompress.bin"};

static bool install(const fs::path& staging, const fs::path& game) {
    std::printf("\ninstalling into %s\n", game.string().c_str());
    for (const char* f : kOutputs)
        if (!fs::exists(staging / f)) { std::fprintf(stderr, "error: the build did not produce %s\n", f); return false; }
    for (const char* f : kRetailReplaced) {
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
    return true;
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::vector<std::string> pos;
    pop::sb::Inputs in;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--ps3-base" && i + 1 < argc) in.ps3_base_dir = argv[++i];
        else if (a == "--threads" && i + 1 < argc) in.threads = std::stoi(argv[++i]);
        else if (a == "-h" || a == "--help") return usage();
        else if (!a.empty() && a[0] == '-') return usage();
        else pos.push_back(a);
    }
    if (pos.size() < 2 || pos.size() > 3) { int r = usage(); pause_if_own_console(); return r; }
    in.ps3_dlc_dir = pos[0];
    in.retail_dir = pos[1];
    const bool installMode = pos.size() == 2;
    const fs::path staging = fs::path(in.retail_dir) / "_pop2k8conv_build";
    in.out_dir = installMode ? staging.string() : pos[2];

    // check the inputs up front, with a clear message
    auto need = [](const fs::path& p) {
        if (!fs::exists(p)) { std::fprintf(stderr, "missing: %s\n", p.string().c_str()); return false; }
        return true;
    };
    bool ok = true;
    for (const char* f : {"dataps3_dlcworld.forge", "dataps3_lod_dlc.forge", "dataps3_streamedsounds_dlc.forge",
                          "dataps3_streamedsoundseng_dlc.forge", "dataps3_streamedsoundsfre_dlc.forge",
                          "dataps3_streamedsoundsger_dlc.forge", "dataps3_streamedsoundsita_dlc.forge",
                          "dataps3_streamedsoundsspa_dlc.forge"})
        ok &= need(fs::path(in.ps3_dlc_dir) / f);
    for (const char* f : {"DataPC.forge", "DataPC_StreamedSounds.forge", "DataPC_StreamedSoundsEng.forge",
                          "DataPC_StreamedSoundsFre.forge", "DataPC_StreamedSoundsGer.forge",
                          "DataPC_StreamedSoundsIta.forge", "DataPC_StreamedSoundsSpa.forge"})
        ok &= need(fs::path(in.retail_dir) / f);
    if (!fs::exists(fs::path(in.retail_dir) / "ekshaderspccompress.bin") &&
        !fs::exists(fs::path(in.retail_dir) / "ekshaderspccompress.bin.retail_bak"))
        ok &= need(fs::path(in.retail_dir) / "ekshaderspccompress.bin");
    if (in.ps3_base_dir)
        for (const char* f : {"dataps3_streamedsounds.forge", "dataps3_streamedsoundseng.forge"})
            ok &= need(fs::path(*in.ps3_base_dir) / f);
    if (!ok) { pause_if_own_console(); return 1; }
    if (!installMode && fs::exists(in.out_dir) && fs::equivalent(in.out_dir, in.retail_dir)) {
        std::fprintf(stderr, "to install into the game folder, leave the output folder out\n");
        return 1;
    }
    int rc = 1;
    try {
        if (installMode) { std::error_code ec; fs::remove_all(staging, ec); }
        rc = pop::sb::build_all(in);
        if (rc == 0 && installMode) rc = install(staging, in.retail_dir) ? 0 : 1;
        if (rc == 0) std::printf("\n%s\n", installMode ? "done -- the Epilogue DLC is installed" : "done");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "error: %s\n", ex.what());
        if (installMode) std::fprintf(stderr, "nothing in the game folder was changed\n");
        rc = 1;
    }
    pause_if_own_console();
    return rc;
}
