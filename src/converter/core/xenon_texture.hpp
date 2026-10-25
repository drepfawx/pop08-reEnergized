// xenon_texture.hpp -- Xbox 360 (Xenos) CompiledTextureMap blobs -> the PC/PS3 texel layout.
//
// An X360 blob is an 84-byte header (D3DBaseTexture words + a 24-byte GPU fetch constant) followed by
// the texel data: tiled (XGAddress2D), endian-swapped per the fetch constant, mips packed with a
// 32x32-block alignment and a shared "mip tail" for the small levels. The PC engine wants plain linear
// mips, level after level (the same layout the PS3 converter already emits).
#pragma once
#include <cstdint>
#include <optional>
#include <vector>

#include "core/bytes.hpp"

namespace pop {

constexpr size_t kXenonTextureHeaderLen = 84;

struct XenonTexInfo {
    uint32_t fmt = 0;        // GPUTEXTUREFORMAT
    uint32_t endian = 0;     // 0 none, 1 8in16, 2 8in32, 3 16in32
    uint32_t width = 0, height = 0;
    uint32_t mips = 1;
    uint32_t dimension = 1;  // 0 1D, 1 2D, 2 3D, 3 cube
    bool tiled = false;
    bool packed_mips = false;
    uint32_t mip_address = 0;   // bytes
};

// true if `blob` (the Data field's bytes) is a plausible Xenon texture blob
bool looks_like_xenon_texture(const uint8_t* blob, size_t len);
std::optional<XenonTexInfo> parse_xenon_texture_header(const uint8_t* blob, size_t len);
// Linear PC texels (all mips), or nullopt for a format/dimension that is not handled yet.
std::optional<Bytes> xenon_texture_to_pc(const uint8_t* blob, size_t len, XenonTexInfo* info_out = nullptr,
                                         std::vector<size_t>* level_bytes = nullptr);

struct XenonLevel {
    uint32_t lw = 0, lh = 0, bw = 0, bh = 0;   // texels / blocks
    uint64_t start = 0;                        // byte offset of the level's tiled region
    bool tail = false;                         // lives in the shared mip tail tile
    uint32_t px = 0, py = 0;                   // tail: position inside the tile, in blocks
    uint64_t face_stride = 0;                  // cubemap: bytes between the same level of two faces
};
std::vector<XenonLevel> xenon_plan(const XenonTexInfo& ti, const uint8_t* blob);   // one face's levels
Bytes xenon_swapped_data(const XenonTexInfo& ti, const uint8_t* blob, size_t len);
Bytes xenon_read_level(const Bytes& swapped, const XenonTexInfo& ti, const XenonLevel& L, uint32_t px, uint32_t py,
                       uint32_t face = 0);

}  // namespace pop
