// schema.hpp -- the POP0 serialization schema (generated from the Python converter's final,
// patched schema by gen/gen_schema.py) + per-type caches the converter needs.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pop {

struct SchemaType { uint32_t th, parent, C; int first, count; };
struct SchemaField { uint32_t fl, nh; int64_t fth; uint32_t tr; };

// A field as the converter walks it. fth < 0 = synthetic field (see convert_serialized_ps3_to_pc).
struct Field { uint32_t fl, nh; int64_t fth; uint32_t tr; };

constexpr uint32_t SERIALIZE_BIT = 0x2000000;

class Schema {
public:
    static const Schema& get();

    bool has(uint32_t th) const { return types_.count(th) != 0; }
    bool has_name(uint32_t h) const { return names_.count(h) != 0; }
    uint32_t parent(uint32_t th) const { return types_.at(th)->parent; }
    uint32_t C(uint32_t th) const { auto it = types_.find(th); return it == types_.end() ? 0 : it->second->C; }
    int field_count(uint32_t th) const { return types_.at(th)->count; }   // ALL fields, serialized or not
    const std::vector<uint32_t>& chain(uint32_t th) const;              // root .. th
    bool in_chain(uint32_t th, uint32_t base) const;
    // serialized fields of the chain + MISSING_FIELDS + TRAILING_FIELDS (+ dynprops if dynprops)
    const std::vector<Field>& walk_fields(uint32_t th, bool dynprops) const;

    bool ref_array(uint32_t nh) const { return ref_array_.count(nh) != 0; }
    bool optional_ref_array(uint32_t nh) const { return opt_ref_array_.count(nh) != 0; }
    bool force_obj_array(uint32_t nh) const { return force_obj_array_.count(nh) != 0; }
    bool u16_count_scalar_array(uint32_t nh) const { return u16_scalar_.count(nh) != 0; }
    bool refhelper1c_array(uint32_t nh) const { return refhelper1c_.count(nh) != 0; }
    int prim_width(int kind, int dflt) const { auto it = prim_.find(kind); return it == prim_.end() ? dflt : it->second; }
    bool prim_has(int kind) const { return prim_.count(kind) != 0; }
    bool anim_track(uint32_t th, int* vu, int* vpk) const;
    bool anim_tag(int tag, int* cw, int* ew, int* grp) const;
    const uint16_t* manifest_perm(size_t len) const;

private:
    Schema();
    std::unordered_map<uint32_t, const SchemaType*> types_;
    std::unordered_set<uint32_t> names_, ref_array_, opt_ref_array_, force_obj_array_, u16_scalar_, refhelper1c_;
    std::unordered_map<int, int> prim_;
    std::unordered_map<uint32_t, std::string> field_names_;
    mutable std::unordered_map<uint32_t, std::vector<uint32_t>> chain_cache_;
    mutable std::unordered_map<uint64_t, std::vector<Field>> fields_cache_;
};

}  // namespace pop
