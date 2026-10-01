// bank.hpp -- the EK shader bank: the compressed container (ekshaders*compress*.bin) and the
// SDB2 / 2BDS permutation bank inside it.
//
// Container (proven against the PC exe's loader sub_48EB10 -> sub_5013B0 -> section stream sub_500F70,
// block refill sub_4F0150 / header sub_4F0080), little-endian on every platform:
//   u8  0xF5                         marker checked by sub_48EB10
//   u32 decompressed size
//   u64 section magic, u16 version 1, u8 comptype 2 (LZSS), u32 block size 0x8000
//   blocks:  u8 flag (1 = LZSS) | u32 csize | u32 usize | u32 block_checksum(compressed) | data
//            u8 flag (0 = stored) | u32 size | data
// The loader never verifies the checksum; it is written anyway so files match the retail format.
//
// Bank (logical stream), see memory pop2008-shader-bank-records:
//   'SDB2' (LE, PC) / '2BDS' (BE, consoles), u32 version 49, u32 sourceCount, u32 permCount, u32 24,
//   u32 tableOffset; sources {char name[64]; u32 hash, textLen, flag, pad; text}; permCount records
//   {u32 type, u64 key, u64 flags, u32 blobOffset, u32 blobSize}; zero reserve; blobs back to back
//   from a fixed base (0xC8B6D on PC).
#pragma once
#include "core/bytes.hpp"
#include <string>
#include <vector>

namespace pop::shaders {

Bytes container_decompress(const Bytes& file);   // accepts a container or an already-logical bank
Bytes container_compress(const Bytes& logical);
std::vector<uint64_t> bank_keys(const Bytes& logical);   // PC or console bank

struct SamplerEntry {
    std::string sampler, texture;
    uint32_t a = 0, slot = 0, bits = 0;
    std::vector<std::pair<std::string, uint32_t>> kv;
};
struct Tables {
    std::vector<std::pair<uint32_t, uint32_t>> pairs;
    std::vector<SamplerEntry> A, B;                      // A = pixel-shader samplers, B = vertex-shader
    std::vector<std::string> strings;                    // render-state names
};
struct Record {
    uint32_t type = 4;
    uint64_t key = 0, flags = 0;
    Bytes blob;
    Bytes vs() const;
    Bytes ps() const;
    Tables tables() const;
    uint64_t f16() const;
    uint64_t f24() const;
};
struct Source {
    uint8_t name[64];
    uint32_t hash, flag, pad;
    Bytes text;
    std::string basename() const;
};
struct Bank {
    uint32_t version = 49, h16 = 24, blob_base = 0;
    std::vector<Source> sources;
    std::vector<Record> records;
};

Bank parse_bank(const Bytes& logical);            // PC (SDB2) bank
Bytes write_bank(const Bank& b);
Bytes build_blob(const Bytes& vs, const Bytes& ps, uint64_t f16, uint64_t f24, uint32_t x3,
                 uint32_t psInstr, const Tables& t);

}  // namespace pop::shaders
