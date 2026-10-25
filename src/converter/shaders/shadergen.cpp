#include "shaders/shadergen.hpp"
#include "shaders/bank.hpp"
#include "shaders/d3dbc.hpp"
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace pop::shaders {

#include "shaders/shader_tables.inc"
#include "shaders/ps3_dlc_keys.inc"

// ---------------------------------------------------------------------------------------------
// engine tables
static const EffectTable* effect_table(uint8_t e) {
    for (const auto& t : kEffects) if (t.effect == e) return &t;
    return nullptr;
}

struct Field { std::string name; uint32_t mask; uint32_t shift; };

// {MACRO: (mask, shift)}: the name stored on row i describes row i+1's mask/shift (delta-1, proved
// against 447 shipped EKGoo shaders); row 0 is SKN. Row names are global (unioned across effects).
static std::vector<Field> key_fields(uint8_t eff) {
    static std::map<uint32_t, std::string> names;
    if (names.empty())
        for (const auto& t : kEffects)
            for (uint32_t i = 0; i < t.nrows; ++i)
                if (t.rows[i].name[0] && !names.count(t.rows[i].row)) names[t.rows[i].row] = t.rows[i].name;
    std::vector<Field> out;
    const EffectTable* t = effect_table(eff);
    if (!t) return out;
    if (t->nrows && t->rows[0].mask) out.push_back({"SKN", t->rows[0].mask, t->rows[0].shift});
    for (uint32_t i = 0; i < t->nrows; ++i) {
        const FieldRow& r = t->rows[i];
        if (!r.mask || r.row == 0) continue;
        auto it = names.find(r.row - 1);
        if (it != names.end()) out.push_back({it->second, r.mask, r.shift});
    }
    return out;
}

static uint32_t field_value(const std::vector<Field>& f, const char* name, uint64_t key) {
    for (const auto& x : f) if (x.name == name) return static_cast<uint32_t>((key >> x.shift) & x.mask);
    return 0;
}

static uint64_t canonicalize(uint64_t key) {
    const uint8_t eff = key & 0xFF;
    for (const auto& r : kCanonRules)
        if (r.effect == eff && ((key ^ r.val) & r.mask) == 0) key &= r.val;
    const EffectTable* t = effect_table(eff);
    if (t && t->nrows > 55) {
        const FieldRow &r55 = t->rows[55], &r13 = t->rows[13];
        if (r55.mask && ((key >> r55.shift) & r55.mask) == 4 && r13.mask) {
            const uint64_t smask = static_cast<uint64_t>(r13.mask) << r13.shift;
            key = (key & ~smask) | (smask & (1ull << r13.shift));
        }
    }
    return key;
}

static const std::map<uint8_t, const char*> kEffectSource = {
    {4, "ekgeneric.fx"}, {77, "ekgeneric.fx"}, {25, "ekgoo.fx"}, {7, "eksprites.fx"},
    {12, "ekgrass.fx"}, {13, "ekenvmesh.fx"}};

// ---------------------------------------------------------------------------------------------
// SHA-1 (identity minting must match the Python build: first 8 bytes, little-endian)
static uint64_t sha1_u64(const Bytes& m) {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    Bytes d = m;
    const uint64_t bits = static_cast<uint64_t>(m.size()) * 8;
    d.push_back(0x80);
    while (d.size() % 64 != 56) d.push_back(0);
    for (int i = 7; i >= 0; --i) d.push_back(static_cast<uint8_t>(bits >> (8 * i)));
    auto rol = [](uint32_t v, int s) { return (v << s) | (v >> (32 - s)); };
    for (size_t c = 0; c < d.size(); c += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (d[c + 4 * i] << 24) | (d[c + 4 * i + 1] << 16) | (d[c + 4 * i + 2] << 8) | d[c + 4 * i + 3];
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], cc = h[2], dd = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & cc) | (~b & dd); k = 0x5A827999; }
            else if (i < 40) { f = b ^ cc ^ dd; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & cc) | (b & dd) | (cc & dd); k = 0x8F1BBCDC; }
            else { f = b ^ cc ^ dd; k = 0xCA62C1D6; }
            const uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = dd; dd = cc; cc = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += cc; h[3] += dd; h[4] += e;
    }
    uint8_t digest[8];
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 4; ++j) digest[4 * i + j] = static_cast<uint8_t>(h[i] >> (24 - 8 * j));
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | digest[i];
    return v;
}

struct BytesHash {
    size_t operator()(const Bytes& b) const noexcept {
        uint64_t h = 1469598103934665603ull;
        for (uint8_t x : b) { h ^= x; h *= 1099511628211ull; }
        return static_cast<size_t>(h);
    }
};

struct Identities {
    std::unordered_map<Bytes, uint64_t, BytesHash> vs, ps;
    std::set<uint64_t> used;
    explicit Identities(const Bank& b) {
        for (const auto& r : b.records) {
            vs.emplace(r.vs(), r.f16());
            ps.emplace(r.ps(), r.f24());
            used.insert(r.f16());
            used.insert(r.f24());
        }
    }
    uint64_t get(std::unordered_map<Bytes, uint64_t, BytesHash>& t, const Bytes& payload) {
        auto it = t.find(payload);
        if (it != t.end()) return it->second;
        uint64_t h = sha1_u64(payload);
        while (used.count(h)) h += 0x9E3779B97F4A7C15ull;
        used.insert(h);
        t.emplace(payload, h);
        return h;
    }
};

// ---------------------------------------------------------------------------------------------
// D3DCompile from d3dcompiler_47.dll (ships with Windows): the same compiler fxc.exe wraps
struct D3DMacro { const char* Name; const char* Definition; };
struct IBlob {   // ID3DBlob (IUnknown + GetBufferPointer/GetBufferSize)
    virtual HRESULT __stdcall QueryInterface(const IID&, void**) = 0;
    virtual ULONG __stdcall AddRef() = 0;
    virtual ULONG __stdcall Release() = 0;
    virtual void* __stdcall GetBufferPointer() = 0;
    virtual SIZE_T __stdcall GetBufferSize() = 0;
};
struct IInclude {   // ID3DInclude
    virtual HRESULT __stdcall Open(int type, const char* file, const void* parent, const void** data, UINT* bytes) = 0;
    virtual HRESULT __stdcall Close(const void* data) = 0;
};
typedef HRESULT(__stdcall* D3DCompileFn)(const void*, SIZE_T, const char*, const D3DMacro*, IInclude*,
                                          const char*, const char*, UINT, UINT, IBlob**, IBlob**);

static std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

struct SourceInclude : IInclude {
    std::map<std::string, const Bytes*> files;   // lowercase basename -> text
    HRESULT __stdcall Open(int, const char* file, const void*, const void** data, UINT* bytes) override {
        std::string f = file;
        size_t k = f.find_last_of("/\\");
        auto it = files.find(lower(k == std::string::npos ? f : f.substr(k + 1)));
        if (it == files.end()) return E_FAIL;
        *data = it->second->data();
        *bytes = static_cast<UINT>(it->second->size());
        return S_OK;
    }
    HRESULT __stdcall Close(const void*) override { return S_OK; }
};

class Compiler {
public:
    Compiler(const Bank& bank, const std::string& dllPath) {
        mod_ = LoadLibraryA(dllPath.empty() ? "d3dcompiler_47.dll" : dllPath.c_str());
        if (!mod_) throw std::runtime_error("cannot load d3dcompiler_47.dll");
        fn_ = reinterpret_cast<D3DCompileFn>(GetProcAddress(mod_, "D3DCompile"));
        if (!fn_) throw std::runtime_error("d3dcompiler_47.dll has no D3DCompile");
        for (const auto& s : bank.sources) inc_.files[lower(s.basename())] = &s.text;
    }
    // -> (vs, ps), error text on failure
    bool compile(uint8_t effect, std::map<std::string, std::string> defines, Bytes& vs, Bytes& ps, std::string& err) {
        auto src = kEffectSource.find(effect);
        if (src == kEffectSource.end()) { err = "no source for effect"; return false; }
        defines["PC"] = "1";   // the shipped PC build (proved by g_OutlineScaleFactor)
        if (!one(src->second, "ps_3_0", "PSMain", defines, ps, err)) { err = "PS: " + err; return false; }
        for (const auto& s : ps_input_semantics(ps)) defines["VTXOUT_" + s] = "1";
        if (!one(src->second, "vs_3_0", "VSMain", defines, vs, err)) { err = "VS: " + err; return false; }
        return true;
    }
private:
    bool one(const char* file, const char* target, const char* entry, const std::map<std::string, std::string>& defs,
             Bytes& out, std::string& err) {
        auto it = inc_.files.find(file);
        if (it == inc_.files.end()) { err = std::string("source not in bank: ") + file; return false; }
        std::vector<D3DMacro> m;
        for (const auto& [k, v] : defs) m.push_back({k.c_str(), v.c_str()});   // sorted by name, like the Python build
        m.push_back({nullptr, nullptr});
        // /O3 /Gec /Zpr  ->  OPTIMIZATION_LEVEL3 | ENABLE_BACKWARDS_COMPATIBILITY | PACK_MATRIX_ROW_MAJOR
        const UINT flags = (1u << 15) | (1u << 12) | (1u << 3);
        IBlob* code = nullptr; IBlob* errs = nullptr;
        HRESULT hr = fn_(it->second->data(), it->second->size(), file, m.data(), &inc_, entry, target, flags, 0, &code, &errs);
        if (FAILED(hr) || !code) {
            err = errs ? std::string(static_cast<const char*>(errs->GetBufferPointer()), errs->GetBufferSize()) : "D3DCompile failed";
            if (errs) errs->Release();
            if (code) code->Release();
            return false;
        }
        const uint8_t* p = static_cast<const uint8_t*>(code->GetBufferPointer());
        out.assign(p, p + code->GetBufferSize());
        code->Release();
        if (errs) errs->Release();
        return true;
    }
    HMODULE mod_ = nullptr;
    D3DCompileFn fn_ = nullptr;
    SourceInclude inc_;
};

// ---------------------------------------------------------------------------------------------
// per-effect facts learned from the retail records of that effect
struct Learned {
    uint64_t flags = 0;
    std::map<std::string, SamplerEntry> sampler;                       // sampler -> its fixed entry
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, Tables> states;  // (OUTLINE, SHADERCONFIG, SKYBLEND)
};

static Learned learn(const Bank& retail, uint8_t eff, const std::vector<Field>& f) {
    Learned L;
    std::map<uint64_t, int> fl;
    for (const auto& r : retail.records) {
        if ((r.key & 0xFF) != eff) continue;
        ++fl[r.flags];
        Tables t = r.tables();
        for (const auto* lst : {&t.A, &t.B})
            for (const auto& e : *lst) L.sampler.emplace(e.sampler, e);
        auto k = std::make_tuple(field_value(f, "OUTLINE", r.key), field_value(f, "SHADERCONFIG", r.key), field_value(f, "SKYBLEND", r.key));
        if (!L.states.count(k)) { Tables s; s.pairs = t.pairs; s.strings = t.strings; L.states[k] = s; }
    }
    int best = -1;
    for (auto& [v, c] : fl) if (c > best) { best = c; L.flags = v; }   // most common (ties: smallest value)
    return L;
}

// ---------------------------------------------------------------------------------------------
BuildResult build_shader_bank(const std::string& retailPath, const std::string& consolePath, const std::string& outPath,
                              const std::string& dll, const std::string& logicalOut) {
    BuildResult res;
    Bank bank = parse_bank(container_decompress(read_file(retailPath)));
    res.retail = static_cast<int>(bank.records.size());
    std::set<uint64_t> retailKeys;
    for (const auto& r : bank.records) retailKeys.insert(r.key);
    for (uint64_t k : retailKeys)
        if (canonicalize(k) != k) throw std::runtime_error("retail key not canonical: the engine tables do not match this exe");

    std::set<uint64_t> requested(std::begin(kRuntimeKeys), std::end(kRuntimeKeys));
    (void)consolePath;   // the DLC's permutation list is compiled in: PS3 and Xbox 360 files ask for the same set
    requested.insert(std::begin(kDlcBankKeys), std::end(kDlcBankKeys));
    std::set<uint64_t> need;
    for (uint64_t k : requested) {
        const uint8_t e = k & 0xFF;
        if (e >= 26 && e <= 39) continue;            // EKFramejob*: engine-internal
        const uint64_t c = canonicalize(k);
        if (!retailKeys.count(c)) need.insert(c);
    }

    Compiler comp(bank, dll);
    Identities ids(bank);
    std::map<uint8_t, std::vector<Field>> fields;
    std::map<uint8_t, Learned> learned;
    std::vector<Record> made;
    for (uint64_t key : need) {                       // ascending, like the Python build
        const uint8_t eff = key & 0xFF;
        auto fail = [&](const std::string& why) {
            ++res.failed;
            char b[32]; std::snprintf(b, sizeof b, "%016llX", static_cast<unsigned long long>(key));
            res.errors.push_back(std::string(b) + ": " + why);
        };
        if (!kEffectSource.count(eff)) { fail("effect not validated"); continue; }
        if (!fields.count(eff)) { fields[eff] = key_fields(eff); learned[eff] = learn(bank, eff, fields[eff]); }
        const auto& f = fields[eff];
        std::map<std::string, std::string> defs;
        for (const auto& x : f) defs[x.name] = std::to_string((key >> x.shift) & x.mask);
        Bytes vs, ps; std::string err;
        if (!comp.compile(eff, defs, vs, ps, err)) { fail(err.substr(0, 300)); continue; }
        const Learned& L = learned[eff];
        auto sk = std::make_tuple(field_value(f, "OUTLINE", key), field_value(f, "SHADERCONFIG", key), field_value(f, "SKYBLEND", key));
        auto st = L.states.find(sk);
        if (st == L.states.end()) { fail("no retail render-state list for OUTLINE/SHADERCONFIG/SKYBLEND"); continue; }
        Tables t;
        t.pairs = st->second.pairs;
        t.strings = st->second.strings;
        bool ok = true;
        auto entries = [&](const Bytes& code, std::vector<SamplerEntry>& out) {
            for (const auto& [name, c] : parse_shader(code).consts) {     // std::map: sorted by name
                if (c.set != RegSet::Sampler) continue;
                auto s = L.sampler.find(name);
                if (s == L.sampler.end()) { fail("sampler " + name + " never seen in retail"); ok = false; return; }
                SamplerEntry e = s->second;
                e.a = c.reg;                                               // the CTAB register
                out.push_back(e);
            }
        };
        entries(ps, t.A);
        if (ok) entries(vs, t.B);
        if (!ok) continue;
        Record r;
        r.type = 4;
        r.key = key;
        r.flags = L.flags;
        const uint64_t f16 = ids.get(ids.vs, vs), f24 = ids.get(ids.ps, ps);
        r.blob = build_blob(vs, ps, f16, f24, parse_shader(vs).ninstr + 1, parse_shader(ps).ninstr, t);
        made.push_back(std::move(r));
    }
    res.generated = static_cast<int>(made.size());
    bank.records.insert(bank.records.end(), made.begin(), made.end());
    Bytes logical = write_bank(bank);
    if (!logicalOut.empty()) write_file(logicalOut, logical);
    write_file(outPath, container_compress(logical));
    return res;
}

}  // namespace pop::shaders
