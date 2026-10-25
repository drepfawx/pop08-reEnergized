// build.cpp -- the whole DLC build: converted DataPC_DLCWorld / DataPC_lod_dlc (non-SoundBao
// resources through the serialized converter, SoundBao through the soundbao_v2 rules) and the
// DataPC_StreamedSounds*_dlc forges. Port of repack_dlc_native.py + soundbao_v2/s5_build.py,
// building straight from the PS3 forges (the Python pipeline patched an intermediate "base" build;
// every value that base contributed is reproduced here -- see gemini_* below).
#include "shaders/shadergen.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <unordered_map>

#include "core/converter.hpp"
#include "audio/xma.hpp"
#include "core/forge_write.hpp"
#include "sb/products.hpp"
#include "sb/pyset.hpp"
#include "sb/retail.hpp"
#include "sb/sb.hpp"
#include "sb/util.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>

namespace fs = std::filesystem;

namespace pop::sb {

static double mem_gb() {
    PROCESS_MEMORY_COUNTERS pmc{};
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
    return pmc.PeakWorkingSetSize / 1e9;
}

namespace tables {
#include "core/sb_tables.inc"
}

// ---------------------------------------------------------------------------------------------
std::vector<Blob> walk_blobs(const Bytes& body, size_t off, bool be) {
    std::vector<Blob> got;
    Converter c(body.data(), body.size(), be);
    c.p = off;
    c.soundbao_hook = [&](Converter& cv, uint32_t size) {
        size_t p = cv.p;
        bool dup = false;
        for (auto& g : got) if (g.pos == p) { dup = true; break; }
        if (!dup) {
            Blob b;
            b.pos = p;
            if (p >= 8) {
                if (p - 8 + 4 > body.size()) throw PyError{};
                b.tag = rd32(body, p - 8, be);
            }
            size_t e = std::min<size_t>(p + size, body.size());
            b.data.assign(body.begin() + std::min(p, body.size()), body.begin() + e);
            got.push_back(std::move(b));
        }
        cv.emit_raw(size);
    };
    c.parse_node();
    std::sort(got.begin(), got.end(), [](const Blob& a, const Blob& b) { return a.pos < b.pos; });
    return got;
}

namespace {

const char* const kPs3Forges[2] = {"dataps3_dlcworld.forge", "dataps3_lod_dlc.forge"};   // also the keys of the twin plan
const char* const kX360Forges[2] = {"Data360_DLCWorld.forge", "Data360_lod_dlc.forge"};
const char* const kPcForges[2] = {"DataPC_DLCWorld.forge", "DataPC_lod_dlc.forge"};
constexpr uint32_t TEMPLATE_CID = 0x46a48a;

int tagof(const std::string& lang) {
    if (lang == "English") return 1;
    if (lang == "French") return 2;
    if (lang == "Spanish") return 3;
    if (lang == "German") return 5;
    if (lang == "Italian") return 8;
    throw FormatError("unknown language " + lang);
}
const char* cap(const std::string& lang) {
    if (lang == "English") return "Eng";
    if (lang == "French") return "Fre";
    if (lang == "Spanish") return "Spa";
    if (lang == "German") return "Ger";
    if (lang == "Italian") return "Ita";
    return "";
}

struct Log {
    FILE* f = nullptr;
    std::mutex mu;
    std::map<std::string, long long> st;
    void stat(const std::string& k, long long n = 1) { std::lock_guard<std::mutex> lk(mu); st[k] += n; }
    template <class... A> void log(const char* fmt, A... a) {
        std::lock_guard<std::mutex> lk(mu);
        if (f) { std::fprintf(f, fmt, a...); std::fputc('\n', f); }
    }
};

// ---- PS3 DLC forge, decoded ----
struct Ps3Forge {
    std::string file;
    std::unique_ptr<ForgeFile> fo;
    std::vector<std::optional<Bundle>> bundles;         // by entry idx (nullopt: not a bundle)
    std::vector<std::vector<ResInfo>> res;              // by entry idx
};

struct Ps3Res {
    ResKey key;
    size_t entry, res;
    std::optional<std::vector<Blob>> blobs;
};

// ---- DEV product import (gen/export_products.py) ----
struct Reader {
    const Bytes& b;
    size_t p = 0;
    uint8_t u8() { return b.at(p++); }
    uint16_t u16() { uint16_t v = rd16(b, p); p += 2; return v; }
    uint32_t u32() { uint32_t v = rd32(b, p); p += 4; return v; }
    std::string str() { uint16_t n = u16(); std::string s(reinterpret_cast<const char*>(&b[p]), n); p += n; return s; }
    std::optional<Bytes> blob() {
        uint32_t n = u32();
        if (n == 0xffffffffu) return std::nullopt;
        Bytes r(b.begin() + p, b.begin() + p + n);
        p += n;
        return r;
    }
    BlobKey key() {
        BlobKey k;
        k.r.forge = u8();
        k.r.bundle = str();
        k.r.res = str();
        k.r.occ = u16();
        k.j = u16();
        return k;
    }
};

// ---------------------------------------------------------------------------------------------
struct Ctx {
    Inputs in;
    Log L;
    std::unique_ptr<Retail> ret;
    Ps3Forge ps3[2];
    std::vector<Ps3Res> ps3res;                                     // S.walk order, both forges
    std::map<ResKey, const Ps3Res*> ps3res_by_key;
    std::map<BlobKey, const Blob*> blob;                            // key -> PS3 blob
    std::map<BlobKey, Bytes> twin;                                  // plan: TWIN key -> PC twin blob
    std::vector<std::pair<BlobKey, Product>> prod_list;             // products, dict order
    std::map<BlobKey, size_t> prod;                                 // key -> index in prod_list
    std::vector<AudioRec> recs_list;
    std::map<BlobKey, size_t> recs;
    std::map<uint32_t, std::pair<Bytes, Bytes>> layers;             // id -> (pc record, container), dict order kept below
    std::vector<uint32_t> layers_order;
    // s5 state
    std::map<std::tuple<int, std::string, uint32_t>, std::map<int, Bytes>> memcomp;
    std::map<std::pair<int, std::string>, std::map<uint32_t, Bytes>> newcomps;
    std::set<std::tuple<int, std::string, std::string>> drop;
    std::map<std::pair<int, std::string>, std::set<uint32_t>> adds;
    std::vector<std::pair<int, std::string>> adds_order;             // dict insertion order
    std::map<std::pair<int, std::string>, PySet> adds_py;             // the same sets, CPython order
    std::set<uint32_t> layer_ids;
    std::map<uint32_t, std::tuple<Bytes, uint32_t, size_t>> retail_res;   // cid -> (resource, table hash, nblobs)
    std::map<std::string, uint32_t> dlc_names, boot_names;
    std::set<uint32_t> uids;
    std::map<uint32_t, uint32_t> uid_of;
    std::set<uint32_t> gemini_cache;
    std::map<std::string, Bytes> gemini_framing;                    // resource name -> retail resource

    const Product* product(const BlobKey& k) const {
        auto it = prod.find(k);
        return it == prod.end() ? nullptr : &prod_list[it->second].second;
    }
    const AudioRec* rec(const BlobKey& k) const {
        auto it = recs.find(k);
        return it == recs.end() ? nullptr : &recs_list[it->second];
    }
    bool is_twin(const BlobKey& k) const { return twin.count(k) != 0; }
};

// ---------------------------------------------------------------------------------------------
// PS3 DLC forges: decode every bundle, walk every SoundBao resource (s1_scan.walk order)
void load_ps3(Ctx& c) {
    for (int f = 0; f < 2; ++f) {
        Ps3Forge& pf = c.ps3[f];
        pf.file = c.in.x360 ? kX360Forges[f] : kPs3Forges[f];
        pf.fo = std::make_unique<ForgeFile>((fs::path(c.in.ps3_dlc_dir) / pf.file).string());
        size_t ne = pf.fo->entries().size();
        pf.bundles.resize(ne);
        pf.res.resize(ne);
        std::vector<std::vector<Ps3Res>> parts(ne);
        parallel_for(ne, c.in.threads, [&](size_t i) {
            const ForgeEntry& e = pf.fo->entries()[i];
            if (!e.offset) return;
            try { pf.bundles[i] = parse_bundle(pf.fo->read_resource(e), true); } catch (...) { return; }
            pf.res[i] = list_resources(*pf.bundles[i], true);
            std::map<std::string, int> occ;
            for (auto& r : pf.res[i]) {
                if (r.typehash != kSoundBaoTh) continue;
                Ps3Res pr;
                pr.key = {f, e.name, r.name, ++occ[r.name]};
                pr.entry = i;
                pr.res = r.i;
                try { pr.blobs = walk_blobs(pf.bundles[i]->body.data, r.body_off, true); } catch (...) {}
                parts[i].push_back(std::move(pr));
            }
        });
        for (auto& p : parts) for (auto& r : p) c.ps3res.push_back(std::move(r));
    }
    for (auto& r : c.ps3res) c.ps3res_by_key[r.key] = &r;
    for (auto& r : c.ps3res)
        if (r.blobs)
            for (size_t j = 0; j < r.blobs->size(); ++j) c.blob[{r.key, static_cast<int>(j)}] = &(*r.blobs)[j];
}

// TWIN plan: embedded keys + retail locations; bytes from the user's retail install
void load_plan(Ctx& c) {
    using namespace tables;
    std::map<std::tuple<int, std::string, std::string>, std::vector<size_t>> loc;   // (forge, bundle, name) -> sb idx
    for (size_t i = 0; i < c.ret->sb.size(); ++i) {
        const RRes& r = c.ret->sb[i];
        loc[{r.forge, r.bundle, r.name}].push_back(i);
    }
    std::vector<Retail::Req> reqs;
    std::vector<BlobKey> req_keys;
    size_t missing = 0;
    for (const auto& t : kSbTwins) {
        std::string pf = kSbStrings[t.forge];
        BlobKey k{{pf == kPs3Forges[0] ? 0 : 1, kSbStrings[t.bundle], kSbStrings[t.res], t.occ}, t.j};
        auto bi = c.blob.find(k);
        if (bi == c.blob.end()) { ++missing; continue; }
        auto id = blob_id(k.r.res, bi->second->data, true);
        int rf = c.ret->forge_index(kSbStrings[t.rforge]);
        auto li = loc.find({rf, kSbStrings[t.rbundle], kSbStrings[t.rres]});
        bool found = false;
        if (id && li != loc.end()) {
            int n = 0;
            for (size_t si : li->second) {
                const RRes& r = c.ret->sb[si];
                for (size_t bj = 0; bj < r.blobs.size(); ++bj) {
                    const RBlob& rb = r.blobs[bj];
                    if (rb.id != id || rb.tag != static_cast<int64_t>(t.rtag)) continue;
                    if (n++ != t.rocc) continue;
                    if (rb.companion) { reqs.push_back({si, static_cast<int>(bj)}); req_keys.push_back(k); }
                    else c.twin[k] = rb.data;
                    found = true;
                    break;
                }
                if (found) break;
            }
        }
        if (!found) ++missing;
    }
    auto got = c.ret->fetch(reqs);
    for (size_t i = 0; i < reqs.size(); ++i) c.twin[req_keys[i]] = std::move(got[i]);
    std::printf("  plan: %zu twins resolved from retail, %zu missing\n", c.twin.size(), missing);
    if (missing) c.L.stat("TWIN_UNRESOLVED", static_cast<long long>(missing));
    for (auto cid : kGeminiRetailCompanions) c.gemini_cache.insert(cid);
}

void load_dev_products(Ctx& c) {
    Bytes b = read_file(*c.in.dev_products);
    Reader r{b};
    static const std::string kForge[2] = {kPs3Forges[0], kPs3Forges[1]};
    while (r.p < b.size()) {
        char t = static_cast<char>(r.u8());
        if (t == 'P') {
            BlobKey k = r.key();
            Product p;
            p.kind = r.str();
            p.rec = r.blob();
            uint32_t cc = r.u32();
            auto cb = r.blob();
            if (cc) p.comp = std::make_pair(cc - 1, *cb);
            std::string el = r.str();
            uint32_t ec = r.u32();
            auto eb = r.blob();
            if (eb) p.entry = std::make_tuple(el, ec, *eb);
            uint32_t nc = r.u32();
            auto nb = r.blob();
            if (nc) p.newcomp = std::make_pair(nc - 1, *nb);
            uint32_t ar = r.u32();
            if (ar) p.add_retail_comp = ar - 1;
            p.sub5child = r.u8() != 0;
            p.how = r.str();
            c.prod[k] = c.prod_list.size();
            c.prod_list.push_back({k, std::move(p)});
        } else if (t == 'A') {
            AudioRec a;
            a.key = r.key();
            a.verdict = r.str();
            a.status = r.str();
            std::string lang = r.str();
            if (!lang.empty()) a.lang = lang;
            auto bi = c.blob.find(a.key);
            if (bi != c.blob.end()) a.cid = B(bi->second->data, 0x44);
            c.recs[a.key] = c.recs_list.size();
            c.recs_list.push_back(std::move(a));
        } else if (t == 'L') {
            uint32_t id = r.u32();
            auto rec = r.blob();
            auto cont = r.blob();
            if (!c.layers.count(id)) c.layers_order.push_back(id);
            c.layers[id] = {*rec, *cont};
        } else {
            throw FormatError("bad dev products file");
        }
    }
    std::printf("  dev products: %zu products, %zu audio records, %zu layers\n", c.prod_list.size(), c.recs_list.size(),
                c.layers.size());
}

// ---------------------------------------------------------------------------------------------
// s5_build.load (the parts derived from products / records)
void s5_load(Ctx& c) {
    for (auto& [k, p] : c.prod_list) {
        if (p.kind == "mem") {
            const AudioRec* r = c.rec(k);
            int tag = !r->lang ? 0 : tagof(*r->lang);
            c.memcomp[{k.r.forge, k.r.bundle, p.comp->first}][tag] = p.comp->second;
        }
    }
    for (auto& [k, p] : c.prod_list)
        if (p.newcomp) c.newcomps[{k.r.forge, k.r.bundle}][p.newcomp->first] = p.newcomp->second;
    std::set<std::tuple<int, std::string, uint32_t>> memuse;
    for (auto& r : c.recs_list) {
        const Product* p = c.product(r.key);
        const Bytes* rec = nullptr;
        if (p && p->rec) rec = &*p->rec;
        else if (r.verdict == "TWIN") rec = &c.twin.at(r.key);
        if (rec && L(*rec, 0x58) == 0) memuse.insert({r.key.r.forge, r.key.r.bundle, L(*rec, 0x44)});
    }
    for (auto& [k, p] : c.prod_list) {
        if (p.sub5child && p.how == "inb") {
            uint32_t cid = c.rec(k)->cid;
            if (!memuse.count({k.r.forge, k.r.bundle, cid})) c.drop.insert({k.r.forge, k.r.bundle, bao_name(cid)});
        }
    }
    for (auto& d : c.drop) c.L.log("drop: %s %s %s", kPs3Forges[std::get<0>(d)], std::get<1>(d).c_str(), std::get<2>(d).c_str());
    for (auto& r : c.recs_list) {
        const Product* p = c.product(r.key);
        auto add = [&](uint32_t cid) {
            std::pair<int, std::string> k{r.key.r.forge, r.key.r.bundle};
            if (!c.adds.count(k)) c.adds_order.push_back(k);
            c.adds[k].insert(cid);
            c.adds_py[k].add(cid);
        };
        if (p && p->rec) {
            if (p->add_retail_comp) add(*p->add_retail_comp);
            continue;
        }
        const std::string suf = "_NOPRECOMP";
        bool noprecomp = r.status.size() >= suf.size() && r.status.compare(r.status.size() - suf.size(), suf.size(), suf) == 0;
        if (r.verdict == "TWIN" && (r.status == "TWIN_MEM_NOCOMP" || noprecomp)) add(L(c.twin.at(r.key), 0x44));
    }
    for (auto& pr : c.ps3res) {
        if (!pr.blobs) continue;
        for (size_t j = 0; j < pr.blobs->size(); ++j) {
            const Bytes& bl = (*pr.blobs)[j].data;
            BlobKey k{pr.key, static_cast<int>(j)};
            if (bl.size() >= 0x30 && (B(bl, 0x20) >> 24) == 0x20 && B(bl, 0x2c) == 6 && !c.is_twin(k)) c.layer_ids.insert(B(bl, 0x28));
        }
    }
}

// s5_build.preload_retail_resources: whole retail resource BAO_0x<cid> for every cid a DLC bundle
// must receive (+ the template); the copy with the most blobs wins, first on ties.
void s5_preload(Ctx& c) {
    // need = {TEMPLATE_CID}; for v in c.adds.values(): need |= v   -- iterated in CPython set order
    PySet need;
    need.add(TEMPLATE_CID);
    for (auto& k : c.adds_order) need.merge(c.adds_py.at(k));
    // where[(fn, bn)] -> cids, dict insertion order; byforge[fn][bn] likewise
    std::vector<std::pair<int, std::string>> where_order;
    std::map<std::pair<int, std::string>, std::set<uint32_t>> where;
    for (uint64_t cid64 : need.order()) {
        uint32_t cid = static_cast<uint32_t>(cid64);
        auto bi = c.ret->by_blob_id.find(cid);
        if (bi == c.ret->by_blob_id.end()) continue;
        for (size_t si : bi->second) {           // retail_blobs[cid] order: scan order, then blob order
            const RRes& r = c.ret->sb[si];
            for (auto& b : r.blobs) {
                if (b.id != cid) continue;
                if (b.len >= 0x24 && b.cls && (*b.cls == 0x30 || *b.cls == 0x50)) {
                    std::pair<int, std::string> k{r.forge, r.bundle};
                    if (!where.count(k)) where_order.push_back(k);
                    where[k].insert(cid);
                }
            }
        }
    }
    std::vector<int> forge_order;
    std::map<int, std::map<std::string, std::set<uint32_t>>> byforge;
    for (auto& k : where_order) {
        if (!byforge.count(k.first)) forge_order.push_back(k.first);
        byforge[k.first][k.second] = where[k];
    }
    // for fn in byforge (order): for e in entries: bundle in bundles -> BAO_0x<cid> resources;
    // keep the copy with the most blobs, strictly-greater replaces (first wins ties)
    std::map<uint32_t, std::pair<size_t, size_t>> best;   // cid -> (sb index, nblobs)
    for (int fi : forge_order) {
        const auto& bundles = byforge[fi];
        for (size_t si = 0; si < c.ret->sb.size(); ++si) {      // sb is in entry/resource order per forge
            const RRes& r = c.ret->sb[si];
            if (r.forge != fi) continue;
            auto bi = bundles.find(r.bundle);
            if (bi == bundles.end() || r.name.rfind("BAO_0x", 0) != 0) continue;
            auto cid = hex_after_0x(r.name.substr(6));
            if (!cid || !bi->second.count(*cid)) continue;
            size_t nbl = r.blobs.size();
            auto it = best.find(*cid);
            if (it == best.end() || nbl > it->second.second) best[*cid] = {si, nbl};
        }
    }
    std::vector<Retail::Req> reqs;
    std::vector<std::tuple<uint32_t, uint32_t, size_t>> meta;
    for (auto& [cid, v] : best) {
        reqs.push_back({v.first, -1});
        meta.push_back({cid, c.ret->sb[v.first].hash, v.second});
    }
    auto got = c.ret->fetch(reqs);
    for (size_t i = 0; i < reqs.size(); ++i)
        c.retail_res[std::get<0>(meta[i])] = {std::move(got[i]), std::get<1>(meta[i]), std::get<2>(meta[i])};
    std::printf("  retail companion resources: %zu\n", c.retail_res.size());
}

// An Xbox 360 in-memory data companion that nothing converts (no product, not retail's own data) would reach
// the PC forge as raw XMA. The PS3 files simply do not carry such data, so the build drops these resources.
bool x360_unused_companion(const Ctx& c, const ResKey& rk) {
    if (!c.in.x360) return false;
    auto it = c.ps3res_by_key.find(rk);
    if (it == c.ps3res_by_key.end() || !it->second->blobs || it->second->blobs->empty()) return false;
    const auto& blobs = *it->second->blobs;
    for (size_t j = 0; j < blobs.size(); ++j) {
        const Bytes& bd = blobs[j].data;
        const uint32_t cls = bd.size() >= 0x24 ? B(bd, 0x20) >> 24 : 0;
        if (cls != 0x30 && cls != 0x50) return false;
        auto cid = blob_id(rk.res, bd, true);
        if (c.is_twin({rk, static_cast<int>(j)}) || (cid && c.memcomp.count({rk.forge, rk.bundle, *cid}))) return false;
    }
    return true;
}

// s5_build.plan_names
void s5_plan_names(Ctx& c) {
    long long multi = 0;
    for (int f = 0; f < 2; ++f) {
        const Ps3Forge& pf = c.ps3[f];
        for (size_t i = 0; i < pf.bundles.size(); ++i) {
            if (!pf.bundles[i]) continue;
            std::map<std::string, int> occ;
            for (auto& r : pf.res[i]) {
                const int o = r.typehash == kSoundBaoTh ? ++occ[r.name] : 0;
                if (r.typehash == kSoundBaoTh && x360_unused_companion(c, {f, pf.fo->entries()[i].name, r.name, o})) continue;
                if (r.typehash == kSoundBaoTh && r.name.rfind("BAO_0x", 0) == 0) {
                    auto it = c.dlc_names.find(r.name);
                    if (it == c.dlc_names.end()) c.dlc_names[r.name] = r.hash;
                    else if (it->second != r.hash) ++multi;
                }
            }
        }
    }
    for (auto& [k, cids] : c.adds) {
        for (uint32_t cid : cids) {
            auto rr = c.retail_res.find(cid);
            if (rr == c.retail_res.end()) continue;
            std::string nm = bao_name(cid);
            auto it = c.dlc_names.find(nm);
            if (it == c.dlc_names.end()) c.dlc_names[nm] = std::get<1>(rr->second);
            else if (it->second != std::get<1>(rr->second)) ++multi;
        }
    }
    int dp = c.ret->forge_index("DataPC.forge");
    for (const RRes& r : c.ret->sb)
        if (r.forge == dp && r.bundle == "Game Bootstrap" && r.name.rfind("BAO_0x", 0) == 0) c.boot_names[r.name] = r.hash;
    for (auto& d : c.drop) c.dlc_names.erase(std::get<2>(d));
    c.L.stat("name_multi_uid", multi);
    std::printf("  plan_names: %zu DLC names (%lld with a 2nd uid), %zu bootstrap names\n", c.dlc_names.size(), multi,
                c.boot_names.size());
}

// s5_build.used_uids: every bundle-table hash of retail + the DLC forges
void s5_uids(Ctx& c) {
    c.uids = c.ret->table_hashes;
    for (int f = 0; f < 2; ++f)
        for (auto& b : c.ps3[f].bundles)
            if (b) for (auto& e : b->entries) c.uids.insert(e.hash);
}

// Gemini's conversion of an embedded layer record (NSE.convert_soundbao_payload, class 0x20
// subtype 6 -> soundbao_atomic.convert_layer_record; STREAM_FORGE_DIR was unset in that run)
std::optional<Bytes> gemini_convert_layer_container(const Bytes& buf, size_t off) {
    auto rd = [&](size_t o) { return rd32(buf, off + o, true); };
    if (off > buf.size()) return std::nullopt;
    Bytes out(buf.begin() + off, buf.end());
    if (out.size() < 0x5c || rd(0) != 0x00100009) return std::nullopt;
    uint32_t layer_max = rd(0x08);
    if (!(layer_max >= 1 && layer_max <= 64)) return std::nullopt;
    uint32_t block_count = rd(0x0c);
    auto wr = [&](size_t o, uint32_t v) { set32(out, o, v); };
    size_t hdr_words = 0x5c + size_t(layer_max) * 4;
    if (hdr_words > out.size()) return std::nullopt;
    size_t header_size = hdr_words;
    for (uint32_t i = 0; i < layer_max; ++i) header_size += rd(0x5c + i * 4);
    for (size_t o = 0; o < hdr_words; o += 4) wr(o, rd(o));
    size_t phys = header_size;
    uint32_t next_size = rd(0x18);
    uint32_t read = 0;
    while (read < block_count && next_size && phys + 0x08 + size_t(layer_max) * 4 <= out.size()) {
        uint32_t nxt = rd(phys + 4);
        wr(phys, rd(phys));
        wr(phys + 4, nxt);
        for (uint32_t i = 0; i < layer_max; ++i) wr(phys + 8 + i * 4, rd(phys + 8 + i * 4));
        phys += next_size;
        next_size = nxt;
        ++read;
    }
    return out;
}

Bytes gemini_layer_blob(const Bytes& payload) {
    // parse_records: first marker; record from there to the end
    size_t m = SIZE_MAX;
    for (size_t i = 0; i + 4 <= payload.size(); ++i)
        if (payload[i] == 0x02 && payload[i + 1] == 0x1f && payload[i + 2] == 0x00 && (payload[i + 3] == 0x10 || payload[i + 3] == 0x11)) { m = i; break; }
    auto fallback = [&](size_t off) {
        Bytes rest(payload.begin() + off, payload.end());
        Bytes o = swap_record(rest);
        o.insert(o.end(), {0xff, 0xff, 0xff, 0xff});
        Bytes r(payload.begin(), payload.begin() + off);
        r.insert(r.end(), o.begin(), o.end());
        return r;
    };
    if (m == SIZE_MAX) {
        Bytes o = swap_record(payload);
        if (payload.size() >= 24) o.insert(o.end(), {0xff, 0xff, 0xff, 0xff});
        return o;
    }
    Bytes rec(payload.begin() + m, payload.end());
    Bytes prefix(payload.begin(), payload.begin() + m);
    const size_t PS3_BASE = 0xA4;
    uint32_t embed_off = rec.size() > 0x78 ? B(rec, 0x74) : 0;
    size_t s = PS3_BASE + embed_off;
    std::optional<Bytes> conv;
    bool has = s + 4 <= rec.size() && B(rec, s) == 0x00100009;
    if (!has) {
        Bytes r2 = swap_record(rec);
        if (r2.size() >= PS3_BASE) {
            Bytes o(r2.begin(), r2.begin() + PS3_BASE);
            o.insert(o.end(), {0, 0, 0, 0});
            o.insert(o.end(), r2.begin() + PS3_BASE, r2.end());
            conv = o;
        }
    } else {
        Bytes head = swap_record(Bytes(rec.begin(), rec.begin() + s));
        if (head.size() >= PS3_BASE) {
            Bytes h(head.begin(), head.begin() + PS3_BASE);
            h.insert(h.end(), {0, 0, 0, 0});
            h.insert(h.end(), head.begin() + PS3_BASE, head.end());
            uint32_t total = rec.size() > 0x70 ? B(rec, 0x6c) : 0;
            uint32_t embed = rec.size() > 0x7c ? B(rec, 0x78) : 0;
            if (embed && total && embed < total) {
                // prefetch record: needs the streamed companion, unavailable in that run -> None
            } else {
                auto body = gemini_convert_layer_container(rec, s);
                if (body) { h.insert(h.end(), body->begin(), body->end()); conv = h; }
            }
        }
    }
    if (!conv) return fallback(m);
    prefix.insert(prefix.end(), conv->begin(), conv->end());
    return prefix;
}

// s5_build.blob_for
std::optional<Bytes> blob_for(Ctx& c, const BlobKey& key, int64_t tag, const Bytes& b) {
    bool is_twin = c.is_twin(key);
    std::optional<uint32_t> cls, sub;
    if (b.size() >= 0x24) cls = B(b, 0x20) >> 24;
    if (b.size() >= 0x30) sub = B(b, 0x2c);
    if (cls == 0x20u && sub == 1u) {
        const Product* p = c.product(key);
        if (p && p->rec) { c.L.stat("rec_" + p->kind); return keep_identity(*p->rec, b); }
        if (is_twin) { c.L.stat("rec_twin"); return keep_identity(c.twin.at(key), b); }
        c.L.stat("rec_UNHANDLED");
        return std::nullopt;
    }
    if (cls == 0x30u || cls == 0x50u) {
        auto cid = blob_id(key.r.res, b, true);
        if (cid) {
            auto it = c.memcomp.find({key.r.forge, key.r.bundle, *cid});
            if (it != c.memcomp.end() && (it->second.count(static_cast<int>(tag)) || it->second.count(0))) {
                c.L.stat("comp_product");
                auto t = it->second.find(static_cast<int>(tag));
                return t != it->second.end() ? t->second : it->second.at(0);
            }
        }
        if (is_twin) { c.L.stat("comp_twin"); return keep_identity(c.twin.at(key), b); }
        c.L.stat("comp_unreferenced_raw");
        Bytes h(b.begin(), b.begin() + std::min<size_t>(0x28, b.size()));
        Bytes o = swap_all(h);
        if (b.size() > 0x28) o.insert(o.end(), b.begin() + 0x28, b.end());
        return o;
    }
    if (is_twin) {
        char t[32];
        std::snprintf(t, sizeof t, "twin_%x_%s", cls ? *cls : 0, sub ? std::to_string(*sub).c_str() : "None");
        c.L.stat(t);
        return keep_identity(c.twin.at(key), b);
    }
    if (cls == 0x10u || cls == 0x70u) { c.L.stat(cls == 0x10u ? "rule_10" : "rule_70"); return swap_all(b); }
    if (cls == 0x20u && sub && (*sub == 2 || *sub == 3 || *sub == 4 || *sub == 5 || *sub == 8)) {
        c.L.stat("rule_20_" + std::to_string(*sub));
        Bytes t = swap_all(b);
        Bytes o(t.begin(), t.begin() + std::min<size_t>(0xA4, t.size()));
        o.insert(o.end(), {0, 0, 0, 0});
        if (t.size() > 0xA4) o.insert(o.end(), t.begin() + 0xA4, t.end());
        return o;
    }
    if (cls == 0x20u && sub == 6u && c.layers.count(B(b, 0x28))) {
        c.L.stat("layer_rebuilt");
        return keep_identity(c.layers.at(B(b, 0x28)).first, b);
    }
    if (cls == 0x20u && sub == 6u) {
        c.L.stat("layer_deployed");
        return gemini_layer_blob(b);
    }
    c.L.stat("UNHANDLED");
    return std::nullopt;
}

// s5_build.splice on a little-endian resource (the Gemini-cache retail framing)
std::optional<Bytes> splice(const Bytes& res, const std::vector<Bytes>& newblobs) {
    std::vector<Blob> old;
    try { old = walk_blobs(res, 0, false); } catch (...) { return std::nullopt; }
    if (old.size() != newblobs.size()) return std::nullopt;
    Bytes out;
    size_t cur = 0;
    for (size_t i = 0; i < old.size(); ++i) {
        size_t p = old[i].pos;
        if (p < 4 || rd32(res, p - 4) != old[i].data.size()) return std::nullopt;
        out.insert(out.end(), res.begin() + cur, res.begin() + (p - 4));
        put32(out, static_cast<uint32_t>(newblobs[i].size()));
        out.insert(out.end(), newblobs[i].begin(), newblobs[i].end());
        cur = p + old[i].data.size();
    }
    out.insert(out.end(), res.begin() + cur, res.end());
    int64_t delta = static_cast<int64_t>(out.size()) - static_cast<int64_t>(res.size());
    set32(out, 4, static_cast<uint32_t>(rd32(out, 4) + delta));
    std::vector<Blob> chk;
    try { chk = walk_blobs(out, 0, false); } catch (...) { return std::nullopt; }
    if (chk.size() != newblobs.size()) return std::nullopt;
    for (size_t i = 0; i < chk.size(); ++i) if (chk[i].data != newblobs[i]) return std::nullopt;
    return out;
}

size_t deps_pos(const Bytes& res) { return 12 + (L(res, 8) & 0xffff) + 1 + 12; }

Bytes set_deps(const Bytes& res, const std::vector<uint32_t>& deps) {
    size_t p = deps_pos(res);
    uint32_t n = L(res, p);
    std::vector<uint32_t> old;
    for (uint32_t i = 0; i < n; ++i) old.push_back(L(res, p + 4 + 4 * i));
    if (old == deps) return res;
    Bytes out(res.begin(), res.begin() + p);
    put32(out, static_cast<uint32_t>(deps.size()));
    for (uint32_t u : deps) put32(out, u);
    out.insert(out.end(), res.begin() + p + 4 + 4 * size_t(n), res.end());
    set32(out, 4, static_cast<uint32_t>(L(res, 4) + 4 * (static_cast<int64_t>(deps.size()) - n)));
    return out;
}

bool is_audio_rec(const Bytes& bl) { return bl.size() >= 0xa8 && (L(bl, 0x20) >> 24) == 0x20 && L(bl, 0x2c) == 1; }

std::vector<uint32_t> record_deps(Ctx& c, const std::vector<Bytes>& blobs, const std::map<std::string, uint32_t>& uid_here) {
    std::vector<uint32_t> want;
    for (auto& bl : blobs) {
        if (!is_audio_rec(bl)) continue;
        std::string nm = bao_name(L(bl, 0x44));
        std::optional<uint32_t> u;
        if (auto it = uid_here.find(nm); it != uid_here.end()) u = it->second;
        if (!u) if (auto it = c.dlc_names.find(nm); it != c.dlc_names.end()) u = it->second;
        if (!u) if (auto it = c.boot_names.find(nm); it != c.boot_names.end()) u = it->second;
        if (u && std::find(want.begin(), want.end(), *u) == want.end()) want.push_back(*u);
    }
    return want;
}

std::pair<uint32_t, Bytes> new_companion_resource(Ctx& c, uint32_t cid, const Bytes& blob) {
    auto& [tb, th, n] = c.retail_res.at(TEMPLATE_CID);
    (void)n;
    std::string name = bao_name(cid);
    uint32_t uid;
    auto it = c.uid_of.find(cid);
    if (it == c.uid_of.end()) {
        uid = crc32(reinterpret_cast<const uint8_t*>(name.data()), name.size());
        while (c.uids.count(uid) || uid == 0) ++uid;
        c.uids.insert(uid);
        c.uid_of[cid] = uid;
        if (!c.dlc_names.count(name)) c.dlc_names[name] = uid;
    } else {
        uid = it->second;
    }
    Bytes r(tb);
    std::memcpy(r.data() + 12, name.data(), 14);
    set32(r, 27, uid);
    set32(r, 35, cid);
    auto sp = splice(r, {blob});
    if (!sp) throw FormatError("new companion resource splice failed");
    return {uid, *sp};
}

// ---------------------------------------------------------------------------------------------
// one DLC bundle, phase 1 (parallel): every resource converted (non-SoundBao) or rebuilt
// (SoundBao framing + decided blobs); phase 2 (serial, forge/entry order like s5's patch_forge):
// adds, dependencies, assembly.
struct Prepared {
    std::vector<std::optional<Bytes>> outres;   // nullopt = dropped
    std::vector<bool> is_sb;
    std::set<std::string> names;
};

Prepared prepare_bundle(Ctx& c, int f, size_t entry) {
    const Ps3Forge& pf = c.ps3[f];
    const Bundle& b = *pf.bundles[entry];
    const auto& rs = pf.res[entry];
    const std::string bn = pf.fo->entries()[entry].name;
    const Bytes& body = b.body.data;
    Prepared P;
    P.outres.resize(rs.size());
    P.is_sb.assign(rs.size(), false);
    std::map<std::string, int> occ;
    for (auto& r : rs) P.names.insert(r.name);
    for (size_t i = 0; i < rs.size(); ++i) {
        const ResInfo& r = rs[i];
        Bytes src(body.begin() + r.body_off, body.begin() + std::min<size_t>(r.body_off + r.size, body.size()));
        if (r.size == 0) { P.outres[i] = Bytes(); continue; }
        if (r.typehash != kSoundBaoTh) {
            std::optional<Bytes> conv;
            if (r.typehash) conv = convert_resource(body, r.body_off, r.size, true, r.name, nullptr, c.in.x360);
            P.outres[i] = conv ? std::move(*conv) : src;
            continue;
        }
        P.is_sb[i] = true;
        ResKey rk{f, bn, r.name, ++occ[r.name]};
        if (c.drop.count({f, bn, r.name})) {
            c.L.stat("companion_dropped");
            c.L.log("dropped orphan companion %s %s", bn.c_str(), r.name.c_str());
            P.names.erase(r.name);
            continue;
        }
        const Ps3Res* pr = nullptr;
        if (auto it = c.ps3res_by_key.find(rk); it != c.ps3res_by_key.end()) pr = it->second;
        if (x360_unused_companion(c, rk)) {
            c.L.stat("x360_companion_dropped");
            P.names.erase(r.name);
            continue;
        }
        std::vector<Bytes> nb;
        if (pr && pr->blobs) {
            for (size_t j = 0; j < pr->blobs->size(); ++j) {
                const Blob& bl = (*pr->blobs)[j];
                auto d = blob_for(c, {rk, static_cast<int>(j)}, bl.tag, bl.data);
                if (!d) { c.L.stat("resource_fallback"); d = swap_all(bl.data); }
                nb.push_back(std::move(*d));
            }
        } else {
            c.L.stat("PS3_WALK_FAILED");
            c.L.log("PS3 SoundBao walk failed %s %s", bn.c_str(), r.name.c_str());
        }
        std::optional<Bytes> res;
        auto gf = c.gemini_framing.find(r.name);
        std::optional<uint32_t> gcid;
        if (r.size >= 12 && r.name.find("BAO_0x") != std::string::npos) gcid = hex_after_0x(r.name);
        if (gcid && c.gemini_cache.count(*gcid)) {
            if (gf == c.gemini_framing.end()) throw FormatError("retail resource missing: " + r.name);
            res = splice(gf->second, nb);
            if (!res) {
                c.L.stat("SPLICE_FAIL");
                c.L.log("SPLICE FAIL (retail framing, base kept) %s %s", bn.c_str(), r.name.c_str());
                res = gf->second;
            }
        } else {
            size_t k = 0;
            bool bad = false;
            auto hook = [&](Converter& cv, uint32_t size) {
                if (k >= nb.size()) { bad = true; cv.emit_raw(size); return; }
                const Bytes& blob = nb[k++];
                if (cv.out.size() >= 4) set32(cv.out, cv.out.size() - 4, static_cast<uint32_t>(blob.size()));
                cv.out.insert(cv.out.end(), blob.begin(), blob.end());
                cv.p += size;
                cv.blob_shrink -= static_cast<int64_t>(blob.size()) - static_cast<int64_t>(size);
            };
            try {
                Converter cv(body.data(), body.size(), true);
                cv.x360 = c.in.x360;
                cv.cur_resource_name = r.name;
                cv.soundbao_hook = hook;
                cv.p = r.body_off;
                cv.parse_node();
                res = std::move(cv.out);
            } catch (...) {
                res.reset();
            }
            if (!res || bad || k != nb.size()) {
                c.L.stat("SB_FRAMING_FAIL");
                c.L.log("SoundBao framing failed %s %s", bn.c_str(), r.name.c_str());
                if (!res) res = src;
            }
        }
        P.outres[i] = std::move(*res);
    }
    return P;
}

Bytes finish_bundle(Ctx& c, int f, size_t entry, const Bytes& raw, Prepared& P) {
    const Ps3Forge& pf = c.ps3[f];
    const Bundle& b = *pf.bundles[entry];
    const auto& rs = pf.res[entry];
    const std::string bn = pf.fo->entries()[entry].name;
    auto& outres = P.outres;
    auto& names = P.names;
    // adds: retail companion resources, then brand-new companion resources
    std::vector<std::pair<uint32_t, Bytes>> adds;
    if (auto it = c.adds.find({f, bn}); it != c.adds.end()) {
        for (uint32_t cid : it->second) {
            std::string nm = bao_name(cid);
            if (names.count(nm)) { c.L.stat("add_skipped_name_present"); c.L.log("add skipped, name present %s %s", bn.c_str(), nm.c_str()); continue; }
            auto rr = c.retail_res.find(cid);
            if (rr == c.retail_res.end()) { c.L.stat("ADD_MISSING_RETAIL"); c.L.log("retail companion resource not found %s %s", bn.c_str(), nm.c_str()); continue; }
            adds.push_back({std::get<1>(rr->second), std::get<0>(rr->second)});
            names.insert(nm);
            c.L.stat("add_retail_companion");
        }
    }
    if (auto it = c.newcomps.find({f, bn}); it != c.newcomps.end()) {
        for (auto& [cid, blob] : it->second) {
            std::string nm = bao_name(cid);
            if (names.count(nm)) { c.L.stat("NEWCOMP_NAME_PRESENT"); continue; }
            auto nc = new_companion_resource(c, cid, blob);
            c.L.log("new companion resource %s %s uid %08x", bn.c_str(), nm.c_str(), nc.first);
            adds.push_back(std::move(nc));
            names.insert(nm);
            c.L.stat("new_companion_resource");
        }
    }
    // dependencies (after every addition is known; same-bundle names first)
    std::map<std::string, uint32_t> uid_here;
    for (size_t i = 0; i < rs.size(); ++i)
        if (!(P.is_sb[i] && !outres[i])) uid_here[rs[i].name] = rs[i].hash;
    for (auto& [h, rb] : adds) {
        uint32_t nl = L(rb, 8) & 0xffff;
        uid_here[std::string(reinterpret_cast<const char*>(&rb[12]), nl)] = h;
    }
    for (size_t i = 0; i < rs.size(); ++i) {
        if (!P.is_sb[i] || !outres[i]) continue;
        std::vector<Bytes> blobs;
        try { for (auto& x : walk_blobs(*outres[i], 0, false)) blobs.push_back(std::move(x.data)); } catch (...) { continue; }
        bool any = false;
        for (auto& bl : blobs) if (is_audio_rec(bl)) any = true;
        if (!any) continue;
        auto want = record_deps(c, blobs, uid_here);
        Bytes nw = set_deps(*outres[i], want);
        if (nw != *outres[i]) { outres[i] = std::move(nw); c.L.stat("deps_rewritten"); }
    }
    // assemble: table (PS3 hashes kept) + body
    Bytes table, nbody;
    size_t count = adds.size();
    for (size_t i = 0; i < rs.size(); ++i) if (outres[i]) ++count;
    put16(table, static_cast<uint16_t>(count));
    for (size_t i = 0; i < rs.size(); ++i) {
        if (!outres[i]) continue;
        put32(table, rs[i].hash);
        put32(table, static_cast<uint32_t>(outres[i]->size()));
        nbody.insert(nbody.end(), outres[i]->begin(), outres[i]->end());
    }
    for (auto& [h, rb] : adds) {
        put32(table, h);
        put32(table, static_cast<uint32_t>(rb.size()));
        nbody.insert(nbody.end(), rb.begin(), rb.end());
    }
    Bytes out(raw.begin(), raw.begin() + kSection1Off);
    Bytes s1 = build_section(b.table.ver, b.table.comptype, table.data(), table.size());
    Bytes s2 = build_section(b.body.ver, b.body.comptype, nbody.data(), nbody.size());
    set32(out, kScalarHeaderOff + 4, static_cast<uint32_t>(s1.size() + s2.size()));
    out.insert(out.end(), s1.begin(), s1.end());
    out.insert(out.end(), s2.begin(), s2.end());
    return out;
}

void build_dlc_forge(Ctx& c, int f) {
    auto t0 = std::chrono::steady_clock::now();
    const Ps3Forge& pf = c.ps3[f];
    const auto& ents = pf.fo->entries();
    std::map<size_t, Bytes> converted;
    std::vector<Bytes> reps(ents.size());
    std::vector<size_t> bl;
    for (size_t i = 0; i < ents.size(); ++i) {
        reps[i] = pf.fo->read_resource(ents[i]);
        if (ents[i].has_name && pf.bundles[i] && !reps[i].empty()) bl.push_back(i);
    }
    std::vector<Prepared> prep(bl.size());
    parallel_for(bl.size(), c.in.threads, [&](size_t k) { prep[k] = prepare_bundle(c, f, bl[k]); });
    std::vector<Bytes> fin(bl.size());
    // finish: serial ONLY for the name/uid state (new companions) -- dependency sets depend on it
    for (size_t k = 0; k < bl.size(); ++k) {
        fin[k] = finish_bundle(c, f, bl[k], reps[bl[k]], prep[k]);
        prep[k] = Prepared();   // release the converted resources
    }
    for (size_t k = 0; k < bl.size(); ++k) reps[bl[k]] = std::move(fin[k]);
    // The Python build patched an intermediate forge: s5 re-read each entry as the bytes up to the
    // NEXT entry (popforge sizes), so the physically last entry carried that forge's alignment
    // padding + its 1 MB trailing pad. Bundles s5 left untouched (no SoundBao resource, nothing
    // added) were copied verbatim -- if that is the last one, the pad survives inside the entry.
    {
        size_t last = SIZE_MAX;
        for (size_t i = 0; i < ents.size(); ++i) if (!reps[i].empty()) last = i;
        if (last != SIZE_MAX && ents[last].has_name && pf.bundles[last]) {
            bool touched = c.adds.count({f, ents[last].name}) || c.newcomps.count({f, ents[last].name});
            for (auto& r : pf.res[last]) if (r.typehash == kSoundBaoTh) touched = true;
            if (!touched) {
                size_t pad = ((reps[last].size() + 0x7ff) & ~size_t(0x7ff)) - reps[last].size();
                reps[last].resize(reps[last].size() + pad + 0x100000, 0);
                c.L.stat("last_entry_carries_base_pad");
            }
        }
    }
    for (size_t i = 0; i < ents.size(); ++i) converted[i] = std::move(reps[i]);
    std::string op = (fs::path(c.in.out_dir) / kPcForges[f]).string();
    write_converted_forge(*pf.fo, converted, op);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  wrote %s (%.1f MB) in %.1f s\n", kPcForges[f], fs::file_size(op) / 1e6, ms / 1000.0);
}

void build_streamed(Ctx& c) {
    std::map<std::string, std::map<uint32_t, Bytes>> per;
    for (auto& [k, p] : c.prod_list) {
        if (!p.entry) continue;
        auto& [lang, cid, payload] = *p.entry;
        auto& d = per[lang];
        auto it = d.find(cid);
        if (it != d.end()) {
            if (it->second.size() != payload.size()) { c.L.stat("ENTRY_SIZE_CONFLICT"); c.L.log("ENTRY SIZE CONFLICT %s %08x", lang.c_str(), cid); }
            else c.L.stat("entry_dup_same_size");
            continue;
        }
        d[cid] = payload;
    }
    for (uint32_t id : c.layers_order) { per["Common"][id] = c.layers.at(id).second; c.L.stat("entry_layer_rebuilt"); }
    for (uint32_t id : c.layer_ids)
        if (!per["Common"].count(id) && !c.layers.count(id)) c.L.stat("entry_layer_NOT_CARRIED(base build only)");
    Bytes tmpl = read_file((fs::path(c.in.retail_dir) / "DataPC_StreamedSounds.forge").string());
    for (auto& [lang, d] : per) {
        std::string name = lang == "Common" ? "DataPC_StreamedSounds_dlc.forge"
                                            : std::string("DataPC_StreamedSounds") + cap(lang) + "_dlc.forge";
        std::vector<StreamEntry> ents;
        for (auto& [cid, pl] : d) {
            char nm[64];
            std::snprintf(nm, sizeof nm, "%s_BAO_0x%08x", lang.c_str(), cid);
            ents.push_back({nm, cid, pl});
        }
        Bytes out = build_streamed_forge(tmpl, ents);
        write_file((fs::path(c.in.out_dir) / name).string(), out);
        std::printf("  wrote %s: %zu entries (%.1f MB)\n", name.c_str(), ents.size(), out.size() / 1e6);
    }
}


// DEV: compare the C++ products with gen/export_products.py's dump of the Python ones
void check_products(Ctx& c, const std::string& file) {
    Ctx py;
    py.in = c.in;
    py.in.dev_products = file;
    for (auto& [k, v] : c.blob) py.blob[k] = v;
    load_dev_products(py);
    std::map<std::string, long long> st;
    // audio records
    for (auto& a : c.recs_list) {
        const AudioRec* b = py.rec(a.key);
        if (!b) { st["rec_missing_in_python"]++; continue; }
        if (a.verdict != b->verdict) st["rec_verdict_diff"]++;
        else if (a.status != b->status) { st["rec_status_diff"]++; if (st["rec_status_diff"] <= 5) std::printf("  status %s/%s: %s vs %s\n", a.key.r.bundle.c_str(), a.key.r.res.c_str(), a.status.c_str(), b->status.c_str()); }
        else if (a.lang != b->lang) st["rec_lang_diff"]++;
        else st["rec_same"]++;
    }
    if (c.recs_list.size() != py.recs_list.size()) std::printf("  record count %zu vs %zu\n", c.recs_list.size(), py.recs_list.size());
    // products
    for (auto& [k, p] : c.prod_list) {
        const Product* q = py.product(k);
        if (!q) { st["prod_missing_in_python"]++; continue; }
        std::string pk = p.kind;
        if (p.kind != q->kind) {
            st["kind_diff " + q->kind + "->" + p.kind]++;
            if (st["kind_diff " + q->kind + "->" + p.kind] <= 3)
                std::printf("  kind %s/%s/%d: python %s, c++ %s (how %s vs %s)\n", k.r.bundle.c_str(), k.r.res.c_str(), k.j, q->kind.c_str(), p.kind.c_str(), q->how.c_str(), p.how.c_str());
            continue;
        }
        st[pk + "_kind_same"]++;
        if (p.rec.has_value() != q->rec.has_value()) st[pk + "_rec_presence_diff"]++;
        else if (p.rec && *p.rec != *q->rec) {
            // which fields differ
            std::string f;
            for (size_t o = 0; o + 4 <= std::min(p.rec->size(), q->rec->size()); o += 4)
                if (L(*p.rec, o) != L(*q->rec, o)) { char t[16]; std::snprintf(t, sizeof t, "%zx,", o); f += t; }
            st[pk + "_rec_diff[" + f + "]"]++;
        } else if (p.rec) st[pk + "_rec_same"]++;
        if (p.comp.has_value() != q->comp.has_value()) st[pk + "_comp_presence_diff"]++;
        else if (p.comp) {
            if (p.comp->second == q->comp->second) st[pk + "_comp_same"]++;
            else {
                const Bytes &a2 = p.comp->second, &b2 = q->comp->second;
                size_t nd = 0, n = std::min(a2.size(), b2.size());
                for (size_t i = 0x28; i + 1 < n; i += 2) if (a2[i] != b2[i] || a2[i + 1] != b2[i + 1]) ++nd;
                char t[96];
                std::snprintf(t, sizeof t, "_comp_diff(len %s)", a2.size() == b2.size() ? "same" : "differs");
                st[pk + t]++;
                st[pk + "_comp_samples_differing"] += static_cast<long long>(nd);
                st[pk + "_comp_samples_total"] += static_cast<long long>((n - 0x28) / 2);
            }
        }
        if (p.newcomp.has_value() != q->newcomp.has_value()) st[pk + "_newcomp_presence_diff"]++;
        else if (p.newcomp) st[pk + (p.newcomp->second == q->newcomp->second ? "_newcomp_same" : "_newcomp_diff")]++;
        if (p.entry.has_value() != q->entry.has_value()) st[pk + "_entry_presence_diff"]++;
        else if (p.entry) {
            auto& [la, ca, pa] = *p.entry;
            auto& [lb, cb, pb2] = *q->entry;
            if (la != lb || ca != cb) st[pk + "_entry_key_diff"]++;
            else if (pa.size() == pb2.size()) st[pk + "_entry_samesize"]++;
            else st[pk + "_entry_size_diff"]++;
        }
        if (p.add_retail_comp != q->add_retail_comp) st[pk + "_add_retail_comp_diff"]++;
        if (p.sub5child != q->sub5child) st[pk + "_sub5child_diff"]++;
        if (p.how != q->how) st[pk + "_how_diff"]++;
    }
    for (auto& [k, p] : py.prod_list) if (!c.product(k)) st["prod_missing_in_cpp"]++;
    for (auto& [id, v] : c.layers) {
        auto it = py.layers.find(id);
        if (it == py.layers.end()) { st["layer_missing_in_python"]++; continue; }
        st[v.first == it->second.first ? "layer_rec_same" : "layer_rec_diff"]++;
        st[v.second.size() == it->second.second.size() ? "layer_cont_samesize" : "layer_cont_sizediff"]++;
    }
    std::printf("  ---- product check vs %s ----\n", file.c_str());
    for (auto& [k, v] : st) std::printf("  %-60s %lld\n", k.c_str(), v);
}
}  // namespace

bool is_x360_dir(const std::string& dir) {
    return fs::exists(fs::path(dir) / kX360Forges[0]) && !fs::exists(fs::path(dir) / kPs3Forges[0]);
}

int build_all(const Inputs& in) {
    if (in.vgmstream) audio::set_vgmstream(*in.vgmstream);
    if (in.x360 && !audio::vgmstream_available()) {
        std::fprintf(stderr, "error: Xbox 360 audio needs vgmstream-cli (use --vgmstream <folder> or set POP2K8_VGMSTREAM)\n");
        return 1;
    }
    auto t0 = std::chrono::steady_clock::now();
    auto el = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    Ctx c;
    c.in = in;
    fs::create_directories(in.out_dir);
    c.L.f = std::fopen((fs::path(in.out_dir) / "build.log").string().c_str(), "w");
    std::printf("[1/6] scanning retail install %s\n", in.retail_dir.c_str());
    c.ret = std::make_unique<Retail>(in.retail_dir, in.threads);
    std::printf("      %zu forges, %zu SoundBao resources, %zu table hashes (%.1f s, peak %.1f GB)\n", c.ret->forges.size(),
                c.ret->sb.size(), c.ret->table_hashes.size(), el(), mem_gb());
    std::printf("[2/6] decoding %s DLC forges\n", in.x360 ? "Xbox 360" : "PS3");
    load_ps3(c);
    std::printf("      %zu SoundBao resources (%.1f s, peak %.1f GB)\n", c.ps3res.size(), el(), mem_gb());
    std::printf("[3/6] twin plan\n");
    load_plan(c);
    std::printf("[4/6] audio products\n");
    if (in.dev_products && !in.check_products) {
        load_dev_products(c);
    } else {
        Ps3Blobs pb;
        for (auto& r : c.ps3res) pb.res.push_back({r.key, r.blobs ? &*r.blobs : nullptr});
        ProductInputs pi{&pb, &c.twin, c.ret.get(), in.ps3_dlc_dir, in.x360, in.ps3_base_dir, in.threads};
        ProductResult R = make_products(pi);
        for (auto& a : R.recs) { c.recs[a.key] = c.recs_list.size(); c.recs_list.push_back(a); }
        for (auto& [k, p] : R.products) { c.prod[k] = c.prod_list.size(); c.prod_list.push_back({k, std::move(p)}); }
        for (auto& [id, v] : R.layers) { c.layers_order.push_back(id); c.layers[id] = v; }
        for (auto& [k, v] : R.stats) c.L.stat("product_" + k, v);
        std::printf("      %zu audio records, %zu products, %zu layers\n", c.recs_list.size(), c.prod_list.size(), c.layers.size());
        if (std::getenv("POP2K8_RECLOG")) {   // DEV: one line per audio record, to diff a PS3 run against an Xbox 360 run
            FILE* rf = nullptr;
            if (fopen_s(&rf, (fs::path(in.out_dir) / "records.txt").string().c_str(), "w") == 0 && rf) {
                for (auto& a : c.recs_list) {
                    const Product* p = c.product(a.key);
                    auto tw = c.twin.find(a.key);
                    std::fprintf(rf, "%d|%s|%s|%d|%d\t%s\t%s\t%s\t%s\t%08x\t%08x\t%s\n", a.key.r.forge, a.key.r.bundle.c_str(), a.key.r.res.c_str(), a.key.r.occ, a.key.j,
                                 a.verdict.c_str(), a.status.c_str(), p ? p->kind.c_str() : "-", p ? p->how.c_str() : "", a.cid,
                                 tw != c.twin.end() ? L(tw->second, 0x44) : 0u, a.lang ? a.lang->c_str() : "");
                }
                std::fclose(rf);
            }
        }
        if (in.check_products) check_products(c, *in.dev_products);
    }
    std::printf("      (%.1f s, peak %.1f GB)\n", el(), mem_gb());
    std::printf("[5/6] SoundBao build\n");
    s5_load(c);
    s5_preload(c);
    s5_uids(c);
    s5_plan_names(c);
    {
        std::vector<Retail::Req> reqs;
        std::vector<std::string> nms;
        std::set<std::string> want;
        for (auto& pr : c.ps3res) {
            auto cid = pr.key.res.find("BAO_0x") != std::string::npos ? hex_after_0x(pr.key.res) : std::nullopt;
            if (cid && c.gemini_cache.count(*cid)) want.insert(pr.key.res);
        }
        for (auto& nm : want) {
            auto ni = c.ret->by_name.find(nm);
            if (ni == c.ret->by_name.end()) continue;
            reqs.push_back({ni->second.front(), -1});
            nms.push_back(nm);
        }
        auto got = c.ret->fetch(reqs);
        for (size_t i = 0; i < nms.size(); ++i) c.gemini_framing[nms[i]] = std::move(got[i]);
        std::printf("  retail-framed companions: %zu\n", c.gemini_framing.size());
    }
    std::printf("[6/6] writing forges\n");
    for (int f = 0; f < 2; ++f) build_dlc_forge(c, f);
    build_streamed(c);
    if (in.x360) {
        std::printf("[+] shader bank: skipped for Xbox 360 files (the PC bank from the PS3 build is kept)\n");
    } else {
        // the PC shader bank: the user's retail bank + every DLC permutation it lacks, compiled natively
        // from the bank's own HLSL (shaders/shadergen.hpp). Nothing of the retail bank is shipped.
        std::printf("[+] shader bank\n");
        // after an install the game's own bank is ours; the original is kept as *.retail_bak
        fs::path retailBank = fs::path(in.retail_dir) / "ekshaderspccompress.bin.retail_bak";
        if (!fs::exists(retailBank)) retailBank = fs::path(in.retail_dir) / "ekshaderspccompress.bin";
        const fs::path dlcBank = fs::path(in.ps3_dlc_dir) / "ekshadersps3compress_dlc.bin";
        auto R = pop::shaders::build_shader_bank(retailBank.string(), fs::exists(dlcBank) ? dlcBank.string() : "",
                                                 (fs::path(in.out_dir) / "ekshaderspccompress.bin").string());
        std::printf("      %d retail + %d generated permutations, %d failed (%.1f s)\n", R.retail, R.generated, R.failed, el());
        if (R.retail != 8732) std::printf("      note: the input bank has %d permutations, retail has 8732\n", R.retail);
        for (auto& e : R.errors) c.L.log("  shader: %s", e.c_str());
        c.L.stat("shader_generated", R.generated);
        c.L.stat("shader_failed", R.failed);
    }
    for (auto& [k, v] : c.L.st) c.L.log("  %-40s %lld", k.c_str(), v);
    if (c.L.f) std::fclose(c.L.f);
    for (auto& [k, v] : c.L.st) std::printf("  %-40s %lld\n", k.c_str(), v);
    std::printf("done in %.1f s (peak memory %.1f GB)\n", el(), mem_gb());
    return 0;
}

}  // namespace pop::sb
