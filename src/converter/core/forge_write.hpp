// forge_write.hpp -- writing forges.
//   write_converted_forge: repack_dlc_native.repack_forge's container rewrite (keep the source
//     container region, patch payloadSize by name needle, re-lay entries 0x800-aligned, patch
//     offsets/sizes, +1 MB trailing pad).
//   build_streamed_forge: forge_index.build (StreamedSounds forge from a retail template).
#pragma once
#include <array>
#include <map>

#include "core/forge.hpp"

namespace pop {

// `converted[idx]` = new bytes for entry idx (every entry of `src` must be present). Streams the
// forge to `out_path`, releasing each entry once written.
void write_converted_forge(const ForgeFile& src, std::map<size_t, Bytes>& converted, const std::string& out_path);
Bytes write_converted_forge(const ForgeFile& src, const std::map<size_t, Bytes>& converted);

struct StreamEntry { std::string name; uint32_t uid; Bytes payload; };
Bytes build_streamed_forge(const Bytes& template_forge, const std::vector<StreamEntry>& entries);

// Streamed-forge reader (forge_index.Forge): entries until the first slot without FILEDATA.
struct StreamedForge {
    struct Entry { size_t slot; uint64_t off; uint32_t uid, size; std::string name; };
    Bytes data;
    std::vector<Entry> entries;
    explicit StreamedForge(const std::string& path);
    Bytes payload(const Entry& e) const;   // without the 440-byte FILEDATA header
};

std::array<uint8_t, 20> sha1(const uint8_t* data, size_t n);

}  // namespace pop
