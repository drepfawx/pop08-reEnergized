#include "core/xenon_texture.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace pop {

namespace {

inline uint32_t be32(const uint8_t* b) { return (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | b[3]; }
inline uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

// Xenia's XGAddress2DTiledOffset: byte offset of block (x, y) in a 2D tiled surface whose pitch is
// `pitch` blocks (a multiple of 32) and whose block size is 1 << bl2 bytes.
uint32_t tiled2d(uint32_t x, uint32_t y, uint32_t pitch, uint32_t bl2) {
    uint32_t outer = ((y >> 5) * (pitch >> 5) + (x >> 5)) << 6;
    uint32_t inner = (((y >> 1) & 7) << 3) | (x & 7);
    uint32_t oib = (outer | inner) << bl2;
    uint32_t bank = (y >> 4) & 1;
    uint32_t pipe = ((x >> 3) & 3) ^ (((y >> 3) & 1) << 1);
    uint32_t ylsb = y & 1;
    return ((ylsb << 4) | (pipe << 6) | (bank << 11)) | (oib & 15) | (((oib >> 4) & 1) << 5) | (((oib >> 5) & 7) << 8) |
           ((oib >> 8) << 12);
}

struct Fmt { uint32_t block_w, block_h, bytes; };   // bytes per block (1 block == 1 texel when uncompressed)
bool fmt_of(uint32_t f, Fmt& o) {
    switch (f) {
    case 2: o = {1, 1, 1}; return true;     // k_8
    case 6: o = {1, 1, 4}; return true;     // k_8_8_8_8
    case 18: o = {4, 4, 8}; return true;    // DXT1
    case 19: o = {4, 4, 16}; return true;   // DXT2/3
    case 20: o = {4, 4, 16}; return true;   // DXT4/5
    default: return false;
    }
}

uint32_t log2u(uint32_t v) { uint32_t r = 0; while ((1u << r) < v) ++r; return r; }

// First mip level stored in the shared mip tail (both dimensions fit in 16 texels).
uint32_t tail_level(uint32_t w, uint32_t h, uint32_t mips) {
    for (uint32_t m = 0; m < mips; ++m)
        if (std::min(std::max(1u, w >> m), std::max(1u, h >> m)) <= 16) return m;
    return mips;
}

}  // namespace

std::optional<XenonTexInfo> parse_xenon_texture_header(const uint8_t* blob, size_t len) {
    if (len < kXenonTextureHeaderLen) return std::nullopt;
    uint32_t d0 = be32(blob + 32), d1 = be32(blob + 36), d2 = be32(blob + 40), d4 = be32(blob + 48), d5 = be32(blob + 52);
    XenonTexInfo t;
    if ((d0 & 3) != 2) return std::nullopt;
    t.fmt = d1 & 63;
    t.endian = (d1 >> 6) & 3;
    t.tiled = (d0 >> 31) != 0;
    t.width = (d2 & 0x1fff) + 1;
    t.height = ((d2 >> 13) & 0x1fff) + 1;
    t.mips = ((d4 >> 6) & 15) + 1;
    t.dimension = (d5 >> 9) & 3;
    t.packed_mips = ((d5 >> 11) & 1) != 0;
    t.mip_address = (d5 >> 12) << 12;
    return t;
}

bool looks_like_xenon_texture(const uint8_t* blob, size_t len) {
    auto t = parse_xenon_texture_header(blob, len);
    if (!t) return false;
    Fmt f;
    return be32(blob) == 2 && fmt_of(t->fmt, f) && t->width && t->height;
}

// Layout of every mip level: where its region starts and (for the tail) the offset inside the tail tile.
std::vector<XenonLevel> xenon_plan(const XenonTexInfo& ti, const uint8_t* blob) {
    Fmt f;
    std::vector<XenonLevel> plan;
    if (!fmt_of(ti.fmt, f)) return plan;
    const uint32_t tail = tail_level(ti.width, ti.height, ti.mips);
    const uint32_t base_addr = be32(blob + 36) >> 12 << 12;
    uint64_t region = 0;
    const uint32_t faces = ti.dimension == 3 ? 6 : 1;
    for (uint32_t m = 0; m < ti.mips; ++m) {
        XenonLevel L;
        L.lw = std::max(1u, ti.width >> m);
        L.lh = std::max(1u, ti.height >> m);
        L.bw = std::max(1u, (L.lw + f.block_w - 1) / f.block_w);
        L.bh = std::max(1u, (L.lh + f.block_h - 1) / f.block_h);
        L.start = region;
        if (m == 1) L.start = ti.mip_address > base_addr ? ti.mip_address - base_addr : region;
        L.tail = m >= tail;
        if (L.tail) {
            if (m == tail) region = L.start;
            L.start = region;
            L.face_stride = uint64_t(32) * 32 * f.bytes;
            // Measured against the PS3 mips (texfitall): the tail levels are stacked along the axis
            // perpendicular to the long side. The first three tail levels sit 16, 8 and 4 texels in;
            // the rest (smaller than a block) use four times their own size along the stacking axis.
            const uint32_t t = m - tail;
            const bool wide = ti.width > ti.height;
            const bool unit = f.block_w == 1;   // uncompressed: 1 block == 1 texel
            if (t <= 2) {
                const uint32_t off = 16u >> t;
                if (wide) L.py = off / f.block_h; else L.px = off / f.block_w;
            } else if (wide) {
                L.px = unit ? 4 * L.lw : L.lw;
            } else {
                L.py = unit ? 4 * L.lh : L.lh;
            }
        } else {
            L.face_stride = uint64_t(align_up(L.bw, 32)) * align_up(L.bh, 32) * f.bytes;
            region = L.start + faces * L.face_stride;
        }
        plan.push_back(L);
    }
    return plan;
}

Bytes xenon_swapped_data(const XenonTexInfo& ti, const uint8_t* blob, size_t len) {
    Bytes d(blob + kXenonTextureHeaderLen, blob + len);
    switch (ti.endian) {
    case 1: for (size_t i = 0; i + 1 < d.size(); i += 2) std::swap(d[i], d[i + 1]); break;
    case 2: for (size_t i = 0; i + 3 < d.size(); i += 4) { std::swap(d[i], d[i + 3]); std::swap(d[i + 1], d[i + 2]); } break;
    case 3: for (size_t i = 0; i + 3 < d.size(); i += 4) { std::swap(d[i], d[i + 2]); std::swap(d[i + 1], d[i + 3]); } break;
    default: break;
    }
    return d;
}

Bytes xenon_read_level(const Bytes& d, const XenonTexInfo& ti, const XenonLevel& L, uint32_t px, uint32_t py, uint32_t face) {
    Fmt f{};
    fmt_of(ti.fmt, f);
    const uint32_t bl2 = log2u(f.bytes);
    const uint32_t pitch = L.tail ? 32 : align_up(L.bw, 32);
    Bytes out;
    out.reserve(size_t(L.bw) * L.bh * f.bytes);
    for (uint32_t by = 0; by < L.bh; ++by)
        for (uint32_t bx = 0; bx < L.bw; ++bx) {
            uint64_t a = L.start + face * L.face_stride + tiled2d(bx + px, by + py, pitch, bl2);
            if (a + f.bytes <= d.size()) out.insert(out.end(), d.begin() + a, d.begin() + a + f.bytes);
            else out.insert(out.end(), f.bytes, 0);
        }
    return out;
}

std::optional<Bytes> xenon_texture_to_pc(const uint8_t* blob, size_t len, XenonTexInfo* info_out,
                                         std::vector<size_t>* level_bytes) {
    auto ti = parse_xenon_texture_header(blob, len);
    if (!ti) return std::nullopt;
    if (info_out) *info_out = *ti;
    Fmt f;
    if (!fmt_of(ti->fmt, f) || !ti->tiled || (ti->dimension != 1 && ti->dimension != 3)) return std::nullopt;
    const Bytes d = xenon_swapped_data(*ti, blob, len);
    Bytes out;
    const auto plan = xenon_plan(*ti, blob);
    for (uint32_t face = 0; face < (ti->dimension == 3 ? 6u : 1u); ++face)     // PC/PS3: face after face, each with its mips
        for (const XenonLevel& L : plan) {
            Bytes lv = xenon_read_level(d, *ti, L, L.px, L.py, face);
            if (level_bytes) level_bytes->push_back(lv.size());
            out.insert(out.end(), lv.begin(), lv.end());
        }
    return out;
}

}  // namespace pop
