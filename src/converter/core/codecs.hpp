// codecs.hpp -- the three forge block codecs + the block checksum.
//
// Ported 1:1 from the validated Python tools:
//   lzss_decode  <- convert_pop0world.lzss_block   (comptype 2, the bit-packed LZSS)
//   lzo1x_decode <- lzo1x.lzo1x_decompress          (comptype 0/1, textbook LZO1X-1)
//   lzo1c_decode <- lzo1c.lzo1c_decompress          (comptype 5)
//   lzss_encode  <- lzss_encode.lzss_compress_block (byte-exact: same greedy matcher)
//   block_checksum <- lzss_encode._block_checksum   (modified Adler, mod 65521)
// Each decoder returns the decoded bytes and sets `consumed` to the input bytes read.
#pragma once
#include "core/bytes.hpp"

namespace pop {

Bytes lzss_decode(const uint8_t* src, size_t len, size_t ip, size_t* consumed);
Bytes lzo1x_decode(const uint8_t* src, size_t len, size_t ip, size_t* consumed);
Bytes lzo1c_decode(const uint8_t* src, size_t len, size_t ip, size_t* consumed);

Bytes lzss_encode(const uint8_t* data, size_t n);
uint32_t block_checksum(const uint8_t* data, size_t n);

}  // namespace pop
