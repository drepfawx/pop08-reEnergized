#include "shaders/d3dbc.hpp"
#include <algorithm>
#include <cstring>
#include <set>

namespace pop::shaders {

static uint32_t regtype(uint32_t tok) { return ((tok >> 28) & 7) | ((tok >> 8) & 0x18); }

static void parse_ctab(const uint8_t* b, size_t n, ShaderInfo& out) {
    if (n < 28) return;
    uint32_t nconst, cinfo;
    std::memcpy(&nconst, b + 12, 4);
    std::memcpy(&cinfo, b + 16, 4);
    for (uint32_t k = 0; k < nconst; ++k) {
        const uint8_t* e = b + cinfo + 20 * k;
        if (cinfo + 20 * (k + 1) > n) break;
        uint32_t nameoff; uint16_t rs, ri, rc;
        std::memcpy(&nameoff, e, 4); std::memcpy(&rs, e + 4, 2); std::memcpy(&ri, e + 6, 2); std::memcpy(&rc, e + 8, 2);
        if (nameoff >= n) continue;
        std::string name(reinterpret_cast<const char*>(b + nameoff), strnlen(reinterpret_cast<const char*>(b + nameoff), n - nameoff));
        out.consts[name] = Const{static_cast<RegSet>(rs), ri, rc};
    }
}

ShaderInfo parse_shader(const Bytes& code) {
    ShaderInfo s;
    const size_t nt = code.size() / 4;
    auto tok = [&](size_t i) { uint32_t v; std::memcpy(&v, code.data() + 4 * i, 4); return v; };
    if (!nt) return s;
    s.vertex = (tok(0) >> 16) == 0xFFFE;
    size_t i = 1;
    while (i < nt) {
        const uint32_t t = tok(i);
        const uint32_t op = t & 0xFFFF;
        if (t == 0x0000FFFF) break;
        if (op == 0xFFFE) {                                  // comment block
            const uint32_t n = (t >> 16) & 0x7FFF;
            if (n >= 1 && i + 1 + n <= nt && std::memcmp(code.data() + 4 * (i + 1), "CTAB", 4) == 0)
                parse_ctab(code.data() + 4 * (i + 2), 4 * (n - 1), s);
            i += 1 + n;
            continue;
        }
        const uint32_t len = (t >> 24) & 0x0F;
        if (op == 0x1F) {                                    // dcl
            const uint32_t u = tok(i + 1), r = tok(i + 2);
            Dcl d{regtype(r), r & 0x7FF, u & 0x1F, (u >> 16) & 0xF, (r >> 16) & 0xF};
            if (d.regtype == 10) { d.usage = (u >> 27) & 0xF; d.usageIndex = 0; d.mask = 0; }
            s.dcls.push_back(d);
        } else if (op != 0x51 && op != 0x2F && op != 0x30) {   // def / defb / defi are not counted
            ++s.ninstr;
        }
        i += 1 + len;
    }
    return s;
}

std::vector<std::string> ps_input_semantics(const Bytes& ps) {
    std::set<std::string> out;
    for (const Dcl& d : parse_shader(ps).dcls) {
        if (d.regtype != 1 && d.regtype != 3) continue;      // v / t inputs
        if (d.usage == 5) out.insert("TEXCOORD" + std::to_string(d.usageIndex));
        else if (d.usage == 10) out.insert("COLOR" + std::to_string(d.usageIndex));
    }
    return {out.begin(), out.end()};
}

}  // namespace pop::shaders
