// products.hpp -- the soundbao_v2 audio stages: s3 (record statuses), s4 (products), s4b (one
// representation per id), s6 (streamed layered music).
#pragma once
#include <map>

#include "sb/retail.hpp"
#include "sb/sb.hpp"

namespace pop::sb {

// Lazily-read StreamedSounds forge (forge_index.Forge): entry table + names, payloads on demand.
class LazyStreamed {
public:
    explicit LazyStreamed(const std::string& path);
    struct Entry { uint64_t off; uint32_t uid, size; std::string name; };
    std::vector<Entry> entries;
    // s3_audio.entries(): id -> (prefix, entry index); later entries win
    std::map<uint32_t, std::pair<std::string, size_t>> by_id;
    Bytes payload(size_t entry) const;                 // without the 440-byte FILEDATA header
    std::string path;
};

struct Ps3Blobs {                       // what the stages need from the PS3 scan
    struct Res { ResKey key; const std::vector<Blob>* blobs; };
    std::vector<Res> res;               // s1_scan order
};

struct ProductInputs {
    const Ps3Blobs* ps3;
    const std::map<BlobKey, Bytes>* twin;
    Retail* retail;
    std::string ps3_dlc_dir;
    bool x360 = false;
    std::optional<std::string> ps3_base_dir;
    int threads = 0;
};

struct ProductResult {
    std::vector<AudioRec> recs;                          // s3 order
    std::vector<std::pair<BlobKey, Product>> products;   // s4 order (then s4b in place)
    std::vector<std::pair<uint32_t, std::pair<Bytes, Bytes>>> layers;   // s6: id -> (record, container)
    std::map<std::string, long long> stats;
};

ProductResult make_products(const ProductInputs& in);
std::vector<std::vector<int16_t>> debug_decode_layers(const Bytes& rec, const Bytes& cont);

}  // namespace pop::sb
