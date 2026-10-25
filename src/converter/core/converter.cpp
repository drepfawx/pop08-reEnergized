#include "core/converter.hpp"

#include <algorithm>
#include <cmath>
#include <map>

#include "core/xenon_texture.hpp"

namespace pop {

namespace {

constexpr uint32_t CLIP_TYPEHASH = 0xd12bb59;
constexpr uint32_t PLATFORM_VERSION_NH = 0xebb0281f;
constexpr uint32_t SDK_VERSION_NH = 0xabedecac;
constexpr uint32_t PS3_SDK_VERSION = 2359297;
constexpr uint32_t PC_SDK_DEFAULT = 32;
constexpr uint32_t X360_SDK_VERSION = 7776;   // SDKVersion stamped on the compiled resources in the Xbox 360 forges
constexpr uint32_t PS3_PLATFORM_VERSION = 7;
constexpr uint32_t PC_PLATFORM_VERSION = 2;
constexpr uint32_t MESH_BLOB_NH = 0x0dc15c5d;
constexpr uint32_t TEXTURE_BLOB_NH = 0x0dc15c5d;
constexpr uint32_t COMPILED_TEXTUREMAP_TH = 0x13237fe9;
constexpr size_t TEXTURE_HEADER_LEN = 80;
constexpr uint32_t PORTALSTREAM_TH = 0xcda1a5dc;
constexpr uint32_t MANAGED = 0xbb96607d;
constexpr uint32_t OBJECT = 0x2;
constexpr uint32_t OBJECT_ALLOCATOR = 0x22;
constexpr uint32_t CM = 0xfc9e1595;
constexpr uint32_t CEM = 0x703e6c69;
constexpr uint32_t CONTENT_PACKAGE = 0x4db4b1fe;

uint32_t compiled_sdk_target(std::optional<uint32_t> th) {
    if (!th) return PC_SDK_DEFAULT;
    switch (*th) {
    case 0xfc9e1595: return 32;
    case 0x703e6c69: return 32;
    case 0x4368101b: return 7776;
    case 0x13237fe9: return 32;
    default: return PC_SDK_DEFAULT;
    }
}

inline uint32_t be32(const uint8_t* b) { return (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | b[3]; }
inline uint32_t le32(const uint8_t* b) { return uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24); }
inline uint16_t be16(const uint8_t* b) { return static_cast<uint16_t>((b[0] << 8) | b[1]); }
inline void wle32(uint8_t* b, uint32_t v) { b[0] = uint8_t(v); b[1] = uint8_t(v >> 8); b[2] = uint8_t(v >> 16); b[3] = uint8_t(v >> 24); }
inline void wle16(uint8_t* b, uint16_t v) { b[0] = uint8_t(v); b[1] = uint8_t(v >> 8); }
inline void app32le(Bytes& o, uint32_t v) { uint8_t t[4]; wle32(t, v); o.insert(o.end(), t, t + 4); }
inline void app16le(Bytes& o, uint16_t v) { uint8_t t[2]; wle16(t, v); o.insert(o.end(), t, t + 2); }

// Python's struct round trip of a float32: unpack widens to double, pack narrows back.
inline uint32_t float_roundtrip(uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, 4);
    volatile double d = f;
    float g = static_cast<float>(d);
    uint32_t r;
    std::memcpy(&r, &g, 4);
    return r;
}

// reverse buf[a:a+4] with Python slice clamping
inline void rev4(Bytes& b, size_t a) {
    if (a >= b.size()) return;
    size_t e = std::min(a + 4, b.size());
    std::reverse(b.begin() + a, b.begin() + e);
}
inline void rev2(Bytes& b, size_t a) {
    if (a >= b.size()) return;
    size_t e = std::min(a + 2, b.size());
    std::reverse(b.begin() + a, b.begin() + e);
}

// out[j::stride] = region[perm[j]::stride] for count rows
void perm_region(Bytes& buf, size_t start, size_t count, const std::vector<int>& perm) {
    size_t stride = perm.size();
    if (count == 0) return;
    if (start + count * stride > buf.size()) throw PyError{};
    Bytes region(buf.begin() + start, buf.begin() + start + count * stride);
    for (size_t r = 0; r < count; ++r)
        for (size_t j = 0; j < stride; ++j)
            buf[start + r * stride + j] = region[r * stride + perm[j]];
}

std::vector<int> cat(std::initializer_list<std::vector<int>> parts) {
    std::vector<int> r;
    for (auto& p : parts) r.insert(r.end(), p.begin(), p.end());
    return r;
}
std::vector<int> rng(int a, int b) { std::vector<int> r; for (int i = a; i < b; ++i) r.push_back(i); return r; }

const std::vector<int> PERM_S0_28 = {1, 0, 3, 2, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15, 18, 17, 16, 19,
                                     23, 22, 21, 20, 27, 26, 25, 24};
const std::vector<int> PERM_S0_12_F32 = {3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8};
const std::vector<int> PERM_S0_12_S16 = {1, 0, 3, 2, 5, 4, 7, 6, 8, 9, 10, 11};
const std::vector<int> PERM_S0_40 = cat({{3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8}, rng(12, 24),
                                         {27, 26, 25, 24, 31, 30, 29, 28}, rng(32, 40)});

bool mesh_stride12_is_s16(const Bytes& buf, size_t s0, size_t count) {
    const size_t w_off = 6, stride = 12;
    if (count < 8) return false;
    size_t step = std::max<size_t>(1, count / 50);
    // Counter + most_common(1): highest count, first-inserted on ties
    std::vector<std::pair<int, int>> order;   // value, count (insertion order)
    std::map<int, size_t> pos;
    size_t total = 0;
    for (size_t k = 0; k < count; k += step) {
        size_t a = s0 + k * stride + w_off;
        if (a + 2 > buf.size()) throw PyError{};
        int v = std::abs(static_cast<int>(static_cast<int16_t>(be16(&buf[a]))));
        auto it = pos.find(v);
        if (it == pos.end()) { pos[v] = order.size(); order.push_back({v, 1}); }
        else ++order[it->second].second;
        ++total;
    }
    int bv = order[0].first, bc = order[0].second;
    for (auto& [v, c] : order) if (c > bc) { bv = v; bc = c; }
    return bv != 0 && bc >= 0.8 * static_cast<double>(total);
}

}  // namespace

Converter::Converter(const uint8_t* data, size_t len, bool be_) : s(data), n(len), be(be_), S(Schema::get()) {}

uint32_t Converter::u32at(size_t off) const {
    if (off + 4 > n) throw PyError{};
    return be ? be32(s + off) : le32(s + off);
}
uint16_t Converter::u16at(size_t off) const {
    if (off + 2 > n) throw PyError{};
    return be ? be16(s + off) : static_cast<uint16_t>(s[off] | (s[off + 1] << 8));
}
uint8_t Converter::byteat(size_t off) const {
    if (off >= n) throw PyError{};
    return s[off];
}
uint32_t Converter::peek_u32() const { return u32at(p); }

bool Converter::peek_empty_ref_placeholder() const {
    if (p + 8 > n) return false;
    uint32_t uid = u32at(p), th = u32at(p + 4);
    return uid == 0 && (th == 0 || th == 0x10000);
}

void Converter::emit_u32() {
    size_t a = std::min(p, n), e = std::min(p + 4, n);
    if (be) for (size_t i = e; i > a; --i) out.push_back(s[i - 1]);
    else out.insert(out.end(), s + a, s + e);
    p += 4;
}
void Converter::emit_raw(size_t k) {
    size_t a = std::min(p, n), e = std::min(p + k, n);
    out.insert(out.end(), s + a, s + e);
    p += k;
}
void Converter::emit_u16() {
    size_t a = std::min(p, n), e = std::min(p + 2, n);
    if (be) for (size_t i = e; i > a; --i) out.push_back(s[i - 1]);
    else out.insert(out.end(), s + a, s + e);
    p += 2;
}
void Converter::emit_uid8() {
    size_t a = std::min(p, n), e = std::min(p + 8, n);
    if (be) {
        // b[0:4][::-1] + b[4:8][::-1] on the clamped slice b
        size_t len = e - a;
        size_t h1 = std::min<size_t>(len, 4);
        for (size_t i = h1; i > 0; --i) out.push_back(s[a + i - 1]);
        if (len > 4) for (size_t i = len; i > 4; --i) out.push_back(s[a + i - 1]);
    } else {
        out.insert(out.end(), s + a, s + e);
    }
    p += 8;
}

void Converter::emit_value(int width, bool uid, bool u64_swap) {
    if (width == 1) {
        emit_raw(1);
    } else if (uid && width == 8) {
        emit_uid8();
    } else if (width == 8 && u64_swap) {
        size_t a = std::min(p, n), m = std::min(p + 4, n), e = std::min(p + 8, n);
        if (be) {
            for (size_t i = e; i > m; --i) out.push_back(s[i - 1]);   // lo word first
            for (size_t i = m; i > a; --i) out.push_back(s[i - 1]);   // hi word second
        } else {
            out.insert(out.end(), s + a, s + e);
        }
        p += 8;
    } else if (width % 4 == 0) {
        for (int i = 0; i < width / 4; ++i) emit_u32();
    } else if (width == 2) {
        emit_u16();
    } else {
        throw Desync{};
    }
}

void Converter::emit_string(bool in_body) {
    uint32_t ln = peek_u32();
    if (ln > 0x100000) throw Desync{};
    if (be && ln > 0 && ln <= 64 && cur_th && *cur_th == PORTALSTREAM_TH && p + 4 + ln <= n) {
        const uint8_t* v = s + p + 4;
        if (ln >= 4 && std::memcmp(v, "PS3_", 4) == 0) {
            Bytes nw = {'P', 'C', '_'};
            nw.insert(nw.end(), v + 4, v + ln);
            app32le(out, static_cast<uint32_t>(nw.size()));
            out.insert(out.end(), nw.begin(), nw.end());
            out.push_back(0);
            p += 4 + ln + 1;
            blob_shrink += static_cast<int64_t>(ln) - static_cast<int64_t>(nw.size());
            return;
        }
    }
    emit_u32();
    if (!in_body || ln > 0) emit_raw(static_cast<size_t>(ln) + 1);
}

void Converter::emit_byte_array() {
    uint32_t cnt = peek_u32();
    if (cnt > 0x8000000) throw Desync{};
    emit_u32();
    emit_raw(cnt);
}

void Converter::emit_managed_uid8(uint32_t th) {
    if (th == 0x0b4ce0e0) { emit_u16(); emit_raw(1); emit_u32(); return; }
    if (th == 0x0fa3067f) { emit_u16(); emit_raw(1); emit_u32(); emit_raw(1); return; }
    emit_uid8();
}

void Converter::skip_object_allocator_manifest(uint32_t th) {
    if (!S.in_chain(th, OBJECT_ALLOCATOR)) return;
    uint8_t target[4];
    if (be) { target[0] = uint8_t(th >> 24); target[1] = uint8_t(th >> 16); target[2] = uint8_t(th >> 8); target[3] = uint8_t(th); }
    else wle32(target, th);
    // bytes.find(target, p, p + 4000)
    size_t lo = std::min(p, n), hi = std::min(p + 4000, n);
    long long idx = -1;
    if (hi >= lo + 4) {
        for (size_t i = lo; i + 4 <= hi; ++i)
            if (std::memcmp(s + i, target, 4) == 0) { idx = static_cast<long long>(i); break; }
    }
    if (idx < 0) return;
    size_t total = static_cast<size_t>(idx) + 4 - p;
    if (th == 0x0b4ce0e0) {
        size_t remaining = total;
        while (remaining >= 12) {
            auto sl = [&](size_t a) { size_t x = std::min(a, n), y = std::min(a + 4, n); return std::make_pair(x, y); };
            auto w1 = sl(p), w2 = sl(p + 4), w3 = sl(p + 8);
            for (size_t i = w2.second; i > w2.first; --i) out.push_back(s[i - 1]);
            for (size_t i = w1.second; i > w1.first; --i) out.push_back(s[i - 1]);
            for (size_t i = w3.second; i > w3.first; --i) out.push_back(s[i - 1]);
            p += 12;
            remaining -= 12;
        }
        while (remaining >= 4) { emit_u32(); remaining -= 4; }
        if (remaining) emit_raw(remaining);
        return;
    }
    if (be) {
        const uint16_t* perm = S.manifest_perm(total);
        if (perm && p + total <= n) {
            for (size_t j = 0; j < total; ++j) out.push_back(s[p + perm[j]]);
            p += total;
            return;
        }
    }
    emit_raw(total);
}

// Python default: byte-preserving SoundBao payload shape (SOUNDBAO_TRANSCODE unset).
void Converter::emit_soundbao_payload(uint32_t size) {
    if (soundbao_hook) { soundbao_hook(*this, size); return; }
    if (size < 24 || p + size > n) { emit_raw(size); return; }
    if (be) {
        size_t head_start = out.size();
        emit_raw(4);
        emit_u32();
        emit_raw(16);
        std::optional<uint32_t> data_off;
        if (size >= 120 && p + 120 <= n) {
            uint32_t doff = be32(s + p + 116);
            if (doff >= 24 && doff <= 4096 && doff < size) data_off = doff;
        }
        if (data_off) {
            uint32_t table_len = *data_off;
            for (uint32_t i = 0; i < table_len / 4; ++i) emit_u32();
            if (table_len % 4) emit_raw(table_len % 4);
            int64_t audio_len = static_cast<int64_t>(size) - 24 - table_len;
            if (audio_len > 0) emit_raw(static_cast<size_t>(audio_len));
        } else {
            uint32_t rem = size - 24;
            for (uint32_t i = 0; i < rem / 4; ++i) emit_u32();
            if (rem % 4) emit_raw(rem % 4);
        }
        out.insert(out.end(), {0xff, 0xff, 0xff, 0xff});
        if (head_start >= 4) wle32(&out[head_start - 4], size + 4);
        blob_shrink -= 4;
    } else {
        emit_raw(size);
    }
}

void Converter::parse_dynamic_properties() {
    uint32_t cnt = peek_u32();
    if (cnt > 100000) throw Desync{};
    emit_u32();
    for (uint32_t i = 0; i < cnt; ++i) {
        emit_u32();
        if (!be) {
            size_t a = std::min(p, n), m = std::min(p + 4, n), e = std::min(p + 8, n);
            if (e - m < 4) throw PyError{};   // unpack_from('<I', w_trailer)
            uint32_t tr = le32(s + m);
            out.insert(out.end(), s + a, s + m);
            out.insert(out.end(), s + m, s + e);
            p += 8;
            parse_field(0, 0, tr, nullptr);
            continue;
        }
        uint32_t tr = peek_u32();
        size_t a = std::min(p, n), m = std::min(p + 4, n), e = std::min(p + 8, n);
        for (size_t k = e; k > m; --k) out.push_back(s[k - 1]);
        for (size_t k = m; k > a; --k) out.push_back(s[k - 1]);
        p += 8;
        parse_field(0, 0, tr, nullptr);
    }
}

size_t Converter::array_count(std::optional<uint32_t> fixed_n, uint32_t cap) {
    if (fixed_n) return *fixed_n;
    if (p + 4 > n) throw Desync{};
    uint32_t cnt = peek_u32();
    if (cnt == 0xffffffffu) { emit_u32(); return 0; }
    if (cnt > cap) throw Desync{};
    emit_u32();
    return cnt;
}

size_t Converter::array_count_u16_fallback(std::optional<uint32_t> fixed_n) {
    if (fixed_n) return *fixed_n;
    if (p + 4 > n) throw Desync{};
    uint32_t cnt32 = peek_u32();
    if (cnt32 == 0xffffffffu) { emit_u32(); return 0; }
    if ((cnt32 >> 16) == 1) { emit_value(2); return cnt32 >> 16; }
    if (cnt32 <= 100000) { emit_u32(); return cnt32; }
    uint16_t cnt16 = u16at(p);
    if (cnt16 > 1000) throw Desync{};
    emit_value(2);
    return cnt16;
}

bool Converter::looks_like_array_header(size_t pos, std::optional<uint32_t> want_fth) const {
    if (pos + 9 > n) return false;
    if (s[pos] > 8) return false;
    uint32_t th = u32at(pos + 5);
    if (!in_T(th) || th == 2) return false;
    return !want_fth || S.in_chain(th, *want_fth);
}

void Converter::empty_aware_refarray(int64_t fth, const Field* next_field) {
    size_t p0 = p;
    std::optional<uint32_t> u32;
    if (p0 + 4 <= n) u32 = u32at(p0);
    std::optional<size_t> cnt, width, real_count_width;
    if (u32 && *u32 == 0) {
        cnt = 0; width = 4; real_count_width = 4;
    } else if (looks_like_array_header(p0)) {
        cnt = 0; width = 0;
    } else {
        for (size_t skip = 1; skip < 9; ++skip) {
            if (!looks_like_array_header(p0 + skip)) continue;
            // want_fth: `fth` is always a real (non-negative) typehash here
            if (looks_like_array_header(p0 + skip, static_cast<uint32_t>(fth))) {
                std::optional<size_t> c;
                if (skip == 1) c = s[p0];
                else if (skip == 2) c = u16at(p0);
                else if (skip == 4) c = u32at(p0);
                if (c) { cnt = c; width = skip; real_count_width = skip; break; }
            }
            cnt = 0; width = skip;
            break;
        }
    }
    if (!width) {
        cnt = array_count_u16_fallback(std::nullopt);
    } else if (width == real_count_width) {
        emit_value(static_cast<int>(*width));
    } else if (*width) {
        emit_raw(*width);
    }
    size_t c = *cnt;
    for (size_t i = 0; i < c; ++i) {
        uint8_t flag = peek_u8();
        emit_raw(1);
        if (flag == 1 || flag == 2 || flag == 5) {
            parse_array_element_uid();
        } else if (flag == 0 || flag == 4) {
            if (peek_empty_ref_placeholder()) { emit_raw(8); continue; }
            Validator v = i < c - 1 ? next_refarray_flag_validator(c - i - 1) : next_field_validator(next_field);
            parse_array_element(false, v);
        } else if (flag == 3) {
        } else {
            throw Desync{};
        }
    }
}

Converter::Validator Converter::next_refarray_flag_validator(size_t remaining) {
    return [this, remaining]() -> bool {
        size_t q = p;
        for (size_t k = 0; k < std::min<size_t>(remaining, 20); ++k) {
            if (q >= n) return false;
            uint8_t flag = s[q];
            if (!(flag <= 5 || flag == 8)) return false;
            ++q;
            if (flag == 0 || flag == 4) {
                size_t pos = q + 4;
                if (pos + 4 > n) return false;
                return in_T(u32at(pos));
            } else if (flag == 1 || flag == 2 || flag == 5) {
                q += uid_width;
            }
        }
        return true;
    };
}

Converter::Validator Converter::strong_resync_validator(size_t max_bytes) {
    return [this, max_bytes]() -> bool {
        size_t q = p;
        size_t limit = std::min(n, q + max_bytes);
        while (q < limit) {
            uint8_t flag = s[q];
            if (flag > 5) return false;
            ++q;
            if (flag == 0 || flag == 4) {
                size_t pos = q + 4;
                if (pos + 4 > n) return false;
                return in_T(u32at(pos));
            } else if (flag == 1 || flag == 2 || flag == 5) {
                q += uid_width;
            }
        }
        return false;
    };
}

Converter::Validator Converter::next_objarray_header_validator(bool u8) {
    return [this, u8]() -> bool {
        size_t pos = p + (u8 ? 1 : 0) + 4;
        if (pos + 4 > n) return false;
        return in_T(u32at(pos));
    };
}

Converter::Validator Converter::next_field_validator(const Field* nf) {
    if (!nf) return nullptr;
    if (nf->fth < 0) return nullptr;
    int kind = (nf->tr >> 16) & 0x1f;
    if (kind == 0x14 || kind == 0x15) {
        return [this]() -> bool {
            if (p >= n) return false;
            uint8_t flag = s[p];
            if (flag > 5) return false;
            if (flag == 0 || flag == 4) {
                size_t pos = p + 1 + 4;
                if (pos + 4 > n) return false;
                return in_T(u32at(pos));
            }
            return true;
        };
    }
    if (kind == 0x1e || kind == 0x18 || kind == 0x1d || kind == 0x17) {
        return [this]() -> bool {
            if (p + 4 > n) return false;
            return u32at(p) <= 100000;
        };
    }
    return nullptr;
}

void Converter::parse_array_element(bool u8, const Validator& validate_next, std::optional<uint32_t> forced_type,
                                    size_t skip_fields) {
    uint32_t th;
    if (forced_type) {
        th = *forced_type;
    } else {
        size_t need = (u8 ? 1 : 0) + 8;
        if (p + need > n) throw Desync{};
        if (u8) emit_raw(1);
        emit_u32();
        th = peek_u32();
        if (!in_T(th)) throw Desync{};
        emit_u32();
    }
    const std::vector<Field>& all = S.walk_fields(th, dynprops);
    std::vector<Field> fields_storage;
    const std::vector<Field>* fields = &all;
    if (skip_fields) {
        fields_storage.assign(all.begin() + std::min(skip_fields, all.size()), all.end());
        fields = &fields_storage;
    }
    size_t start_p = p, start_out = out.size();
    std::optional<uint32_t> prev_th = cur_th;
    cur_th = th;
    try {
        if (!walk_fields_dfs(*fields, 0, std::nullopt)) {
            if (!validate_next || !retry_trim_trailing_ambiguous(*fields, start_p, start_out, validate_next))
                throw Desync{};
        } else if (validate_next && !validate_next()) {
            size_t orig_p = p;
            Bytes orig_tail(out.begin() + start_out, out.end());
            if (!retry_trim_trailing_ambiguous(*fields, start_p, start_out, validate_next)) {
                out.resize(start_out);
                out.insert(out.end(), orig_tail.begin(), orig_tail.end());
                p = orig_p;
            }
        }
        int vu, vpk;
        if (S.anim_track(th, &vu, &vpk)) parse_animtrack_keyframes(vu, vpk);
    } catch (...) {
        cur_th = prev_th;
        throw;
    }
    cur_th = prev_th;
}

void Converter::parse_array_element_uid() { emit_value(uid_width, uid_width == 8); }

bool Converter::retry_trim_trailing_ambiguous(const std::vector<Field>& fields, size_t start_p, size_t start_out,
                                              const Validator& validate_next, size_t max_drop) {
    size_t nf = fields.size();
    for (size_t drop = 1; drop <= std::min(max_drop, nf); ++drop) {
        const Field& f = fields[nf - drop];
        int kind = (f.tr >> 16) & 0x1f;
        bool droppable = f.fth == -6 || f.fth == -3 || f.fth == -5 || f.fth == -7 || f.fth == -8 || f.fth == -9 ||
                         (f.fth == 0 && kind == 0);
        if (!droppable) break;
        p = start_p;
        out.resize(start_out);
        std::vector<Field> sub(fields.begin(), fields.begin() + (nf - drop));
        if (walk_fields_dfs(sub, 0, std::nullopt) && validate_next()) return true;
    }
    p = start_p;
    out.resize(start_out);
    return false;
}

void Converter::parse_animtrack_keyframes(int vu, int vpk) {
    uint16_t B = u16at(p);
    if (B > 2000) throw Desync{};
    emit_value(2);
    if (B == 0) return;
    emit_value(2);
    for (int i = 0; i < B - 1; ++i) emit_value(2);
    for (int i = 0; i < B * vpk; ++i) emit_value(vu);
}

bool Converter::walk_fields_dfs(const std::vector<Field>& fields, size_t idx, std::optional<size_t> end_pos) {
    size_t i = idx, nf = fields.size();
    while (i < nf) {
        const Field& f = fields[i];
        int kind = (f.tr >> 16) & 0x1f;
        if (end_pos && p > *end_pos) return false;
        if (end_pos && kind == 0x06) {
            size_t snap_p = p, snap_out = out.size();
            if (walk_fields_dfs(fields, i + 1, end_pos)) return true;
            p = snap_p;
            out.resize(snap_out);
            const Field* next = i + 1 < nf ? &fields[i + 1] : nullptr;
            try {
                parse_field(f.nh, f.fth, f.tr, next);
            } catch (const Desync&) {
                p = snap_p;
                out.resize(snap_out);
                return false;
            }
            return walk_fields_dfs(fields, i + 1, end_pos);
        }
        const Field* next = i + 1 < nf ? &fields[i + 1] : nullptr;
        try {
            parse_field(f.nh, f.fth, f.tr, next);
        } catch (const Desync&) {
            return false;
        }
        ++i;
    }
    if (end_pos) return p == *end_pos;
    return true;
}

void Converter::parse_node() {
    std::optional<uint32_t> prev_th = cur_th;
    std::optional<size_t> prev_end = cur_node_end;
    size_t size_pos_before = out.size();
    int64_t shrink_before = blob_shrink;
    auto fin = [&]() {
        cur_th = prev_th;
        cur_node_end = prev_end;
        int64_t shrunk = blob_shrink - shrink_before;
        if (shrunk && size_pos_before + 8 <= out.size()) {
            size_t sp = size_pos_before + 4;
            int64_t cur = le32(&out[sp]);
            if (cur >= shrunk) {
                int64_t v = cur - shrunk;
                if (v < 0 || v > 0xffffffffLL) throw PyError{};
                wle32(&out[sp], static_cast<uint32_t>(v));
            }
        }
    };
    try {
        parse_node_inner();
        if (be && cur_th && *cur_th == 0x0fa3067f) fix_animation_node(size_pos_before);
        static const uint32_t bake[] = {0x0984415E, 0x536E963B, 0x128A77EC, 0x7DBAB80A, 0x40D57914, 0x415D9568, 0x18D5B3F8,
                                        0xCF3253B8, 0x7018782B, 0x3C6C77C8, 0x61DA5078, 0xB22B3E61, 0x0B4CE0E0};
        if (be && cur_th && std::find(std::begin(bake), std::end(bake), *cur_th) != std::end(bake))
            translate_bake_handles(size_pos_before);
    } catch (...) {
        fin();
        throw;
    }
    fin();
}

void Converter::parse_node_inner() {
    last_node_raw = false;
    last_node_tail_raw = 0;
    uint32_t th = peek_u32();
    if (!in_T(th)) throw Desync{};
    cur_th = th;
    emit_u32();
    uint32_t size = peek_u32();
    if (p + 4 + size > n) throw Desync{};
    emit_u32();
    const auto& ch = S.chain(th);
    bool managed = std::find(ch.begin(), ch.end(), MANAGED) != ch.end() || std::find(ch.begin(), ch.end(), OBJECT) != ch.end();
    if (managed) emit_string(false);
    size_t body_start = p;
    size_t end = body_start + size;
    cur_node_end = end;
    const std::vector<Field>& fields = S.walk_fields(th, dynprops);
    size_t snap_p = p, snap_out = out.size();
    if (managed) { emit_managed_uid8(th); skip_object_allocator_manifest(th); }
    if (walk_fields_dfs(fields, 0, end)) return;
    p = snap_p;
    out.resize(snap_out);
    if (managed) { emit_managed_uid8(th); skip_object_allocator_manifest(th); }
    bool ok;
    try {
        ok = walk_fields_dfs(fields, 0, std::nullopt);
    } catch (...) {
        ok = false;
    }
    if (ok && p <= end) {
        last_node_tail_raw = end - p;
        emit_raw(end - p);
        return;
    }
    if (ok && p > end && S.in_chain(th, OBJECT_ALLOCATOR)) return;
    p = snap_p;
    out.resize(snap_out);
    last_node_raw = true;
    emit_raw(size);
    ++nodes_raw;
}

// ---------------------------------------------------------------------------------------------
void Converter::parse_field(uint32_t nh, int64_t fth, uint32_t tr, const Field* next_field) {
    // CompiledTextureMap texel blob, Xbox 360: tiled Xenos texels -> linear PC texels
    if (be && nh == TEXTURE_BLOB_NH && cur_th && *cur_th == COMPILED_TEXTUREMAP_TH && p + 4 <= n) {
        uint32_t blob_len = be32(s + p);
        if (blob_len > kXenonTextureHeaderLen && blob_len <= n - p - 4 && looks_like_xenon_texture(s + p + 4, blob_len)) {
            if (auto texels = xenon_texture_to_pc(s + p + 4, blob_len)) {
                app32le(out, static_cast<uint32_t>(texels->size()));
                out.insert(out.end(), texels->begin(), texels->end());
                p += 4 + static_cast<size_t>(blob_len);
                blob_shrink += static_cast<int64_t>(blob_len) - static_cast<int64_t>(texels->size());
                return;
            }
        }
    }
    // CompiledTextureMap texel blob
    if (be && nh == TEXTURE_BLOB_NH && cur_th && *cur_th == COMPILED_TEXTUREMAP_TH && p + 4 <= n) {
        uint32_t blob_len = be32(s + p);
        const size_t hdr = TEXTURE_HEADER_LEN;
        if (blob_len > 0 && blob_len <= n - p - 4 && blob_len > hdr) {
            const uint8_t* h = s + p + 4;
            int fmt = h[4], mips = h[5], cubemap = h[7];
            uint32_t w = be16(h + 12), hh = be16(h + 14);
            // gcm_texel_bytes
            int base = fmt & ~0x60;
            double bpp = -1;
            switch (base) {
            case 0x81: bpp = 1.0; break; case 0x82: bpp = 2.0; break; case 0x83: bpp = 2.0; break;
            case 0x84: bpp = 2.0; break; case 0x85: bpp = 4.0; break; case 0x86: bpp = 0.5; break;
            case 0x87: bpp = 1.0; break; case 0x88: bpp = 1.0; break; case 0x8b: bpp = 2.0; break;
            case 0x94: bpp = 4.0; break; case 0x9a: bpp = 8.0; break; case 0x9e: bpp = 2.0; break;
            }
            std::optional<uint64_t> texel_len;
            if (bpp > 0) {
                uint64_t total = 0;
                for (int m = 0; m < std::max(1, mips); ++m) {
                    uint64_t ww = std::max<uint32_t>(1, w >> m), h2 = std::max<uint32_t>(1, hh >> m);
                    if (base == 0x86 || base == 0x87 || base == 0x88) {
                        ww = std::max<uint64_t>(4, (ww + 3) / 4 * 4);
                        h2 = std::max<uint64_t>(4, (h2 + 3) / 4 * 4);
                    }
                    total += static_cast<uint64_t>(static_cast<double>(ww * h2) * bpp);
                }
                if (cubemap) total *= 6;
                texel_len = total;
            }
            if (!texel_len || hdr + *texel_len > blob_len) texel_len = blob_len - hdr;
            uint32_t tl = static_cast<uint32_t>(*texel_len);
            app32le(out, tl);
            size_t a = std::min(p + 4 + hdr, n), e = std::min(p + 4 + hdr + tl, n);
            out.insert(out.end(), s + a, s + e);
            p += 4 + static_cast<size_t>(blob_len);
            blob_shrink += static_cast<int64_t>(blob_len) - tl;
            return;
        }
    }
    // compiled geometry blobs: emit normally, then fix in place
    if (be && nh == MESH_BLOB_NH && !in_mesh_blob) {
        in_mesh_blob = true;
        size_t o0 = out.size();
        try {
            parse_field(nh, fth, tr, next_field);
        } catch (...) {
            in_mesh_blob = false;
            throw;
        }
        in_mesh_blob = false;
        if (o0 + 20 <= out.size()) {
            uint32_t b0 = be32(&out[o0 + 4]), b4 = be32(&out[o0 + 8]), b8 = be32(&out[o0 + 12]);
            std::optional<uint32_t> cth = cur_th;
            uint32_t c = cth ? *cth : 0xffffffffu;
            if (cth && c == 0xfc9e1595) fix_compiled_mesh_blob(o0);
            else if (cth && c == 0x703e6c69) fix_compiled_environment_mesh_blob(o0);
            else if (cth && c == 0x4368101b) fix_compiled_mesh_instance_blob(o0);
            else if (cth && c == 0xff56c89b) fix_compiled_environment_mesh_instance_blob(o0);
            else if (cth && c == 0x2e8a24b5) fix_compiled_grass_pattern_blob(o0);
            else if (cth && c == 0xf3b66e22) fix_compiled_grass_instance_blob(o0);
            else if (b4 == 12 || b4 == 28 || b4 == 40) fix_compiled_mesh_blob(o0);
            else if (b0 == 1 || b0 == 2 || b8 == 1) fix_compiled_environment_mesh_blob(o0);
            note_opaque(o0);
        }
        return;
    }
    // platform restamp
    if (be && (nh == PLATFORM_VERSION_NH || nh == SDK_VERSION_NH) && p + 4 <= n) {
        uint32_t src_val = be32(s + p);
        std::optional<uint32_t> nv;
        if (nh == PLATFORM_VERSION_NH && (src_val == PS3_PLATFORM_VERSION || src_val == 1)) nv = PC_PLATFORM_VERSION;
        else if (nh == SDK_VERSION_NH && src_val == PS3_SDK_VERSION) nv = compiled_sdk_target(cur_th);
        else if (nh == SDK_VERSION_NH && src_val == X360_SDK_VERSION) nv = compiled_sdk_target(cur_th);
        if (nv) { app32le(out, *nv); p += 4; return; }
    }
    if (S.optional_ref_array(nh) && p + 4 <= n) {
        if (u32at(p) > 1000) return;
    }
    if (nh == 0x2b874be4 && syncwith_speed_gap_pending) {
        syncwith_speed_gap_pending = false;
        if (p + 2 <= n) {
            uint8_t b1 = s[p], b2 = s[p + 1];
            if (b1 <= 1 && b2 <= 1) emit_raw(2);
        }
    }
    if (nh == 0x4d2399bf && speed_ending_gap_pending) speed_ending_gap_pending = false;
    if (nh == 0xd5ce2255) {
        if (p + 9 <= n) {
            uint8_t flag0 = s[p];
            if (flag0 == 0 || flag0 == 4) {
                uint32_t peek_th = u32at(p + 5);
                if (in_T(peek_th) && S.in_chain(peek_th, CLIP_TYPEHASH)) actingclip_trailing_run_absent = true;
            }
        }
    }
    if ((nh == 0xd5ce2255 || nh == 0xdaf8e8e || nh == 0x90736918 || nh == 0xec9f90de || nh == 0xc4e6097b) &&
        actingclip_trailing_run_absent) {
        if (nh == 0xc4e6097b) actingclip_trailing_run_absent = false;
        return;
    }
    if (nh == 0x84cf700d && autoblink_gap_count_done) {
        autoblink_gap_count_done = false;
        return;
    }
    if (fth == -1) { emit_byte_array(); return; }
    if (fth == -2) { parse_dynamic_properties(); return; }
    if (fth == -3) { emit_u32(); return; }
    if (fth == -14) {
        struct Cand { int score; size_t gap; int cw; };
        auto score_candidate = [&](size_t gap, int cw) -> std::optional<Cand> {
            size_t q0 = p + gap;
            if (q0 + cw > n) return std::nullopt;
            uint32_t cnt = cw == 4 ? u32at(q0) : u16at(q0);
            if (cnt != 0) return std::nullopt;
            size_t q = q0 + cw;
            if (q + 8 > n) return std::nullopt;
            uint32_t loop = u32at(q);
            uint32_t sync_cnt = u32at(q + 4);
            size_t sync_extra = 0;
            bool sync_plausible = sync_cnt == 0;
            if (sync_cnt != 0 && sync_cnt <= 3) {
                size_t qq = q + 8;
                bool ok = true;
                for (uint32_t k = 0; k < sync_cnt; ++k) {
                    if (qq >= n) { ok = false; break; }
                    uint8_t ef = s[qq];
                    if (ef == 1 || ef == 2 || ef == 5) qq += 1 + uid_width;
                    else if (ef == 3) qq += 1;
                    else { ok = false; break; }
                }
                if (ok) { sync_extra = qq - (q + 8); sync_plausible = true; }
            }
            size_t q2 = q + 8 + sync_extra;
            const size_t need = 4 + 4 + 1 + 1 + 4 + 1 + 1;
            if (q2 + need > n) return std::nullopt;
            uint32_t speed = u32at(q2), ending = u32at(q2 + 4);
            uint8_t holly = s[q2 + 8], reset = s[q2 + 9], ihla = s[q2 + 14], npc = s[q2 + 15];
            int base = int(loop < 1000) + int(sync_plausible) + int(speed < 1000) + int(ending < 1000) + int(holly <= 1) +
                       int(reset <= 1) + int(ihla <= 1) + int(npc <= 1);
            int bonus = 0;
            if (base == 8) {
                size_t npos = q2 + 16;
                if (npos + 9 <= n) {
                    uint8_t nflag = s[npos];
                    if (nflag == 0 || nflag == 4) {
                        if (in_T(u32at(npos + 5))) bonus = 1;
                    }
                }
            }
            return Cand{base + bonus, gap, cw};
        };
        std::optional<Cand> best;
        for (size_t gap : {size_t(0), size_t(4)})
            for (int cw : {2, 4}) {
                auto r = score_candidate(gap, cw);
                if (r && (!best || r->score > best->score)) best = r;
            }
        if (best && best->score >= 8) {
            emit_raw(best->gap);
            emit_value(best->cw);
            autoblink_gap_count_done = true;
            return;
        }
        if (p + 6 + 4 <= n) {
            size_t lat_p = p + 6;
            uint32_t lat_cnt = u32at(lat_p);
            if (lat_cnt <= 3) {
                size_t q = lat_p + 4;
                bool elems_ok = true;
                for (uint32_t k = 0; k < lat_cnt; ++k) {
                    if (q >= n) { elems_ok = false; break; }
                    uint8_t ef = s[q];
                    if (ef == 1 || ef == 2 || ef == 5) q += 1 + uid_width;
                    else if (ef == 3) q += 1;
                    else { elems_ok = false; break; }
                }
                if (elems_ok && q + 16 <= n) {
                    uint32_t loop = u32at(q), sync_cnt = u32at(q + 4);
                    if (loop < 1000 && sync_cnt == 0) {
                        emit_raw(6);
                        syncwith_speed_gap_pending = true;
                        speed_ending_gap_pending = true;
                        return;
                    }
                }
            }
        }
        return;
    }
    if (fth == -17) {
        if (p + 8 <= n) {
            uint32_t u1 = u32at(p), u2 = u32at(p + 4);
            if (u1 == 0 && u2 < 1000) { emit_u32(); emit_u32(); }
        }
        return;
    }
    if (fth == -18) {
        for (;;) {
            bool committed = false;
            for (size_t skip : {size_t(0), size_t(1)}) {
                size_t p2 = p + skip;
                if (p2 + 8 > n) continue;
                uint32_t peek_th = u32at(p2 + 4);
                if (in_T(peek_th) && peek_th != OBJECT && S.field_count(peek_th) > 0) {
                    if (skip) emit_raw(skip);
                    parse_array_element(false, nullptr);
                    committed = true;
                    break;
                }
            }
            if (!committed) break;
        }
        return;
    }
    if (fth == -22) {
        uint8_t cnt = peek_u8();
        emit_raw(1);
        for (int k = 0; k < 7 + 2 * cnt; ++k) emit_u16();
        return;
    }
    if (fth == -26) {
        if (p + 2 > n) return;
        uint16_t cnt = u16at(p);
        if (cnt > 4096 || p + 2 + 6 * size_t(cnt) > n) return;
        emit_u16();
        for (int k = 0; k < cnt; ++k) emit_u16();
        for (int k = 0; k < cnt; ++k) emit_u32();
        return;
    }
    if (fth == -25) {
        if (p + 1 > n) return;
        uint8_t flag = peek_u8();
        if (flag == 0) {
            if (p + 9 > n) return;
            emit_raw(1);
            emit_u32();
            uint32_t sz = peek_u32();
            emit_u32();
            if (sz > 0x4000000 || p + sz > n) return;
            if (sz) emit_soundbao_payload(sz);
        } else {
            if (p + 5 > n) return;
            uint32_t cnt = u32at(p + 1);
            if (cnt > 64) return;
            size_t q = p + 5;
            for (uint32_t k = 0; k < cnt; ++k) {
                if (q + 8 > n) return;
                uint32_t sz = u32at(q + 4);
                if (sz > 0x4000000) return;
                q += 8 + sz;
                if (q > n) return;
            }
            emit_raw(1);
            emit_u32();
            for (uint32_t k = 0; k < cnt; ++k) {
                emit_u32();
                uint32_t sz = peek_u32();
                emit_u32();
                if (sz) emit_soundbao_payload(sz);
            }
        }
        return;
    }
    if (fth == -24) {
        uint32_t count = peek_u32();
        emit_u32();
        for (uint32_t k = 0; k < count; ++k) {
            uint8_t tag = peek_u8();
            int cw, ew, grp;
            if (tag == 0x2c) {
                if (p + 9 > n) return;
                int64_t count_a = u32at(p + 1), count_b = u32at(p + 5);
                int64_t extra = count_a - count_b - 2;
                if (extra < 0 || static_cast<int64_t>(p) + 9 + count_b + extra > static_cast<int64_t>(n)) return;
                emit_raw(1); emit_u32(); emit_u32();
                if (count_b) emit_raw(static_cast<size_t>(count_b));
                if (extra) emit_raw(static_cast<size_t>(extra));
            } else if (tag == 0x00) {
                if (p + 12 > n) return;
                emit_raw(1); emit_u32(); emit_u32(); emit_raw(3);
            } else if (tag == 0x05) {
                if (p + 4 > n) return;
                emit_raw(1); emit_raw(3);
            } else if (tag == 0x7f) {
                if (p + 12 > n) return;
                uint32_t strlen_ = u32at(p + 8);
                if (p + 12 + strlen_ > n) return;
                emit_raw(1); emit_u32(); emit_raw(3); emit_u32();
                if (strlen_) emit_raw(strlen_);
            } else if (S.anim_tag(tag, &cw, &ew, &grp)) {
                if (p + 9 > n) return;
                uint32_t N = u32at(p + 5);
                if (N > 0x10000) return;
                uint64_t content_elems = N ? N - 1 : 0;
                uint64_t n_elems = uint64_t(N) * grp;
                uint64_t total = 8 + cw * content_elems + ew * n_elems;
                if (p + 1 + total > n) return;
                emit_raw(1); emit_u32(); emit_u32();
                if (content_elems) {
                    if (cw == 1) emit_raw(static_cast<size_t>(content_elems));
                    else if (cw == 2) for (uint64_t i = 0; i < content_elems; ++i) emit_u16();
                    else if (cw == 4) for (uint64_t i = 0; i < content_elems; ++i) emit_u32();
                    else return;
                }
                if (ew == 4) for (uint64_t i = 0; i < n_elems; ++i) emit_u32();
                else if (ew == 2) for (uint64_t i = 0; i < n_elems; ++i) emit_u16();
                else if (ew == 1) { if (n_elems) emit_raw(static_cast<size_t>(n_elems)); }
                else return;
            } else {
                return;
            }
        }
        return;
    }
    if (fth == -19) {
        if (p + 2 <= n) {
            uint8_t b1 = s[p], b2 = s[p + 1];
            if (b1 <= 1 && b2 <= 1 && !looks_like_array_header(p)) emit_raw(2);
        }
        return;
    }
    if (fth == -15) {
        if (p + 9 <= n && s[p] == 1) {
            uint32_t u1 = u32at(p + 1), u2 = u32at(p + 5);
            if (u1 == 0 && u2 < 1000) { emit_raw(1); emit_u32(); emit_u32(); }
        }
        return;
    }
    if (fth == -6) { emit_raw(tr); return; }
    if (fth == -10) {
        if (p + 3 <= n && s[p + 1] == 3 && s[p + 2] == 3) emit_raw(3);
        return;
    }
    if (fth == -11) {
        if (actingclip_gap_absent) return;
        auto check = [&](size_t pos) -> int {   // 0 None, 1 weak, 2 strong
            if (pos >= n) return 0;
            uint8_t flag = s[pos];
            if (flag > 5) return 0;
            if (flag == 0 || flag == 4) {
                size_t tpos = pos + 1 + 4;
                if (tpos + 4 > n) return 0;
                return in_T(u32at(tpos)) ? 2 : 0;
            }
            return 1;
        };
        std::optional<size_t> best_skip, best_weak_skip;
        for (size_t skip : {size_t(0), size_t(4), size_t(8), size_t(12)}) {
            int r = check(p + skip);
            if (r == 2) { best_skip = skip; break; }
            if (r == 1 && !best_weak_skip) best_weak_skip = skip;
        }
        if (!best_skip) best_skip = best_weak_skip ? *best_weak_skip : 0;
        for (size_t k = 0; k < *best_skip / 4; ++k) emit_u32();
        return;
    }
    if (fth == -5) { emit_u16(); return; }
    if (fth == -16) {
        setposclip_gap_absent = true;
        if (p + 9 <= n) {
            uint8_t flag0 = s[p];
            if (flag0 == 0 || flag0 == 4) {
                uint32_t peek_th = u32at(p + 5);
                if (in_T(peek_th) && S.in_chain(peek_th, CLIP_TYPEHASH)) return;
            } else if (flag0 == 1 || flag0 == 2 || flag0 == 5) {
                size_t q = p + 5;
                if (q + 8 <= n) {
                    uint32_t dab_cnt = u32at(q + 4);
                    if (dab_cnt <= 1000) {
                        size_t src_p = q + 4 + 4 + size_t(dab_cnt) * uid_width;
                        if (src_p + 9 <= n) {
                            uint8_t src_flag = s[src_p];
                            if (src_flag == 3) return;
                            if (src_flag == 0 || src_flag == 4) {
                                if (in_T(u32at(src_p + 5))) return;
                            }
                        }
                        if (src_p + 4 <= n) {
                            if (u32at(src_p) <= 1000) return;
                        }
                    }
                    for (size_t skip : {size_t(0), size_t(1)}) {
                        size_t p2 = q + 4 + skip;
                        if (p2 + 8 > n) continue;
                        uint32_t peek_th = u32at(p2 + 4);
                        if (in_T(peek_th) && peek_th != OBJECT) {
                            bool anyf = false;
                            for (uint32_t c : S.chain(peek_th)) if (S.field_count(c) > 0) { anyf = true; break; }
                            if (anyf) return;
                        }
                    }
                }
            }
        }
        setposclip_gap_absent = false;
        fth = -7;
    }
    if (fth == -7) {
        if (actingclip_gap_absent) { actingclip_gap_absent = false; return; }
        uint8_t flag = peek_u8();
        emit_raw(1);
        if (flag == 1 || flag == 2 || flag == 5) {
            emit_value(uid_width, uid_width == 8);
        } else if (flag == 0 || flag == 4) {
            bool shifted = false;
            if (p + 8 <= n) {
                uint32_t std_th = u32at(p + 4);
                if (!in_T(std_th) && p + 10 <= n) {
                    uint32_t alt_th = u32at(p + 6);
                    if (in_T(alt_th)) { emit_value(2); shifted = true; }
                }
            }
            if (!shifted && peek_empty_ref_placeholder()) { emit_raw(8); return; }
            Validator v = next_field_validator(next_field);
            if (!v) v = strong_resync_validator();
            parse_array_element(false, v);
        } else if (flag == 3) {
        } else {
            throw Desync{};
        }
        return;
    }
    if (fth == -8) {
        if (setposclip_gap_absent) { setposclip_gap_absent = false; return; }
        if (p + 8 > n) return;
        uint32_t cnt = u32at(p + 4);
        if (cnt > 1000) return;
        size_t limit = cur_node_end ? std::min(*cur_node_end, n) : n;
        if (p + 8 + 4 * size_t(cnt) > limit) return;
        emit_u32(); emit_u32();
        for (uint32_t k = 0; k < cnt; ++k) emit_u32();
        return;
    }
    if (fth == -9) {
        actingclip_gap_absent = false;
        if (p + 9 <= n) {
            uint32_t u1 = u32at(p + 1), u2 = u32at(p + 5);
            if ((u1 != 0xf4928ee7 && u1 != 0xc714a4de) || (u2 != 8 && u2 != 16)) actingclip_gap_absent = true;
        } else {
            actingclip_gap_absent = true;
        }
        if (actingclip_gap_absent) return;
        emit_raw(1); emit_u32(); emit_u32();
        return;
    }
    if (nh == 0xe0910bc7 || nh == 763198278 || nh == 0x925db5be) {
        empty_aware_refarray(fth, next_field);
        return;
    }
    if (nh == 0x684f3021 && p + 4 <= n) {
        if (u32at(p) == 0x5d158ee4) {
            emit_u32();
            parse_array_element(true, nullptr, 0x5d158ee4u);
            for (int k = 0; k < 4; ++k) parse_array_element(false);
            emit_u32(); emit_u32(); emit_u32(); emit_u32(); emit_u32();
            return;
        }
    }

    // ---- field_action ----
    int kind = (tr >> 16) & 0x1f;
    uint32_t ck = (tr >> 24) & 0xff;
    uint32_t fixed = tr & 0xffff;
    enum { OBJARRAY, REFARRAY, REFHELPER1CARRAY, SCALARARRAY, STRING, WSTRING, NESTED, REFHELPER, UID, VALUE } k;
    std::optional<uint32_t> fixed_n;
    int a_ck = 0, a_ew = 0, a_ek = -1, a_width = 0;
    bool a_u64 = false;
    if (kind == 0x1e || kind == 0x18 || kind == 0x1d || kind == 0x17) {
        uint32_t ek = (tr >> 23) & 0x1f;
        if (kind == 0x17) fixed_n = fixed;
        if (ek == 0x14 && S.ref_array(nh)) k = REFARRAY;
        else if (ck == 0x0a || ck == 0x0b) { k = OBJARRAY; a_ck = static_cast<int>(ck); }
        else if (ek == 0x1c && S.force_obj_array(nh)) { k = OBJARRAY; a_ck = 0x0b; }
        else if (ek == 0x1c && S.refhelper1c_array(nh)) k = REFHELPER1CARRAY;
        else {
            k = SCALARARRAY;
            bool refk = ek == 0x11 || ek == 0x12 || ek == 0x16 || ek == 0x1c;
            a_ew = refk ? uid_width : S.prim_width(static_cast<int>(ek), 4);
            a_ek = static_cast<int>(ek);
        }
    } else if (kind == 0x1a) k = STRING;
    else if (kind == 0x1b) k = WSTRING;
    else if (kind == 0x13 || kind == 0x16) k = NESTED;
    else if (kind == 0x14 || kind == 0x15) k = REFHELPER;
    else if (kind == 0x11 || kind == 0x12 || kind == 0x1c) k = UID;
    else if (S.prim_has(kind)) { k = VALUE; a_width = S.prim_width(kind, 0); a_u64 = kind == 0x09; }
    else throw Desync{};

    if (k == OBJARRAY) {
        bool u8 = a_ck == 0x0a;
        if (nh == 0x653caa76) {
            size_t cnt = array_count_u16_fallback(fixed_n);
            bool headerless = true;
            if (cnt && p + 8 <= n) {
                if (u32at(p + 4) == static_cast<uint32_t>(fth & 0xffffffff)) headerless = false;
            }
            if (headerless) {
                for (size_t i = 0; i < cnt; ++i) parse_array_element(true, nullptr, static_cast<uint32_t>(fth));
            } else {
                for (size_t i = 0; i < cnt; ++i) {
                    Validator v = i < cnt - 1 ? next_objarray_header_validator(u8) : next_field_validator(next_field);
                    parse_array_element(u8, v);
                }
            }
            return;
        }
        size_t cnt = array_count_u16_fallback(fixed_n);
        for (size_t i = 0; i < cnt; ++i) {
            Validator v = i < cnt - 1 ? next_objarray_header_validator(u8) : next_field_validator(next_field);
            parse_array_element(u8, v);
        }
    } else if (k == REFARRAY) {
        if ((nh == 0x598d5686 || nh == 0xfd5a60e8 || nh == 0xa9ab3ecf) && p < n && s[p] == 1) {
            emit_raw(1);
            return;
        }
        size_t cnt = array_count_u16_fallback(fixed_n);
        for (size_t i = 0; i < cnt; ++i) {
            uint8_t flag = peek_u8();
            emit_raw(1);
            if (flag == 1 || flag == 2 || flag == 5) {
                parse_array_element_uid();
            } else if (flag == 0 || flag == 4) {
                if (peek_empty_ref_placeholder()) { emit_raw(8); continue; }
                Validator v = i < cnt - 1 ? next_refarray_flag_validator(cnt - i - 1) : next_field_validator(next_field);
                parse_array_element(false, v);
            } else if (flag == 3) {
            } else if (flag == 8) {
                Validator v = i < cnt - 1 ? next_refarray_flag_validator(cnt - i - 1) : next_field_validator(next_field);
                parse_array_element(false, v, 0xc714a4deu, 1);
            } else {
                throw Desync{};
            }
        }
    } else if (k == REFHELPER1CARRAY) {
        size_t cnt = array_count_u16_fallback(fixed_n);
        for (size_t i = 0; i < cnt; ++i) emit_value(uid_width, uid_width == 8);
    } else if (k == SCALARARRAY && nh == 0x33f26644) {
        size_t cnt = array_count_u16_fallback(fixed_n);
        for (size_t i = 0; i < cnt; ++i) {
            if (p + 4 > n) return;
            emit_string();
        }
    } else if (k == SCALARARRAY) {
        int ew = a_ew;
        size_t cnt;
        if (fth == -21 || S.u16_count_scalar_array(nh)) {
            cnt = u16at(p);
            emit_value(2);
        } else {
            cnt = array_count(fixed_n, ew == 1 ? 0x8000000 : 100000);
        }
        if (ew == 1 && nh == 230775901 && cur_th && *cur_th == 0x13237fe9) {
            const size_t HEADER_LEN = 80;
            if (cnt > HEADER_LEN && p + cnt + 60 <= n) {
                uint32_t sc[15];
                for (int i = 0; i < 15; ++i) sc[i] = u32at(p + cnt + 4 * i);
                uint64_t pw = sc[2], ph = sc[3], depth = sc[4], mips = sc[5], pfmt = sc[6], tfmt = sc[7];
                depth = std::max<uint64_t>(1, depth);
                mips = std::max<uint64_t>(1, mips);
                uint64_t real_size = 0, w = pw, h = ph, d = depth;
                for (uint64_t m = 0; m < mips; ++m) {
                    if (pfmt == 2 || pfmt == 3) real_size += std::max<uint64_t>(1, (w + 3) / 4) * std::max<uint64_t>(1, (h + 3) / 4) * d * 8;
                    else if (pfmt == 4 || pfmt == 5 || pfmt == 6) real_size += std::max<uint64_t>(1, (w + 3) / 4) * std::max<uint64_t>(1, (h + 3) / 4) * d * 16;
                    else if (pfmt == 0) real_size += w * h * d * 4;
                    else if (pfmt == 1) real_size += w * h * d * 2;
                    else if (pfmt == 7) real_size += w * h * d * 1;
                    else real_size += w * h * d * 4;
                    w = std::max<uint64_t>(1, w / 2);
                    h = std::max<uint64_t>(1, h / 2);
                    d = std::max<uint64_t>(1, d / 2);
                }
                if (tfmt == 2) real_size *= 6;
                if (real_size > 0 && cnt >= HEADER_LEN + real_size) {
                    size_t trailing = cnt - HEADER_LEN - static_cast<size_t>(real_size);
                    out.resize(out.size() >= 4 ? out.size() - 4 : 0);
                    app32le(out, static_cast<uint32_t>(real_size));
                    p += HEADER_LEN;
                    emit_raw(static_cast<size_t>(real_size));
                    p += trailing;
                    return;
                }
            }
            if (cnt > HEADER_LEN) {
                for (int i = 0; i < 20; ++i) emit_u32();
                emit_raw(cnt - HEADER_LEN);
                return;
            }
        }
        for (size_t i = 0; i < cnt; ++i) emit_value(ew, ew == uid_width, a_ek == 0x09);
    } else if (k == STRING) {
        emit_string();
    } else if (k == WSTRING) {
        uint32_t ln = peek_u32();
        if (ln > 0x100000) throw Desync{};
        emit_u32();
        if (ln != 0)
            for (uint32_t i = 0; i < ln + 1; ++i) emit_u16();
    } else if (k == NESTED) {
        if (peek_empty_ref_placeholder()) emit_raw(8);
        else parse_array_element(false, next_field_validator(next_field));
    } else if (nh == 0x52ca467a && fth == 0x60b35faf) {
        uint8_t flag = peek_u8();
        emit_raw(1);
        if (flag == 3) {
            size_t a = std::min(p, n), e = std::min(p + 3, n);
            int extra_u16s = 0;
            for (size_t i = a; i < e; ++i) extra_u16s += s[i];
            emit_raw(3);
            uint8_t cnt = peek_u8();
            emit_raw(1);
            for (int i = 0; i < cnt; ++i) emit_u16();
            for (int i = 0; i < extra_u16s; ++i) emit_u16();
        } else if (flag == 1 || flag == 2 || flag == 5) {
            emit_value(uid_width, uid_width == 8);
        } else if (flag == 0 || flag == 4) {
            parse_array_element(false, next_field_validator(next_field));
        } else {
            throw Desync{};
        }
    } else if (k == REFHELPER) {
        uint8_t flag = peek_u8();
        emit_raw(1);
        if (flag == 1 || flag == 2 || flag == 5) {
            emit_value(uid_width, uid_width == 8);
        } else if (flag == 0 || flag == 4) {
            if (peek_empty_ref_placeholder() || (fth == 1826639186 && p + 8 <= n && u32at(p + 4) == 0))
                emit_raw(8);
            else
                parse_array_element(false, next_field_validator(next_field));
        } else if (flag == 3) {
        } else {
            throw Desync{};
        }
    } else if (k == UID) {
        emit_value(uid_width, uid_width == 8);
    } else if (k == VALUE) {
        if (kind == 0x19 && next_field && next_field->fth != -21 && p + 8 <= n) {
            int nf_kind = (next_field->tr >> 16) & 0x1f;
            if (nf_kind == 0x1e || nf_kind == 0x18 || nf_kind == 0x17) {
                uint32_t std_cnt = u32at(p + 4);
                if (std_cnt > 100000) {
                    uint32_t alt_cnt = u32at(p + 8);
                    if (alt_cnt <= 100000) {
                        emit_value(a_width, false, a_u64);
                        emit_value(4, false);
                        return;
                    }
                }
            }
        }
        emit_value(a_width, false, a_u64);
    }
}

// ---------------------------------------------------------------------------------------------
// Compiled blob fixups (post-process the just-emitted [u32 len][bytes] in `out`).
void Converter::fix_compiled_mesh_blob(size_t o0) {
    Bytes& buf = out;
    if (o0 + 4 > buf.size()) return;
    uint32_t size = le32(&buf[o0]);
    size_t base = o0 + 4;
    if (size < 0x2c || base + size > buf.size()) return;
    auto rb32 = [&](size_t rel) { return be32(&buf[base + rel]); };
    uint32_t stride = rb32(0x04), s0size = rb32(0x08), isize = rb32(0x0c), s1size = rb32(0x14);
    if (!(stride == 28 || stride == 12 || stride == 40) || s0size % stride) return;
    const size_t vstart = 0x2c;
    if (vstart + uint64_t(s0size) + s1size + isize > size) return;
    size_t nverts = s0size / stride;
    size_t s0 = base + vstart;
    for (size_t rel = 0; rel < vstart; rel += 4) rev4(buf, base + rel);
    if (x360) {
        // Xenos stores the byte-vector dwords (normals, tangents, colour) reversed against the PS3 order;
        // put them back, then the PS3 permutations below apply unchanged.
        // (measured against the PS3 vertices of all 2185 DLC meshes: every byte of every stride maps one to one)
        const std::vector<size_t> rev_dwords = stride == 28 ? std::vector<size_t>{2, 3}
                                             : stride == 40 ? std::vector<size_t>{3, 4, 5} : std::vector<size_t>{2};
        if (s0 + nverts * stride > buf.size()) throw PyError{};
        for (size_t v = 0; v < nverts; ++v) {
            for (size_t dw : rev_dwords) rev4(buf, s0 + v * stride + dw * 4);
            // the vertex colour dword of the 28-byte layout is rotated by a byte, not reversed
            if (stride == 28 && s0 + v * stride + 20 <= buf.size())
                std::rotate(buf.begin() + s0 + v * stride + 16, buf.begin() + s0 + v * stride + 17, buf.begin() + s0 + v * stride + 20);
        }
    }
    if (stride == 28) perm_region(buf, s0, nverts, PERM_S0_28);
    else if (stride == 40) perm_region(buf, s0, nverts, PERM_S0_40);
    else perm_region(buf, s0, nverts, mesh_stride12_is_s16(buf, s0, nverts) ? PERM_S0_12_S16 : PERM_S0_12_F32);
    size_t s1 = s0 + s0size;
    size_t ib = s1 + s1size;
    for (size_t q = ib; q < ib + (isize & ~1u); q += 2) rev2(buf, q);
    uint32_t nsub1 = le32(&buf[base + 0x20]), nsub2 = le32(&buf[base + 0x24]);
    size_t sub1_off = ib + isize;
    size_t sub1_end = sub1_off + size_t(nsub1) * 0x18;
    auto do_sub = [&](size_t from, size_t to) {
        size_t lim = std::min(to, base + size - 3);
        for (size_t q = from; q < lim; q += 24) {
            for (size_t k2 = 0; k2 < 24; k2 += 4) rev4(buf, q + k2);
            for (size_t off : {size_t(0), size_t(4)}) {
                if (q + off + 4 > buf.size()) throw PyError{};
                if (le32(&buf[q + off]) == 5) wle32(&buf[q + off], 4);
            }
        }
    };
    do_sub(sub1_off, sub1_end);
    size_t sub2_end = sub1_end + size_t(nsub2) * 0x18;
    do_sub(sub1_end, sub2_end);
    size_t q = sub2_end;
    for (uint32_t i = 0; i < nsub1; ++i) {
        if (q + 7 > base + size) break;
        uint8_t bone_count = buf[q + 2];
        rev2(buf, q + 5);
        q += 7 + bone_count;
    }
    size_t p_aligned = base + ((q - base + 3) & ~size_t(3));
    for (size_t a = p_aligned; a + 3 < base + size; a += 4) rev4(buf, a);
    if (s1size) {
        buf.erase(buf.begin() + s1, buf.begin() + s1 + s1size);
        wle32(&buf[base + 0x14], 0);
        uint32_t smoff = le32(&buf[base + 0x28]);
        if (smoff >= s1size) wle32(&buf[base + 0x28], smoff - s1size);
        wle32(&buf[o0], size - s1size);
        blob_shrink += s1size;
    }
}

void Converter::fix_compiled_environment_mesh_blob(size_t o0) {
    Bytes& buf = out;
    if (o0 + 4 > buf.size()) return;
    uint32_t size = le32(&buf[o0]);
    size_t base = o0 + 4;
    if (size < 0x14 || base + size > buf.size()) return;
    Bytes ps3(buf.begin() + base, buf.begin() + base + size);
    uint32_t nsub = be32(&ps3[4]);
    if (nsub <= 0 || nsub > 10000) return;
    size_t p_tail = 0x14 + size_t(nsub) * 16;
    if (p_tail + 16 > ps3.size()) return;
    uint32_t s1size = be32(&ps3[p_tail]), isize = be32(&ps3[p_tail + 4]);
    size_t p_ranges = p_tail + 16;
    size_t p_s0 = p_ranges + size_t(nsub) * 8;
    size_t totalV, totalI = isize / 2, p_ib;
    if (x360) {
        // the Xbox 360 blob has no second stream (s1size is 0) and stops 8 bytes (4 indices) short of the
        // PS3 one, which the PC layout drops anyway: vertices fill what lies between the ranges and the indices
        if (s1size != 0 || isize == 0 || isize % 2 || ps3.size() + 8 < p_s0 + isize) return;
        size_t vbytes = ps3.size() + 8 - p_s0 - isize;
        if (vbytes % 32) return;
        totalV = vbytes / 32;
        p_ib = p_s0 + totalV * 32;
        if (totalI < 4 || p_ib + (totalI - 4) * 2 > ps3.size()) return;
    } else {
        if (s1size == 0 || s1size % 8 || isize == 0 || isize % 2) return;
        totalV = s1size / 8;
        p_ib = p_s0 + totalV * 32;
        if (p_ib + totalI * 2 > ps3.size()) return;
    }
    Bytes body;
    for (uint32_t k = 0; k < nsub; ++k)
        for (int w = 0; w < 4; ++w) app32le(body, be32(&ps3[0x14 + k * 16 + w * 4]));
    app32le(body, 0); app32le(body, isize); app32le(body, 0); app32le(body, 0);
    uint32_t prevV = 0;
    for (uint32_t k = 0; k + 1 < nsub; ++k) {
        uint32_t cumV = be32(&ps3[p_ranges + k * 8]), cumI = be32(&ps3[p_ranges + k * 8 + 4]);
        app32le(body, prevV); app32le(body, cumV); app32le(body, cumI);
        prevV = cumV;
    }
    {
        size_t b = p_ranges + size_t(nsub - 1) * 8;
        app32le(body, prevV);
        for (int w = 0; w < 4; ++w) app16le(body, be16(&ps3[b + w * 2]));
    }
    for (size_t i = 0; i < totalV; ++i) {
        uint8_t vn[32];
        std::memcpy(vn, &ps3[p_s0 + i * 32], 32);
        if (x360) {   // Xenos order -> PS3 order: dwords 0, 1, 3 are reversed, dword 2 is rotated by one byte
            for (int dw : {0, 1, 3}) std::reverse(vn + dw * 4, vn + dw * 4 + 4);
            std::rotate(vn + 8, vn + 9, vn + 12);
        }
        const uint8_t* v = vn;
        body.insert(body.end(), v, v + 8);
        body.push_back(v[10]); body.push_back(v[9]); body.push_back(v[8]); body.push_back(v[11]);
        body.push_back(v[14]); body.push_back(v[13]); body.push_back(v[12]); body.push_back(v[15]);
        app32le(body, float_roundtrip(be32(v + 16)));
        app32le(body, float_roundtrip(be32(v + 20)));
        for (int w = 0; w < 4; ++w) app16le(body, be16(v + 24 + w * 2));
    }
    size_t n_idx = totalI > 4 ? totalI - 4 : 0;
    for (size_t i = 0; i < n_idx; ++i) app16le(body, be16(&ps3[p_ib + i * 2]));
    Bytes blob;
    app32le(blob, 2); app32le(blob, nsub); app32le(blob, 1); app32le(blob, static_cast<uint32_t>(body.size() + 4)); app32le(blob, 0);
    blob.insert(blob.end(), body.begin(), body.end());
    int64_t shrunk = static_cast<int64_t>(ps3.size()) - static_cast<int64_t>(blob.size());
    // del buf[base+len(pc):base+size]; buf[base:base+len(pc)] = pc   (Python slice semantics:
    // a longer pc overwrites whatever follows the blob, and grows buf only past its end)
    if (blob.size() < size) buf.erase(buf.begin() + base + blob.size(), buf.begin() + base + size);
    size_t rep_end = std::min(base + blob.size(), buf.size());
    Bytes tail(buf.begin() + rep_end, buf.end());
    buf.resize(base);
    buf.insert(buf.end(), blob.begin(), blob.end());
    buf.insert(buf.end(), tail.begin(), tail.end());
    wle32(&buf[o0], static_cast<uint32_t>(blob.size()));
    blob_shrink += shrunk;
}

void Converter::fix_compiled_mesh_instance_blob(size_t o0) {
    Bytes& buf = out;
    if (o0 + 4 > buf.size()) return;
    uint32_t size = le32(&buf[o0]);
    size_t base = o0 + 4;
    if (size < 16 || base + size > buf.size()) return;
    uint32_t vb_size = be32(&buf[base + 8]);
    for (size_t q = base; q < base + 16; q += 4) rev4(buf, q);
    size_t end = base + size;
    size_t vb_end = std::min<size_t>(base + 16 + vb_size, end);
    // Xbox 360: every vertex dword is rotated by a byte against the PS3 one (measured on the DLC's mesh instances)
    if (x360) for (size_t q = base + 16; q + 3 < vb_end; q += 4) std::rotate(buf.begin() + q, buf.begin() + q + 1, buf.begin() + q + 4);
    for (size_t q = base + 16; q + 3 < vb_end; q += 4) std::swap(buf[q], buf[q + 2]);
}

void Converter::fix_compiled_environment_mesh_instance_blob(size_t o0) {
    Bytes& buf = out;
    if (o0 + 4 > buf.size()) return;
    uint32_t size = le32(&buf[o0]);
    size_t base = o0 + 4;
    if (size < 20 || base + size > buf.size()) return;
    for (size_t q = base; q < std::min<size_t>(base + 20, base + size - 3); q += 4) rev4(buf, q);
    if (x360) for (size_t q = base + 20; q + 3 < base + size; q += 4) std::rotate(buf.begin() + q, buf.begin() + q + 1, buf.begin() + q + 4);
    for (size_t q = base + 20; q + 3 < base + size; q += 4) std::swap(buf[q], buf[q + 2]);
}

void Converter::fix_compiled_grass_pattern_blob(size_t o0) {
    Bytes& buf = out;
    if (o0 + 4 > buf.size()) return;
    uint32_t size = le32(&buf[o0]);
    size_t base = o0 + 4;
    if (size < 24 || base + size > buf.size()) return;
    for (size_t q = base; q < base + 24; q += 4) rev4(buf, q);
    const size_t stride = 44;
    size_t nverts = (size - 24) / stride;
    for (size_t i = 0; i < nverts; ++i) {
        size_t vp = base + 24 + i * stride;
        rev4(buf, vp);
        rev4(buf, vp + 4);
        if (x360) std::rotate(buf.begin() + vp + 8, buf.begin() + vp + 9, buf.begin() + vp + 12);   // Xbox 360 colour: ARGB, PS3: RGBA
        std::swap(buf[vp + 8], buf[vp + 10]);
        for (size_t w = 12; w < 44; w += 4) rev4(buf, vp + w);
    }
}

void Converter::fix_compiled_grass_instance_blob(size_t o0) {
    Bytes& buf = out;
    if (o0 + 4 > buf.size()) return;
    uint32_t size = le32(&buf[o0]);
    size_t base = o0 + 4;
    if (size < 12 || base + size > buf.size()) return;
    if (size < 16) {
        for (size_t q = base; q < base + size; q += 4) rev4(buf, q);
        return;
    }
    uint32_t fmt_p = be32(&buf[base]), cnt_p = be32(&buf[base + 4]), str_p = be32(&buf[base + 12]);
    if (cnt_p == 0) {
        for (size_t q = base; q < base + 16; q += 4) rev4(buf, q);
        return;
    }
    size_t inst_stream_len = size_t(str_p) * 3;
    Bytes pl(buf.begin() + base, buf.begin() + base + size);
    Bytes o;
    app32le(o, fmt_p); app32le(o, cnt_p); app32le(o, 0); app32le(o, str_p);
    size_t cur = 16;
    for (uint32_t c = 0; c < cnt_p; ++c) {
        if (cur + 100 > pl.size()) break;
        uint32_t words[25];
        for (int w = 0; w < 25; ++w) words[w] = be32(&pl[cur + w * 4]);
        uint32_t ps3_idx_cnt = words[3];
        words[3] = static_cast<uint32_t>(uint64_t(ps3_idx_cnt) * 3 / 2);
        for (int w = 0; w < 25; ++w) app32le(o, words[w]);
        size_t inst_start = cur + 100, inst_end = inst_start + inst_stream_len;
        size_t lim = std::min(inst_end, pl.size());
        for (size_t q = inst_start; q + 11 < lim; q += 12) {
            app16le(o, be16(&pl[q])); app16le(o, be16(&pl[q + 2]));
            if (x360) std::rotate(pl.begin() + q, pl.begin() + q + 1, pl.begin() + q + 4);   // Xbox 360 colour dword: ARGB, PS3: RGBA
            o.push_back(pl[q + 6]); o.push_back(pl[q + 5]); o.push_back(pl[q + 4]); o.push_back(pl[q + 7]);
            app16le(o, be16(&pl[q + 8])); app16le(o, be16(&pl[q + 10]));
        }
        size_t ib_start = inst_end;
        size_t num_quads = (ps3_idx_cnt / 2) / 4;
        for (size_t qd = 0; qd < num_quads; ++qd) {
            size_t qp = ib_start + qd * 8;
            uint8_t tmp[8] = {0, 0, 0, 0, 0, 0, 0, 0};
            for (size_t b = 0; b < 8; ++b) if (qp + b < pl.size()) tmp[b] = pl[qp + b];
            uint32_t i0 = be16(tmp), i1 = be16(tmp + 2), i2 = be16(tmp + 4), i3 = be16(tmp + 6);
            auto put = [&](uint32_t v) {
                if (v > 0xffff) throw PyError{};   // struct.pack('<H') range check
                app16le(o, static_cast<uint16_t>(v));
            };
            if (qd == num_quads - 1) { put(i0); put(i1); put(i0 + 3); put(i0 + 1); put(i3); put(i2); }
            else { put(i0); put(i1); put(i0 + 3); put(i0 + 1); put(i3 + 1); put(i3); }
        }
        cur = ib_start + ps3_idx_cnt;
    }
    if (o.size() > 4) o.resize(o.size() - 4);
    uint32_t new_size = static_cast<uint32_t>(o.size());
    if (o.size() < 12) throw PyError{};
    wle32(&o[8], new_size - 12);
    wle32(&buf[o0], new_size);
    Bytes tail(buf.begin() + base + size, buf.end());
    buf.resize(base);
    buf.insert(buf.end(), o.begin(), o.end());
    buf.insert(buf.end(), tail.begin(), tail.end());
    blob_shrink -= static_cast<int64_t>(new_size) - static_cast<int64_t>(size);
}

void Converter::fix_animation_node(size_t start_pos) {
    Bytes& buf = out;
    size_t q = start_pos;
    size_t limit = std::min(buf.size(), start_pos + 0x100);
    static const uint8_t pat[4] = {0, 0, 0x1e, 0};
    while (q + 12 <= limit) {
        long long idx = -1;
        for (size_t i = q; i + 4 <= limit; ++i)
            if (std::memcmp(&buf[i], pat, 4) == 0) { idx = static_cast<long long>(i); break; }
        if (idx < 0) break;
        size_t ix = static_cast<size_t>(idx);
        if (ix >= start_pos + 8 && buf[ix - 5] == 0x0a) {
            buf[ix - 5] = 0x00;
            buf[ix + 3] = 0x0a;
        }
        q = ix + 4;
    }
}

void Converter::note_opaque(size_t o0) {
    if (o0 + 4 > out.size()) return;
    uint32_t size = le32(&out[o0]);
    size_t base = o0 + 4;
    if (size == 0 || base + size > out.size()) return;
    opaque.push_back({base, base + size});
}

void Converter::translate_bake_handles(size_t start_pos) {
    Bytes& b = out;
    std::vector<std::pair<size_t, size_t>> skips;
    for (auto& r : opaque) if (r.second > start_pos) skips.push_back(r);
    size_t sk = 0, nsk = skips.size();
    size_t i = start_pos;
    while (b.size() >= 4 && i <= b.size() - 4) {
        while (sk < nsk && skips[sk].second <= i) ++sk;
        if (sk < nsk && skips[sk].first <= i) { i = skips[sk].second; ++sk; continue; }
        if (b[i + 2] == 0x47 && b[i + 3] == 0x4B) {
            uint32_t low16 = b[i] | (b[i + 1] << 8);
            if (low16 >= 0x5000 && low16 <= 0x9FFF) {
                wle32(&b[i], 0x828D0000u | ((low16 - 0x32B8) & 0xFFFF));
                i += 4;
                continue;
            }
        } else if (b[i + 2] == 0x49 && b[i + 3] == 0x4B) {
            uint32_t low16 = b[i] | (b[i + 1] << 8);
            if (low16 >= 0x8000 && low16 <= 0x9FFF) {
                wle32(&b[i], 0x82C80000u | ((low16 + 0x4D48) & 0xFFFF));
                i += 4;
                continue;
            }
        }
        ++i;
    }
}

// ---------------------------------------------------------------------------------------------
// forge_explorer._convert_contentpackage_tail
static std::optional<Bytes> convert_contentpackage_tail(const Bytes& t) {
    const uint32_t MARK = 0xf185e3a3;
    Bytes o;
    size_t i = 0, n = t.size();
    bool first = true;
    while (i + 12 <= n) {
        bool has_uid = !first;
        size_t hl = has_uid ? 16 : 12;
        if (i + hl > n) break;
        uint32_t w[4];
        for (size_t k = 0; k < hl / 4; ++k) w[k] = be32(&t[i + 4 * k]);
        uint32_t comp = has_uid ? w[1] : w[0], slen = has_uid ? w[3] : w[2];
        if (comp != MARK || !(slen > 0 && slen <= 64)) break;
        size_t sb = size_t(slen) * 2;
        if (i + hl + sb + 2 > n) break;
        // utf-16-be decode must succeed (no unpaired surrogates)
        bool okdec = true;
        for (size_t c = 0; c < slen; ++c) {
            uint16_t u = be16(&t[i + hl + 2 * c]);
            if (u >= 0xD800 && u <= 0xDBFF) {
                if (c + 1 >= slen) { okdec = false; break; }
                uint16_t u2 = be16(&t[i + hl + 2 * (c + 1)]);
                if (!(u2 >= 0xDC00 && u2 <= 0xDFFF)) { okdec = false; break; }
                ++c;
            } else if (u >= 0xDC00 && u <= 0xDFFF) {
                okdec = false;
                break;
            }
        }
        if (!okdec) break;
        for (size_t k = 0; k < hl / 4; ++k) app32le(o, w[k]);
        for (size_t c = 0; c < slen; ++c) app16le(o, be16(&t[i + hl + 2 * c]));
        o.push_back(0); o.push_back(0);
        i += hl + sb + 2;
        first = false;
    }
    if (i == 0) return std::nullopt;
    size_t rem = n - i, m = rem - rem % 4;
    for (size_t k = 0; k < m; k += 4)
        for (int b = 3; b >= 0; --b) o.push_back(t[i + k + b]);
    o.insert(o.end(), t.begin() + i + m, t.end());
    if (o.size() != n) return std::nullopt;
    return o;
}

std::optional<Bytes> convert_resource(const Bytes& body, size_t off, size_t size, bool be, const std::string& name,
                                      const std::function<void(Converter&, uint32_t)>& soundbao_hook, bool x360) {
    const Schema& S = Schema::get();
    if (size < 4) return std::nullopt;
    if (off + 4 > body.size()) return std::nullopt;   // Python: struct.error outside the try -> caller catches
    uint32_t th = be ? be32(&body[off]) : le32(&body[off]);
    auto header_swap = [&]() -> std::optional<Bytes> {
        if (S.has_name(th) && size >= 8) {
            size_t e = std::min(off + size, body.size());
            Bytes o(body.begin() + off, body.begin() + e);
            std::reverse(o.begin(), o.begin() + std::min<size_t>(4, o.size()));
            if (o.size() > 4) std::reverse(o.begin() + 4, o.begin() + std::min<size_t>(8, o.size()));
            return o;
        }
        return std::nullopt;
    };
    try {
        if (th == CM) {
            // mesh_pc.cm_to_pc on an immutable bytes body: its validity checks return 0 (-> None);
            // past them, the first in-place write raises TypeError (-> header swap below).
            size_t o = off, nb = body.size();
            auto b32 = [&](size_t a) { return be32(&body[a]); };
            if (o + 0x34 > nb) return std::nullopt;
            uint32_t obj_size = b32(o + 4), stride = b32(o + 0xc), s0size = b32(o + 0x10), isize = b32(o + 0x14),
                     s1size = b32(o + 0x1c);
            if (!(stride == 28 || stride == 12 || stride == 40) || s0size == 0 || s0size % stride) return std::nullopt;
            uint32_t nverts = s0size / stride;
            if (!(nverts > 0 && nverts < 4000000)) return std::nullopt;
            uint64_t ib = o + 0x34ull + s0size + s1size;
            if (ib + isize > nb || o + uint64_t(obj_size) > nb) return std::nullopt;
            throw PyError{};
        }
        if (th == CEM) {
            // cem_to_pc returns a 2-tuple, never len == size -> None, unless it raises first
            if (off + 0x10 > body.size()) throw PyError{};
            return std::nullopt;
        }
        if (S.has(th)) {
            Converter c(body.data(), body.size(), be);
            c.cur_resource_name = name;
            c.soundbao_hook = soundbao_hook;
            c.x360 = x360;
            c.p = off;
            c.parse_node();
            size_t consumed = c.p - off;
            if (S.in_chain(th, OBJECT_ALLOCATOR)) return std::move(c.out);
            if (c.last_node_raw) {
                Bytes& o = c.out;
                for (size_t a = 8; a + 3 < o.size(); a += 4) std::reverse(o.begin() + a, o.begin() + a + 4);
                return std::move(o);
            }
            size_t tail_raw = c.last_node_tail_raw;
            if (th == CONTENT_PACKAGE && tail_raw > 8 && c.out.size() == size) {
                Bytes raw_tail(c.out.end() - tail_raw, c.out.end());
                if (be) {
                    auto ct = convert_contentpackage_tail(raw_tail);
                    if (ct) {
                        Bytes o(c.out.begin(), c.out.end() - tail_raw);
                        o.insert(o.end(), ct->begin(), ct->end());
                        return o;
                    }
                }
            }
            if (c.out.size() == size) return std::move(c.out);
            if (consumed < size) {
                Bytes o = std::move(c.out);
                size_t a = std::min(off + consumed, body.size()), e = std::min(off + size, body.size());
                o.insert(o.end(), body.begin() + a, body.begin() + e);
                return o;
            }
            return std::move(c.out);
        }
    } catch (...) {
    }
    return header_swap();
}

}  // namespace pop
