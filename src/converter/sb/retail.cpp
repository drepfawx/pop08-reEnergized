#include "sb/retail.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <mutex>

#include "sb/util.hpp"

namespace fs = std::filesystem;

namespace pop::sb {

static std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

Retail::Retail(const std::string& dir, int threads) : dir_(dir), threads_(threads) {
    for (auto& de : fs::directory_iterator(dir)) {
        if (!de.is_regular_file()) continue;
        std::string fn = de.path().filename().string();
        std::string lo = lower(fn);
        if (lo.size() < 6 || lo.substr(lo.size() - 6) != ".forge") continue;
        bool skip = false;
        for (const char* s : {"stream", "copy", "dlc", ".bak", "mybuild"})
            if (lo.find(s) != std::string::npos) skip = true;
        if (!skip) forges.push_back(fn);
    }
    std::sort(forges.begin(), forges.end());   // Python sorted(os.listdir()): code-point order
    for (int fi = 0; fi < static_cast<int>(forges.size()); ++fi) {
        ForgeFile fo((fs::path(dir) / forges[fi]).string(), true);
        std::vector<const ForgeEntry*> ents;
        for (auto& e : fo.entries()) if (e.offset) ents.push_back(&e);
        struct Part { std::vector<uint32_t> hashes; std::vector<RRes> res; };
        std::vector<Part> parts(ents.size());
        parallel_for(ents.size(), threads, [&](size_t k) {
            const ForgeEntry& e = *ents[k];
            Bundle b;
            try { b = parse_bundle(fo.read_resource(e), false); } catch (...) { return; }
            Part& pt = parts[k];
            for (auto& en : b.entries) pt.hashes.push_back(en.hash);
            for (auto& r : list_resources(b, false)) {
                if (r.typehash != kSoundBaoTh) continue;
                RRes rr;
                rr.forge = fi;
                rr.bundle = e.name;
                rr.entry = e.idx;
                rr.res = r.i;
                rr.name = r.name;
                rr.hash = r.hash;
                std::vector<Blob> bl;
                try { bl = walk_blobs(b.body.data, r.body_off, false); } catch (...) { rr.walk_ok = false; }
                for (auto& x : bl) {
                    RBlob rb;
                    rb.tag = x.tag;
                    rb.len = static_cast<uint32_t>(x.data.size());
                    if (x.data.size() >= 0x24) rb.cls = L(x.data, 0x20) >> 24;
                    rb.id = blob_id(r.name, x.data, false);
                    rb.companion = rb.cls && (*rb.cls == 0x30 || *rb.cls == 0x50);
                    if (!rb.companion) rb.data = std::move(x.data);
                    rr.blobs.push_back(std::move(rb));
                }
                pt.res.push_back(std::move(rr));
            }
        });
        for (auto& pt : parts) {
            table_hashes.insert(pt.hashes.begin(), pt.hashes.end());
            for (auto& r : pt.res) sb.push_back(std::move(r));
        }
    }
    for (size_t i = 0; i < sb.size(); ++i) {
        by_name[sb[i].name].push_back(i);
        std::set<uint32_t> ids;
        for (auto& b : sb[i].blobs) if (b.id) ids.insert(*b.id);
        for (uint32_t id : ids) by_blob_id[id].push_back(i);
    }
}

int Retail::forge_index(const std::string& fn) const {
    for (int i = 0; i < static_cast<int>(forges.size()); ++i) if (forges[i] == fn) return i;
    return -1;
}

std::vector<Bytes> Retail::fetch(const std::vector<Req>& reqs) {
    std::vector<Bytes> out(reqs.size());
    std::map<int, std::map<size_t, std::vector<size_t>>> plan;   // forge -> entry -> req indices
    for (size_t i = 0; i < reqs.size(); ++i) plan[sb[reqs[i].sb].forge][sb[reqs[i].sb].entry].push_back(i);
    for (auto& [fi, byent] : plan) {
        ForgeFile fo((fs::path(dir_) / forges[fi]).string(), true);
        std::vector<std::pair<size_t, std::vector<size_t>>> jobs(byent.begin(), byent.end());
        parallel_for(jobs.size(), threads_, [&](size_t k) {
            const ForgeEntry& e = fo.entries()[jobs[k].first];
            Bundle b = parse_bundle(fo.read_resource(e), false);
            auto rs = list_resources(b, false);
            for (size_t qi : jobs[k].second) {
                const RRes& r = sb[reqs[qi].sb];
                const ResInfo& ri = rs.at(r.res);
                if (reqs[qi].blob < 0) {
                    out[qi] = Bytes(b.body.data.begin() + ri.body_off, b.body.data.begin() + ri.body_off + ri.size);
                } else {
                    auto bl = walk_blobs(b.body.data, ri.body_off, false);
                    out[qi] = std::move(bl.at(static_cast<size_t>(reqs[qi].blob)).data);
                }
            }
        });
    }
    return out;
}

}  // namespace pop::sb
