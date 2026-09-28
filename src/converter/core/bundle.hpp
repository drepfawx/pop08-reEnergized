// bundle.hpp -- FILEDATA bundle read/write (ports of bundle_reader.py and
// lzss_encode.repack_lzss / repack_dlc_native.build_section).
#pragma once
#include "core/bytes.hpp"

namespace pop {

constexpr uint64_t kSectionMagic = 0x1004fa9957fbaa33ull;
constexpr size_t kScalarHeaderOff = 0x187;
constexpr size_t kSection1Off = 0x1B8;

struct Section {
    Bytes data;
    size_t end = 0;
    uint16_t ver = 0;
    uint8_t comptype = 0;
};

struct ResEntry { uint32_t hash, size; };

struct Bundle {
    std::string name;
    uint32_t payload_size = 0;
    std::vector<ResEntry> entries;
    std::string table_layout;       // "pop2008", "forgottensands", "pop2008?"
    Section table, body;
    bool size_matches = false;
};

Section decompress_section(const uint8_t* raw, size_t len, size_t off, bool be);
std::vector<ResEntry> parse_resource_table(const Bytes& tbl, bool be, std::string* layout);
Bundle parse_bundle(const Bytes& raw, bool be);

// LE section: magic|ver|comptype|0x80008000 + repack_lzss(content) -- byte-exact with Python.
Bytes build_section(uint16_t ver, uint8_t comptype, const uint8_t* content, size_t n);
// Rebuild an LE bundle: keep bytes [0,0x1B8), re-encode both sections, patch payloadSize.
Bytes rebuild_bundle(const Bytes& bundle_le, const Bytes& new_table, const Bytes& new_body);

}  // namespace pop
