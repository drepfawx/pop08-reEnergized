// forge.hpp -- .forge container (port of popforge.py). The container header/index is
// little-endian on every platform; only bundle payloads follow the platform's endianness.
#pragma once
#include <optional>
#include "core/bytes.hpp"

namespace pop {

struct ForgeEntry {
    size_t idx = 0;             // position in the combined header+table listing (NOT a slot number)
    uint64_t uid = 0;
    uint64_t offset = 0;
    uint64_t size = 0;          // distance to the next data boundary or EOF
    std::string name;
    bool has_name = false;      // slot points at a FILEDATA
    int header_reloff = -1;     // header streams: offset field at index_off+4+header_reloff
    int table_index = -1;       // table entries: offset field at index_off+0x70+table_index*16+8
};

class ForgeFile {
public:
    static constexpr size_t kEntryTableRel = 0x70;
    static constexpr int kHeaderStreamRel[2] = {84, 100};

    // lazy: keep only the index in memory and read entries from disk on demand
    explicit ForgeFile(const std::string& path, bool lazy = false);
    ForgeFile(Bytes data, std::string path);

    const std::string& path() const { return path_; }
    const Bytes& data() const { return data_; }   // empty in lazy mode
    uint64_t file_size() const { return fsize_; }
    Bytes read_at(uint64_t off, uint64_t n) const;
    uint32_t version() const { return version_; }
    uint64_t index_off() const { return index_off_; }
    uint32_t count() const { return count_; }
    const std::vector<ForgeEntry>& entries() const { return entries_; }

    const ForgeEntry* find(const std::string& name) const;   // last match, like by_name()
    Bytes read_resource(const ForgeEntry& e) const;

private:
    void parse();
    std::optional<std::string> read_name(uint64_t off) const;

    std::string path_;
    bool lazy_ = false;
    uint64_t fsize_ = 0;
    Bytes data_;
    uint32_t version_ = 0;
    uint64_t index_off_ = 0;
    uint32_t count_ = 0;
    std::vector<ForgeEntry> entries_;
};

}  // namespace pop
