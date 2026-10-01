#include "core/schema.hpp"

#include <mutex>

namespace pop {

#include "core/schema_data.inc"

static std::mutex g_cache_mu;

const Schema& Schema::get() {
    static Schema s;
    return s;
}

Schema::Schema() {
    for (const auto& t : kTypes) types_[t.th] = &t;
    for (size_t i = 0; i < kNameHashes_n; ++i) names_.insert(kNameHashes[i]);
    for (size_t i = 0; i < kRefArrayFieldNames_n; ++i) ref_array_.insert(kRefArrayFieldNames[i]);
    for (size_t i = 0; i < kOptionalRefArrayFieldNames_n; ++i) opt_ref_array_.insert(kOptionalRefArrayFieldNames[i]);
    for (size_t i = 0; i < kForceObjArrayFieldNames_n; ++i) force_obj_array_.insert(kForceObjArrayFieldNames[i]);
    for (size_t i = 0; i < kU16CountScalarArrayFieldNames_n; ++i) u16_scalar_.insert(kU16CountScalarArrayFieldNames[i]);
    for (size_t i = 0; i < kRefHelper1cArrayFieldNames_n; ++i) refhelper1c_.insert(kRefHelper1cArrayFieldNames[i]);
    for (const auto& p : kPrimWidth) prim_[p.kind] = p.width;
    for (const auto& n : kFieldNames) field_names_[n.hash] = n.name;
}

const std::vector<uint32_t>& Schema::chain(uint32_t th) const {
    std::lock_guard<std::mutex> lk(g_cache_mu);
    auto it = chain_cache_.find(th);
    if (it != chain_cache_.end()) return it->second;
    std::vector<uint32_t> c;
    std::unordered_set<uint32_t> seen;
    uint32_t cur = th;
    while (cur != 0 && types_.count(cur) && !seen.count(cur)) {
        seen.insert(cur);
        c.insert(c.begin(), cur);
        cur = types_.at(cur)->parent;
    }
    return chain_cache_.emplace(th, std::move(c)).first->second;
}

bool Schema::in_chain(uint32_t th, uint32_t base) const {
    for (uint32_t x : chain(th)) if (x == base) return true;
    return false;
}

const std::vector<Field>& Schema::walk_fields(uint32_t th, bool dynprops) const {
    uint64_t key = (static_cast<uint64_t>(th) << 1) | (dynprops ? 1 : 0);
    {
        std::lock_guard<std::mutex> lk(g_cache_mu);
        auto it = fields_cache_.find(key);
        if (it != fields_cache_.end()) return it->second;
    }
    std::vector<Field> f;
    for (uint32_t sh : chain(th)) {
        const SchemaType* t = types_.at(sh);
        for (int i = 0; i < t->count; ++i) {
            const SchemaField& sf = kFields[t->first + i];
            if (sf.fl & SERIALIZE_BIT) f.push_back({sf.fl, sf.nh, sf.fth, sf.tr});
        }
    }
    // insert_missing_fields
    for (const auto& spec : kMissingFields) {
        if (spec.leaf != th) continue;
        Field syn{SERIALIZE_BIT, 0, spec.fth, spec.tr};
        if (!spec.after) {
            f.insert(f.begin(), spec.n, syn);
            continue;
        }
        std::vector<Field> nf;
        for (const Field& x : f) {
            nf.push_back(x);
            auto it = field_names_.find(x.nh);
            if (it != field_names_.end() && it->second == spec.after)
                for (int k = 0; k < spec.n; ++k) nf.push_back(syn);
        }
        f.swap(nf);
    }
    // append_trailing_fields
    for (const auto& spec : kTrailingFields) {
        if (spec.leaf != th) continue;
        std::string k = spec.kind;
        if (k == "raw") f.push_back({SERIALIZE_BIT, 0, -6, static_cast<uint32_t>(spec.n)});
        else if (k == "u16") for (int i = 0; i < spec.n; ++i) f.push_back({SERIALIZE_BIT, 0, -5, 0});
        else if (k == "u32") for (int i = 0; i < spec.n; ++i) f.push_back({SERIALIZE_BIT, 0, -3, 0});
        else if (k == "countarray") f.push_back({SERIALIZE_BIT, 0, -8, 0});
        else if (k == "selfval15") f.push_back({SERIALIZE_BIT, 0, -15, 0});
        else if (k == "selfval17") f.push_back({SERIALIZE_BIT, 0, -17, 0});
        else if (k == "selfval19") f.push_back({SERIALIZE_BIT, 0, -19, 0});
    }
    if (dynprops && (C(th) & 2)) f.push_back({SERIALIZE_BIT, 0, -2, 0});
    std::lock_guard<std::mutex> lk(g_cache_mu);
    return fields_cache_.emplace(key, std::move(f)).first->second;
}

bool Schema::anim_track(uint32_t th, int* vu, int* vpk) const {
    for (const auto& a : kAnimTrackFormats)
        if (a.th == th) { *vu = a.vu; *vpk = a.vpk; return true; }
    return false;
}

bool Schema::anim_tag(int tag, int* cw, int* ew, int* grp) const {
    if (tag < 0 || tag >= 76) return false;
    *cw = kAnimTagParams[tag].content_w; *ew = kAnimTagParams[tag].elem_w; *grp = kAnimTagParams[tag].grp;
    return true;
}

const uint16_t* Schema::manifest_perm(size_t len) const {
    for (const auto& m : kManifestPerms) if (static_cast<size_t>(m.len) == len) return m.perm;
    return nullptr;
}

}  // namespace pop
