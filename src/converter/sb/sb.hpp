// sb.hpp -- SoundBao v2 (port of pop2k8_tools/soundbao_v2) + the whole DLC build.
#pragma once
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>

#include "core/bundle.hpp"
#include "core/forge.hpp"
#include "core/resources.hpp"

namespace pop::sb {

struct Blob {
    int64_t tag = -1;     // u32 in front of the entry's size (language id / discarded u32); -1 = None
    size_t pos = 0;       // payload offset in the walked buffer
    Bytes data;
};
// S.A.soundbao_blobs: every SoundBao platform payload of the resource at `off`, in order.
std::vector<Blob> walk_blobs(const Bytes& body, size_t off, bool be);

// soundbao_v2 key: (forge, bundle, resource, occurrence) [+ blob index]
struct ResKey {
    int forge;             // 0 = dlcworld, 1 = lod_dlc
    std::string bundle, res;
    int occ;
    auto tie() const { return std::tie(forge, bundle, res, occ); }
    bool operator<(const ResKey& o) const { return tie() < o.tie(); }
    bool operator==(const ResKey& o) const { return tie() == o.tie(); }
};
struct BlobKey {
    ResKey r;
    int j;
    bool operator<(const BlobKey& o) const { return std::tie(r, j) < std::tie(o.r, o.j); }
    bool operator==(const BlobKey& o) const { return r == o.r && j == o.j; }
};

struct Product {
    std::string kind;
    std::optional<Bytes> rec;
    std::optional<std::pair<uint32_t, Bytes>> comp;                     // (cid, companion blob)
    std::optional<std::tuple<std::string, uint32_t, Bytes>> entry;      // (lang, cid, streamed payload)
    std::optional<std::pair<uint32_t, Bytes>> newcomp;
    std::optional<uint32_t> add_retail_comp;
    bool sub5child = false;
    std::string how;
};

struct AudioRec {
    BlobKey key;
    std::string verdict;   // "TWIN" or other
    std::string status;
    std::optional<std::string> lang;
    uint32_t cid = 0;
};

struct Inputs {
    std::string ps3_dlc_dir;                  // the console DLC folder: dataps3_* (PS3) or Data360_* (Xbox 360) forges
    bool x360 = false;                        // set by detect_platform(): the folder holds Xbox 360 files
    std::optional<std::string> vgmstream;     // folder (or exe) of vgmstream-cli, which decodes the Xbox 360 XMA audio
    std::string retail_dir;                   // PC install
    std::optional<std::string> ps3_base_dir;  // optional: PS3 base game (audio for 453 records)
    std::string out_dir;
    std::optional<std::string> dev_products; // DEV: products.bin from gen/export_products.py
    bool check_products = false;              // DEV: compute products in C++ and diff with dev_products
    int threads = 0;
};

// true if `dir` holds the Xbox 360 DLC forges (Data360_DLCWorld.forge), false for the PS3 ones
bool is_x360_dir(const std::string& dir);

// Build every output forge. Returns 0 on success.
int build_all(const Inputs& in);

}  // namespace pop::sb
