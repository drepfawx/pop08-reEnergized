// reEnergized-cli -- converts the Prince of Persia (2008) "Epilogue" DLC from its PS3 files to PC and
// installs it.
//
//   reEnergized-cli <PS3 DLC folder> <PC game folder>                  convert + install into the game
//   reEnergized-cli <PS3 DLC folder> <PC game folder> <output folder>  convert only, write elsewhere
//   reEnergized-cli --update <PC game folder>                          update reEnergized: install only the DLLs
//
// One run builds everything: DataPC_DLCWorld.forge, DataPC_lod_dlc.forge, the six
// DataPC_StreamedSounds*_dlc.forge, and ekshaderspccompress.bin (the user's retail shader bank plus the
// DLC permutations it lacks, compiled from the bank's own sources). Nothing of Ubisoft's ships with
// this tool: every output is built from the user's own files.
//
// Install: everything is built into a temporary folder first; only a fully successful build touches
// the game. The one retail file replaced (ekshaderspccompress.bin) is kept once as *.retail_bak, and
// later runs read the retail inputs from that backup. The game DLLs are packed into this exe and are
// installed after the forges (or alone with --update).
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>
#include <windows.h>

#include "sb/sb.hpp"
#include "tools/install.hpp"

namespace fs = std::filesystem;

static int usage() {
    std::fprintf(stderr,
        "Prince of Persia (2008) Epilogue DLC: PS3 / Xbox 360 -> PC converter\n\n"
        "usage: reEnergized-cli <console DLC folder> <PC game folder> [output folder] [options]\n"
        "       reEnergized-cli --update <PC game folder>\n\n"
        "  console DLC folder  holds dataps3_dlcworld.forge, dataps3_lod_dlc.forge and the\n"
        "                   dataps3_streamedsounds*_dlc.forge files (PS3), or Data360_DLCWorld.forge,\n"
        "                   Data360_lod_dlc.forge and Data360_StreamedSounds*_dlc.forge (Xbox 360).\n"
        "                   Which one it is gets detected from the files.\n"
        "  PC game folder   your PC install. Without an output folder the DLC is installed\n"
        "                   into it: the forges go to its dlc subfolder, the shader bank\n"
        "                   replaces the retail one (backed up first), and the DLLs are installed\n"
        "  output folder    optional: only write the converted files there, install nothing\n\n"
        "options:\n"
        "  --update         update reEnergized: install only the DLLs packed into this program, without\n"
        "                   converting the .forge files again\n"
        "  --ps3-base <dir> the PS3 base game's folder (dataps3_streamedsounds*.forge). Optional:\n"
        "                   453 DLC voice lines / sounds exist only there; without it they stay\n"
        "                   silent, exactly like the retail PC game already is for most of them.\n"
        "  --base <dir>     same as --ps3-base; for Xbox 360 files the folder with Data360_StreamedSounds*.forge\n"
        "  --vgmstream <d>  folder of vgmstream-cli.exe: it decodes the Xbox 360 audio (XMA). Also found via\n"
        "                   the POP2K8_VGMSTREAM variable or a vgmstream folder next to this program.\n"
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

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::vector<std::string> pos;
    pop::sb::Inputs in;
    bool dllsOnly = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--update") dllsOnly = true;
        else if ((a == "--ps3-base" || a == "--base") && i + 1 < argc) in.ps3_base_dir = argv[++i];
        else if (a == "--vgmstream" && i + 1 < argc) in.vgmstream = argv[++i];
        else if (a == "--threads" && i + 1 < argc) in.threads = std::stoi(argv[++i]);
        else if (a == "-h" || a == "--help") return usage();
        else if (!a.empty() && a[0] == '-') return usage();
        else pos.push_back(a);
    }
    if (dllsOnly) {
        if (pos.size() != 1) { int r = usage(); pause_if_own_console(); return r; }
        const fs::path game = pos[0];
        int rc = 1;
        if (!fs::exists(game / "PrinceOfPersia_Launcher.exe"))
            std::fprintf(stderr, "%s has no PrinceOfPersia_Launcher.exe\n", game.string().c_str());
        else if (!pop::install::dlc_installed(game))
            std::fprintf(stderr, "the DLC is not installed in %s yet -- run a full conversion first\n", game.string().c_str());
        else if (pop::install::install_dlls(game)) {
            std::printf("\ndone -- reEnergized is updated\n");
            rc = 0;
        }
        pause_if_own_console();
        return rc;
    }
    if (pos.size() < 2 || pos.size() > 3) { int r = usage(); pause_if_own_console(); return r; }
    in.ps3_dlc_dir = pos[0];
    in.x360 = pop::sb::is_x360_dir(in.ps3_dlc_dir);   // Xbox 360 or PS3 files, whichever the folder holds
    if (in.x360) std::printf("Xbox 360 files detected\n");
    in.retail_dir = pos[1];
    const bool installMode = pos.size() == 2;
    const fs::path staging = pop::install::staging_dir(in.retail_dir);
    in.out_dir = installMode ? staging.string() : pos[2];

    // check the inputs up front, with a clear message
    const std::vector<std::string> missing = pop::install::missing_inputs(in);
    for (const std::string& m : missing) std::fprintf(stderr, "missing: %s\n", m.c_str());
    if (!missing.empty()) { pause_if_own_console(); return 1; }
    if (!installMode && fs::exists(in.out_dir) && fs::equivalent(in.out_dir, in.retail_dir)) {
        std::fprintf(stderr, "to install into the game folder, leave the output folder out\n");
        return 1;
    }
    int rc = 1;
    try {
        if (installMode) { std::error_code ec; fs::remove_all(staging, ec); }
        rc = pop::sb::build_all(in);
        if (rc == 0 && installMode) rc = pop::install::install(staging, in.retail_dir) ? 0 : 1;
        if (rc == 0) std::printf("\n%s\n", installMode ? "done -- the Epilogue DLC is installed" : "done");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "error: %s\n", ex.what());
        if (installMode) std::fprintf(stderr, "nothing in the game folder was changed\n");
        rc = 1;
    }
    pause_if_own_console();
    return rc;
}
