// pop2k8conv -- converts the Prince of Persia (2008) "Epilogue" DLC from its PS3 files to PC.
//
//   pop2k8conv <PS3 DLC folder> <PC game folder> [output folder] [options]
//
// Inputs are only read. The PS3 DLC folder must hold dataps3_dlcworld.forge,
// dataps3_lod_dlc.forge and the six dataps3_streamedsounds*_dlc.forge; the PC game folder is a
// retail install (its forges supply every shared sound). Output: DataPC_DLCWorld.forge,
// DataPC_lod_dlc.forge and six DataPC_StreamedSounds*_dlc.forge, ready to copy into the game.
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>

#include "sb/sb.hpp"

namespace fs = std::filesystem;

static int usage() {
    std::fprintf(stderr,
        "Prince of Persia (2008) Epilogue DLC: PS3 -> PC converter\n\n"
        "usage: pop2k8conv <PS3 DLC folder> <PC game folder> [output folder] [options]\n\n"
        "  PS3 DLC folder   holds dataps3_dlcworld.forge, dataps3_lod_dlc.forge and the\n"
        "                   dataps3_streamedsounds*_dlc.forge files\n"
        "  PC game folder   your retail PC install (read only)\n"
        "  output folder    where the PC forges are written (default: <PS3 DLC folder>\\PC)\n\n"
        "options:\n"
        "  --ps3-base <dir> the PS3 base game's folder (dataps3_streamedsounds*.forge). Optional:\n"
        "                   453 DLC voice lines / sounds exist only there; without it they stay\n"
        "                   silent, exactly like the retail PC game already is for most of them.\n"
        "  --threads <n>    worker threads (default: all cores)\n");
    return 2;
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
    if (pos.size() < 2 || pos.size() > 3) return usage();
    in.ps3_dlc_dir = pos[0];
    in.retail_dir = pos[1];
    in.out_dir = pos.size() == 3 ? pos[2] : (fs::path(pos[0]) / "PC").string();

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
    if (in.ps3_base_dir)
        for (const char* f : {"dataps3_streamedsounds.forge", "dataps3_streamedsoundseng.forge"})
            ok &= need(fs::path(*in.ps3_base_dir) / f);
    if (!ok) return 1;
    if (fs::exists(in.out_dir) && fs::equivalent(in.out_dir, in.retail_dir)) {
        std::fprintf(stderr, "refusing to write into the game folder; pick another output folder\n");
        return 1;
    }
    try {
        return pop::sb::build_all(in);
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "error: %s\n", ex.what());
        return 1;
    }
}
