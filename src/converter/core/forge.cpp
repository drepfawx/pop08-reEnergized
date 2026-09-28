#include "core/forge.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>

namespace pop {

ForgeFile::ForgeFile(const std::string& path, bool lazy) : path_(path), lazy_(lazy) {
    if (!lazy) {
        data_ = read_file(path);
        fsize_ = data_.size();
    } else {
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) throw FormatError("cannot open " + path);
        _fseeki64(f, 0, SEEK_END);
        fsize_ = static_cast<uint64_t>(_ftelli64(f));
        fclose(f);
    }
    parse();
}
ForgeFile::ForgeFile(Bytes data, std::string path) : path_(std::move(path)), data_(std::move(data)) {
    fsize_ = data_.size();
    parse();
}

Bytes ForgeFile::read_at(uint64_t off, uint64_t n) const {
    if (off >= fsize_) return {};
    n = std::min(n, fsize_ - off);
    if (!lazy_) return Bytes(data_.begin() + off, data_.begin() + off + n);
    FILE* f = nullptr;
    if (fopen_s(&f, path_.c_str(), "rb") != 0 || !f) throw FormatError("cannot open " + path_);
    Bytes b(n);
    _fseeki64(f, static_cast<long long>(off), SEEK_SET);
    size_t got = n ? fread(b.data(), 1, n, f) : 0;
    fclose(f);
    b.resize(got);
    return b;
}

std::optional<std::string> ForgeFile::read_name(uint64_t off) const {
    if (off == 0 || off + 8 > fsize_) return std::nullopt;
    Bytes b = read_at(off, 8 + 0x180);
    if (b.size() < 8 || std::memcmp(b.data(), "FILEDATA", 8) != 0) return std::nullopt;
    std::string s;
    for (size_t i = 8; i < b.size() && b[i]; ++i) s.push_back(static_cast<char>(b[i]));
    return s;
}

void ForgeFile::parse() {
    Bytes hdr = read_at(0, 0x15);
    if (hdr.size() < 0x15 || std::memcmp(hdr.data(), "scimitar", 8) != 0) throw FormatError(path_ + ": not a forge");
    version_ = rd32(hdr, 9);
    index_off_ = rd64(hdr, 0xD);
    Bytes cnt = read_at(index_off_, 4);
    count_ = rd32(cnt, 0);
    // the index region: header streams (index+4+84/100) and the {uid, offset} table (index+0x70)
    Bytes idx = read_at(index_off_, kEntryTableRel + uint64_t(count_) * 16);
    struct Raw { uint64_t uid, off; int extra; bool header; };
    std::vector<Raw> raw;
    for (int rel : kHeaderStreamRel) {
        if (index_off_ + 4 + rel + 4 > fsize_) continue;
        uint32_t off = rd32(idx, 4 + rel);
        if (off && read_name(off)) raw.push_back({0, off, rel, true});
    }
    for (uint32_t k = 0; k < count_; ++k)
        raw.push_back({rd64(idx, kEntryTableRel + k * 16ull), rd64(idx, kEntryTableRel + k * 16ull + 8), static_cast<int>(k), false});

    std::set<uint64_t> offs{fsize_};
    for (auto& r : raw) if (r.off) offs.insert(r.off);
    std::map<uint64_t, uint64_t> nextof;
    for (auto it = offs.begin(); std::next(it) != offs.end(); ++it) nextof[*it] = *std::next(it);

    entries_.clear();
    for (size_t k = 0; k < raw.size(); ++k) {
        ForgeEntry e;
        e.idx = k; e.uid = raw[k].uid; e.offset = raw[k].off;
        if (raw[k].off) {
            if (auto n = read_name(raw[k].off)) { e.name = *n; e.has_name = true; }
            auto it = nextof.find(raw[k].off);
            e.size = (it != nextof.end() ? it->second : fsize_) - raw[k].off;
        }
        if (raw[k].header) e.header_reloff = raw[k].extra; else e.table_index = raw[k].extra;
        entries_.push_back(std::move(e));
    }
}

const ForgeEntry* ForgeFile::find(const std::string& name) const {
    const ForgeEntry* hit = nullptr;
    for (auto& e : entries_) if (e.has_name && !e.name.empty() && e.name == name) hit = &e;
    return hit;
}

Bytes ForgeFile::read_resource(const ForgeEntry& e) const {
    if (!e.offset) return {};
    return read_at(e.offset, e.size);
}

}  // namespace pop
