// d3dbc.hpp -- minimal D3D9 shader-bytecode reader (vs_3_0 / ps_3_0): CTAB constants, dcl list,
// instruction count. Port of pop2k8_tools/shadergen/d3dbc.py.
#pragma once
#include "core/bytes.hpp"
#include <map>
#include <string>
#include <vector>

namespace pop::shaders {

enum class RegSet { Bool = 0, Int4 = 1, Float4 = 2, Sampler = 3 };
struct Const { RegSet set; uint32_t reg, count; };
struct Dcl { uint32_t regtype, reg, usage, usageIndex, mask; };   // regtype per D3DSPR_*

struct ShaderInfo {
    bool vertex = false;
    std::map<std::string, Const> consts;
    std::vector<Dcl> dcls;
    uint32_t ninstr = 0;                 // non-dcl, non-def instructions (the bank header's counts)
};

ShaderInfo parse_shader(const Bytes& code);
// pixel-shader inputs as VTXOUT semantics: "COLOR0", "TEXCOORD3", ... (sorted, unique)
std::vector<std::string> ps_input_semantics(const Bytes& ps);

}  // namespace pop::shaders
