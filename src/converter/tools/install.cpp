#include "tools/install.hpp"

#include <cstdio>
#include <cstring>

namespace fs = std::filesystem;

namespace pop::install {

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
    return true;
}

}  // namespace pop::install
