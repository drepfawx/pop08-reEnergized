// shadergen.hpp -- build the PC shader bank the DLC needs: the user's retail ekshaderspccompress.bin
// plus every DLC permutation it lacks, compiled natively from the bank's own HLSL sources.
// Port of pop2k8_tools/shadergen (gen.py / build_bank.py); see memory pop2008-shadergen-native.
//
// Every rule is validated against the retail bank (structural 1500/1500, semantic VS 629/629):
//   key -> defines   engine field table, delta-1 naming, row 0 = SKN; plus PC=1
//   canonical key    the engine's sub_48F3F0 rules + sub_48EF90 (banks are keyed canonically)
//   compile          D3DCompile (d3dcompiler_47.dll), /O3 /Gec /Zpr (ROW-MAJOR packing), PS first,
//                    VTXOUT_* from the PS inputs, then VS
//   tables           A = PS samplers sorted by name, B = VS samplers, a = CTAB register; sampler entries
//                    and render-state lists learned from the retail records
//   header           +32 = VS instructions + 1, +36 = PS instructions
#pragma once
#include "core/bytes.hpp"
#include <string>
#include <vector>

namespace pop::shaders {

struct BuildResult {
    int retail = 0, generated = 0, failed = 0;
    std::vector<std::string> errors;
};

// retail: ekshaderspccompress.bin; consoleDlcBank: optional (ekshadersps3compress_dlc.bin) for the
// DLC's authored keys; out: the new compressed bank. d3dcompiler: optional explicit DLL path.
BuildResult build_shader_bank(const std::string& retail, const std::string& consoleDlcBank,
                              const std::string& out, const std::string& d3dcompiler = "",
                              const std::string& logicalOut = "");

}  // namespace pop::shaders
