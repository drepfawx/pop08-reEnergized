// retail.hpp -- one parallel pass over the retail PC content forges (the set s1_scan scans:
// every *.forge in the install except stream/copy/dlc/.bak/mybuild), keeping what the SoundBao
// stages need: every bundle-table hash, and every SoundBao resource with its blobs (record /
// event / header blobs in memory; companion blobs by location only, fetched in batches).
#pragma once
#include <map>
#include <set>
#include <unordered_map>

#include "sb/sb.hpp"

namespace pop::sb {

struct RBlob {
    int64_t tag = -1;                  // -1 = None
    uint32_t len = 0;
    std::optional<uint32_t> cls;       // u32@0x20 >> 24 when len >= 0x24
    std::optional<uint32_t> id;        // s1_scan.blob_id
    bool companion = false;            // class 0x30/0x50 (bytes not kept)
    Bytes data;                        // non-companion blobs only
};

struct RRes {
    int forge = 0;          // index into Retail::forges
    std::string bundle;
    size_t entry = 0;       // forge entry idx of the bundle
    size_t res = 0;         // resource index in the bundle
    std::string name;
    uint32_t hash = 0;      // bundle-table hash
    bool walk_ok = true;
    std::vector<RBlob> blobs;
};

class Retail {
public:
    Retail(const std::string& dir, int threads);

    std::vector<std::string> forges;        // file names, sorted (s1_scan order)
    std::set<uint32_t> table_hashes;        // every bundle-table hash (s5 used_uids, retail part)
    std::vector<RRes> sb;                   // every SoundBao resource, scan order
    std::unordered_map<uint32_t, std::vector<size_t>> by_blob_id;   // blob id -> sb indices (scan order, dedup)
    std::map<std::string, std::vector<size_t>> by_name;             // resource name -> sb indices

    const std::string& dir() const { return dir_; }
    int forge_index(const std::string& fn) const;

    // Batch fetch: (sb index, blob index or -1 = the whole resource) -> bytes.
    struct Req { size_t sb; int blob; };
    std::vector<Bytes> fetch(const std::vector<Req>& reqs);

private:
    std::string dir_;
    int threads_;
};

}  // namespace pop::sb
