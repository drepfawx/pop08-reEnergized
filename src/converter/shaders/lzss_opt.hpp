// lzss_opt.hpp -- size-optimizing LZSS (comptype 2) encoder for the shader bank container.
#pragma once
#include "core/bytes.hpp"

namespace pop::shaders {
Bytes lzss_encode_opt(const uint8_t* data, size_t n);
}
