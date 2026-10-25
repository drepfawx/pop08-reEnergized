// converter.hpp -- schema-driven PS3 (BE) -> PC (LE) serialized-object converter.
//
// A line-for-line port of convert_serialized_ps3_to_pc.Converter (plus forge_explorer's
// convert_resource dispatch). The Python walk leans on Python semantics that decide which
// fallback a resource ends up in, so they are reproduced exactly:
//   * slices clamp: emit_u32/emit_raw past the end emit fewer bytes but still advance p;
//   * struct.unpack_from / s[p] past the end raise (PyError) -- NOT a Desync, so the walk's
//     `except Desync` does not catch it and it escapes to the outermost handler;
//   * per-instance flags (_actingclip_gap_absent, ...) and _blob_shrink / _opaque are NOT
//     rolled back on backtracking.
#pragma once
#include <functional>
#include <optional>

#include "core/bytes.hpp"
#include "core/schema.hpp"

namespace pop {

struct Desync {};     // convert_serialized_ps3_to_pc.Desync
struct PyError {};    // any other Python exception (struct.error, IndexError, ...)

class Converter {
public:
    Converter(const uint8_t* data, size_t len, bool be);

    // parse one node at p (Converter.parse_node)
    void parse_node();

    // SoundBao platform payloads: if set, replaces emit_soundbao_payload(size). Must consume
    // `size` source bytes and may rewrite the size word the caller emitted (at out.size()-4).
    std::function<void(Converter&, uint32_t size)> soundbao_hook;

    // Source platform: false = PS3 (default), true = Xbox 360. Both are big-endian; the compiled blobs differ.
    bool x360 = false;

    const uint8_t* s;
    size_t n;
    size_t p = 0;
    Bytes out;
    bool be;
    int uid_width = 4;
    bool dynprops = true;
    bool last_node_raw = false;
    size_t last_node_tail_raw = 0;
    std::string cur_resource_name;

    // helpers usable by hooks
    void emit_u32();
    void emit_u16();
    void emit_raw(size_t k);
    uint32_t peek_u32() const;
    int64_t blob_shrink = 0;

private:
    const Schema& S;
    std::optional<uint32_t> cur_th;
    std::optional<size_t> cur_node_end;
    bool in_mesh_blob = false;
    bool syncwith_speed_gap_pending = false;
    bool speed_ending_gap_pending = false;
    bool actingclip_trailing_run_absent = false;
    bool autoblink_gap_count_done = false;
    bool actingclip_gap_absent = false;
    bool setposclip_gap_absent = false;
    std::vector<std::pair<size_t, size_t>> opaque;
    int nodes_raw = 0;

    uint32_t u32at(size_t off) const;      // struct.unpack_from(f+'I') -- raises PyError
    uint16_t u16at(size_t off) const;
    uint8_t byteat(size_t off) const;      // self.s[off] -- raises PyError
    uint8_t peek_u8() const { return byteat(p); }
    bool in_T(uint32_t th) const { return S.has(th); }
    bool peek_empty_ref_placeholder() const;
    void emit_uid8();
    void emit_value(int width, bool uid = false, bool u64_swap = false);
    void emit_string(bool in_body = true);
    void emit_byte_array();
    void emit_managed_uid8(uint32_t th);
    void skip_object_allocator_manifest(uint32_t th);
    void emit_soundbao_payload(uint32_t size);
    void parse_dynamic_properties();
    void parse_field(uint32_t nh, int64_t fth, uint32_t tr, const Field* next_field);
    size_t array_count(std::optional<uint32_t> fixed_n, uint32_t cap = 100000);
    size_t array_count_u16_fallback(std::optional<uint32_t> fixed_n);
    bool looks_like_array_header(size_t pos, std::optional<uint32_t> want_fth = std::nullopt) const;
    void empty_aware_refarray(int64_t fth, const Field* next_field);

    using Validator = std::function<bool()>;
    Validator next_refarray_flag_validator(size_t remaining);
    Validator strong_resync_validator(size_t max_bytes = 2000);
    Validator next_objarray_header_validator(bool u8);
    Validator next_field_validator(const Field* next_field);

    void parse_array_element(bool u8 = true, const Validator& validate_next = nullptr,
                             std::optional<uint32_t> forced_type = std::nullopt, size_t skip_fields = 0);
    void parse_array_element_uid();
    bool retry_trim_trailing_ambiguous(const std::vector<Field>& fields, size_t start_p, size_t start_out,
                                       const Validator& validate_next, size_t max_drop = 6);
    void parse_animtrack_keyframes(int vu, int vpk);
    bool walk_fields_dfs(const std::vector<Field>& fields, size_t idx, std::optional<size_t> end_pos);
    void parse_node_inner();

    // compiled-blob fixups
    void fix_compiled_mesh_blob(size_t o0);
    void fix_compiled_environment_mesh_blob(size_t o0);
    void fix_compiled_mesh_instance_blob(size_t o0);
    void fix_compiled_environment_mesh_instance_blob(size_t o0);
    void fix_compiled_grass_pattern_blob(size_t o0);
    void fix_compiled_grass_instance_blob(size_t o0);
    void fix_animation_node(size_t start_pos);
    void note_opaque(size_t o0);
    void translate_bake_handles(size_t start_pos);
};

// forge_explorer.convert_resource: convert one resource of a bundle body; nullopt = "no
// converter" (the caller copies the source bytes). `soundbao_hook` as above (may be empty).
std::optional<Bytes> convert_resource(const Bytes& body, size_t off, size_t size, bool be,
                                      const std::string& name,
                                      const std::function<void(Converter&, uint32_t)>& soundbao_hook = nullptr,
                                      bool x360 = false);

}  // namespace pop
