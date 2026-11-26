// products.cpp -- port of soundbao_v2 s3_audio / src_audio / s4_products / s4b_unify / s6_layers.
#include "sb/products.hpp"

#include <cfenv>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <set>

#include "audio/adpcm.hpp"
#include "audio/atrac3.hpp"
#include "audio/xma.hpp"
#include "audio/resample.hpp"
#include "audio/vorbis.hpp"
#include "sb/util.hpp"

namespace fs = std::filesystem;

namespace pop::sb {

namespace {

constexpr uint32_t CODEC_PCM = 1, CODEC_OGG = 4;
const char* const kLangs[5] = {"English", "French", "Spanish", "German", "Italian"};   // s3_audio.CAP order
const char* const kCaps[5] = {"Eng", "Fre", "Spa", "Ger", "Ita"};

std::optional<std::string> langtag(int64_t tag) {
    switch (tag) {
    case 1: return std::string("English");
    case 2: return std::string("French");
    case 3: return std::string("Spanish");
    case 5: return std::string("German");
    case 8: return std::string("Italian");
    default: return std::nullopt;
    }
}
int tagof(const std::string& l) {
    if (l == "English") return 1;
    if (l == "French") return 2;
    if (l == "Spanish") return 3;
    if (l == "German") return 5;
    return 8;
}

// first marker (021f0010 / 021f0011); -1 if none
long long find_marker(const Bytes& raw) {
    long long best = -1;
    for (uint8_t last : {0x10, 0x11}) {
        for (size_t i = 0; i + 4 <= raw.size(); ++i)
            if (raw[i] == 0x02 && raw[i + 1] == 0x1f && raw[i + 2] == 0x00 && raw[i + 3] == last) {
                if (best < 0 || static_cast<long long>(i) < best) best = static_cast<long long>(i);
                break;
            }
    }
    return best;
}
// raw[k:] with Python's k = -1 meaning the last byte
Bytes from_marker(const Bytes& raw) {
    long long k = find_marker(raw);
    if (k < 0) return raw.empty() ? Bytes() : Bytes(raw.end() - 1, raw.end());
    return Bytes(raw.begin() + k, raw.end());
}

}  // namespace

// ---------------------------------------------------------------------------------------------
LazyStreamed::LazyStreamed(const std::string& p) : path(p) {
    FILE* f = nullptr;
    if (fopen_s(&f, p.c_str(), "rb") != 0 || !f) throw FormatError("cannot open " + p);
    auto rd = [&](uint64_t off, void* dst, size_t n) -> bool {
        if (_fseeki64(f, static_cast<long long>(off), SEEK_SET) != 0) return false;
        return fread(dst, 1, n, f) == n;
    };
    _fseeki64(f, 0, SEEK_END);
    uint64_t fsize = static_cast<uint64_t>(_ftelli64(f));
    uint8_t hdr[0x15];
    if (!rd(0, hdr, sizeof hdr) || std::memcmp(hdr, "scimitar", 8) != 0) { fclose(f); throw FormatError(p + ": not a forge"); }
    uint64_t io;
    std::memcpy(&io, hdr + 0xD, 8);
    // The entry table is chunked: the first holds up to 5000 slots at io + 0x68; a forge that grew past that (the
    // retail language forges: 6260 entries) points to the next chunk at io + 0x38, whose header (8 bytes in) gives
    // where its table starts. Stopping at the first chunk lost ~1260 retail sounds per language.
    auto walk = [&](uint64_t table) {
        for (size_t k = 0;; ++k) {
            uint64_t o = table + k * 16;
            uint8_t ent[16];
            if (o + 16 > fsize || !rd(o, ent, 16)) break;
            uint64_t off;
            uint32_t uid, size;
            std::memcpy(&off, ent, 8);
            std::memcpy(&uid, ent + 8, 4);
            std::memcpy(&size, ent + 12, 4);
            uint8_t fd[0x180 + 8];
            size_t avail = static_cast<size_t>(std::min<uint64_t>(sizeof fd, off + 8 <= fsize ? fsize - off : 0));
            if (!off || off + 8 > fsize || !rd(off, fd, avail) || std::memcmp(fd, "FILEDATA", 8) != 0) break;
            size_t e = 8;
            while (e < avail && fd[e]) ++e;
            entries.push_back({off, uid, size, std::string(reinterpret_cast<char*>(fd + 8), e - 8)});
        }
    };
    walk(io + 0x68);
    {
        uint64_t next = 0;
        uint8_t np[8];
        if (rd(io + 0x38, np, 8)) std::memcpy(&next, np, 8);
        for (int chunk = 0; chunk < 16 && next && next + 0x10 <= fsize; ++chunk) {
            uint8_t hd[0x10];
            if (!rd(next, hd, sizeof hd)) break;
            uint64_t table = 0;
            std::memcpy(&table, hd + 8, 8);
            if (!table || table >= fsize) break;
            const size_t before = entries.size();
            walk(table);
            if (entries.size() == before) break;
            break;   // the header of a third chunk is not known; the retail forges have two
        }
    }
    fclose(f);
    for (size_t i = 0; i < entries.size(); ++i) {
        const std::string& nm = entries[i].name;
        size_t b = nm.find("_BAO_0x");
        if (b == std::string::npos) continue;
        auto id = hex_after_0x(nm);
        if (!id) continue;
        by_id[*id] = {nm.substr(0, b), i};
    }
}

Bytes LazyStreamed::payload(size_t i) const {
    const Entry& e = entries[i];
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) throw FormatError("cannot open " + path);
    Bytes b(e.size);
    _fseeki64(f, static_cast<long long>(e.off + 440), SEEK_SET);
    size_t got = e.size ? fread(b.data(), 1, e.size, f) : 0;
    fclose(f);
    b.resize(got);
    return b;
}

// ---------------------------------------------------------------------------------------------
namespace {

struct Stats {
    std::mutex mu;
    std::map<std::string, long long> m;
    void add(const std::string& k, long long n = 1) { std::lock_guard<std::mutex> lk(mu); m[k] += n; }
};

struct Ctx {
    const ProductInputs& in;
    Stats stats;
    // PS3 DLC blobs by key
    std::map<BlobKey, const Bytes*> blob;
    std::map<BlobKey, int64_t> tag;
    std::map<BlobKey, size_t> nblobs;
    // s3/src_audio: DLC companions (+ nothing from the base: never decisive, see header note)
    std::map<std::pair<uint32_t, int64_t>, std::vector<const Bytes*>> comp_s3;   // (id, tag)
    std::map<std::pair<uint32_t, int64_t>, std::vector<const Bytes*>> comp_tw;   // the same, only blobs that are twins of retail data
    std::map<uint32_t, std::vector<std::pair<int64_t, const Bytes*>>> comp;       // id -> (tag, blob)
    // retail streamed (rs) and PS3 streamed (ds / base)
    std::map<std::string, std::unique_ptr<LazyStreamed>> rs, ds, bs;
    // src_audio.ctx()['st']: [(L, forge)] in order Common, Eng.., each dlc then base
    std::vector<std::pair<std::string, const LazyStreamed*>> st;
    std::set<uint32_t> sub5_kids;
    // RETLOOP
    std::map<uint32_t, Bytes> retloop_rec;
    std::map<uint32_t, bool> retloop_resident;
    std::set<uint32_t> boot_comps;
    explicit Ctx(const ProductInputs& i) : in(i) {}
};

bool in_rs(const Ctx& c, const std::string& L, uint32_t id) {
    auto it = c.rs.find(L);
    return it != c.rs.end() && it->second->by_id.count(id);
}
bool in_ds(const Ctx& c, const std::string& L, uint32_t id) {
    auto it = c.ds.find(L);
    return it != c.ds.end() && it->second->by_id.count(id);
}

// ---- src_audio.locate ----
std::pair<std::optional<Bytes>, std::string> locate(const Ctx& c, const Bytes& rec, const std::optional<std::string>& lang) {
    uint32_t cid = B(rec, 0x44), size = B(rec, 0x30), size2 = B(rec, 0x80);
    std::vector<int64_t> tags = lang ? std::vector<int64_t>{tagof(*lang), 0} : std::vector<int64_t>{0, 1};
    std::vector<const Bytes*> inb;
    if (auto it = c.comp.find(cid); it != c.comp.end())
        for (auto& [t, bl] : it->second)
            if (std::find(tags.begin(), tags.end(), t) != tags.end()) inb.push_back(bl);
    // Xbox 360 in-memory XMA can hold +0x80 bytes, not +0x30 (MK Ballroom sting 0x477A7A: 36936 vs 36904)
    for (const Bytes* bl : inb)
        if (bl->size() - 0x28 == size || (B(rec, 0x58) == 0 && bl->size() - 0x28 == size2)) return {*bl, "inb"};
    std::vector<std::string> langs = lang ? std::vector<std::string>{*lang, "Common"} : std::vector<std::string>{"Common"};
    std::optional<Bytes> ent;
    for (auto& L : langs) {
        for (auto& [L2, fo] : c.st) {
            if (L2 != L) continue;
            auto it = fo->by_id.find(cid);
            if (it == fo->by_id.end()) continue;
            Bytes raw = fo->payload(it->second.second);
            long long k = find_marker(raw);
            if (k >= 0) { ent = Bytes(raw.begin() + k, raw.end()); break; }
        }
        if (ent) break;
    }
    if (!ent) return {std::nullopt, "nosrc"};
    if (ent->size() - 0x28 == size) return {ent, "stream"};
    for (const Bytes* bl : inb) {
        if (bl->size() - 0x28 + ent->size() - 0x28 == size) {
            Bytes r(*bl);
            r.insert(r.end(), ent->begin() + 0x28, ent->end());
            return {r, "prefetch+stream"};
        }
    }
    return {std::nullopt, "size_mismatch"};
}

struct Decoded { std::vector<int16_t> pcm; int ch; int rate; size_t ns; };

// generic vgmstream-cli loop render for decoders whose state is restored at the loop start
std::vector<int16_t> render_loop(const std::vector<int16_t>& one, int ch, size_t ls, size_t le, uint32_t rate) {
    size_t fade = size_t(10) * rate, fstart = ls + 2 * (le - ls), total = fstart + fade;
    std::vector<int16_t> out(total * ch, 0);
    for (size_t t = 0; t < total; ++t) {
        size_t src = t < le ? t : ls + (t - ls) % (le - ls);
        for (int k = 0; k < ch; ++k) {
            int16_t v = src * ch + k < one.size() ? one[src * ch + k] : 0;
            if (t >= fstart) {
                float fd = static_cast<float>(fade - (t - fstart)) / fade;
                v = static_cast<int16_t>(static_cast<int>(v * fd));
            }
            out[t * ch + k] = v;
        }
    }
    return out;
}

// ---- src_audio.decode (vgmstream semantics) ----
std::optional<Decoded> decode_impl(const Bytes& rec, const Bytes& compfull, const std::string& how) {
    uint32_t codec = B(rec, 0x8c), ch = B(rec, 0x6c), rate = B(rec, 0x74);
    if (compfull.size() < 0x28) return std::nullopt;
    const uint8_t* data = compfull.data() + 0x28;
    size_t len = compfull.size() - 0x28;
    if (codec == 2) {
        if (ch != 1) return std::nullopt;
        auto pcm = audio::psx_adpcm_decode(data, len);
        size_t ns = pcm.size();
        return Decoded{std::move(pcm), 1, static_cast<int>(rate), ns};
    }
    bool loop = (B(rec, 0x5c) & 1) != 0;
    size_t ns = B(rec, 0x7c);
    size_t ls = ns, le = static_cast<size_t>(B(rec, 0x84)) + ns;
    if (ch < 1 || ch > 8) return std::nullopt;
    if (codec == 7) {
        uint32_t mode = B(rec, 0xa0);
        if (mode < 1 || mode > 2) return std::nullopt;
        static const int bt[3] = {0x60, 0x98, 0xC0};
        int ba = bt[mode] * static_cast<int>(ch);
        auto pcm = audio::atrac3_render(data, len, static_cast<int>(ch), ba, ba == 0x60 * static_cast<int>(ch) && ch > 1,
                                        ns, loop, ls, le, rate);
        size_t n = pcm.size() / ch;
        return Decoded{std::move(pcm), static_cast<int>(ch), static_cast<int>(rate), n};
    }
    if (codec == 5) {   // Xbox 360 XMA: vgmstream-cli renders it (loops included, like it did for the PS3 ATRAC3 build)
        // a memory prefetch joined to its streamed rest is not a file vgmstream can open next to the record (it would
        // stop at the join): feed it the joined packets as one raw stream instead
        std::optional<audio::XmaDecoded> d;
        // an in-memory companion of +0x80 bytes (longer than +0x30) starts with a 32-byte XMAWAVEFORMAT and a seek table,
        // which vgmstream's record route reads as silence (MK sting 0x477A7A): decode it as a raw stream as well
        const bool withHeader = how == "inb" && len == B(rec, 0x80) && B(rec, 0x80) != B(rec, 0x30);
        if (how == "prefetch+stream") d = audio::vgmstream_decode_xma1_raw(Bytes(compfull.begin() + 0x28, compfull.end()), static_cast<int>(ch), static_cast<int>(rate), ns);
        else if (withHeader) d = audio::vgmstream_decode_xma1_stream(Bytes(compfull.begin() + 0x28, compfull.end()), static_cast<int>(ch), static_cast<int>(rate), ns);
        else d = audio::vgmstream_decode(rec, compfull);
        if (!d || d->ch < 1) return std::nullopt;
        size_t n = d->pcm.size() / d->ch;
        return Decoded{std::move(d->pcm), d->ch, d->rate, n};
    }
    if (codec == 3) {
        auto one = audio::ubi_ima_decode(data, len, static_cast<int>(ch), loop ? le : ns);
        if (loop) one = render_loop(one, static_cast<int>(ch), ls, le, rate);
        size_t n = one.size() / ch;
        return Decoded{std::move(one), static_cast<int>(ch), static_cast<int>(rate), n};
    }
    return std::nullopt;
}

// DEV (POP2K8_AUDLOG): one line per decoded sound -- id, codec, length, and how much of the tail is silent
std::optional<Decoded> decode(const Bytes& rec, const Bytes& compfull, const std::string& how) {
    auto d = decode_impl(rec, compfull, how);
    if (d && std::getenv("POP2K8_AUDLOG")) {
        size_t n = d->pcm.size() / std::max(1, d->ch), last = n;
        while (last > 0) {
            bool zero = true;
            for (int k = 0; k < d->ch && zero; ++k) zero = std::abs(d->pcm[(last - 1) * d->ch + k]) < 8;
            if (!zero) break;
            --last;
        }
        std::fprintf(stderr, "AUDLEN %08x codec %u rate %d ch %d total %zu tail_silence %zu rec_ns %u rec_rate %u loop_end %u how %s\n", B(rec, 0x28), B(rec, 0x8c), d->rate, d->ch, n, n - last,
                     B(rec, 0x7c), B(rec, 0x74), B(rec, 0x84), how.c_str());
    }
    return d;
}

Bytes swap_rec_pc(const Bytes& ps3) {
    Bytes r(ps3.begin(), ps3.begin() + std::min<size_t>(0xA4, ps3.size()));
    if (r.size() >= 8) std::reverse(r.begin() + 4, r.begin() + 8);
    for (size_t i = 0x20; i + 3 < 0xA4 && i + 3 < r.size(); i += 4) std::reverse(r.begin() + i, r.begin() + i + 4);
    r.insert(r.end(), {0xff, 0xff, 0xff, 0xff});
    return r;
}

Bytes pc_record(const Bytes& ps3, uint32_t codec, uint32_t ch, uint32_t rate, uint64_t ns, uint64_t size, bool streamed,
                bool loop = false) {
    Bytes r = swap_rec_pc(ps3);
    auto P = [&](size_t o, uint64_t v) { PL(r, o, static_cast<uint32_t>(v)); };
    P(0x30, size); P(0x80, size); P(0x6c, ch); P(0x74, rate); P(0x8c, codec);
    P(0x68, 0); P(0x70, 0); P(0x9c, 0); P(0xa0, 1); P(0x54, 0);
    P(0x50, streamed ? 1 : 0); P(0x58, streamed ? 1 : 0);
    if (codec == CODEC_PCM) P(0x78, uint64_t(rate) * ch * 2);
    else P(0x78, size * rate / std::max<uint64_t>(1, ns));
    if (loop) { P(0x7c, 0); P(0x84, ns); P(0x88, ns * ch * 2); }
    else { P(0x7c, ns); P(0x84, 0); P(0x88, 0); }
    return r;
}

Bytes companion(const Bytes& ps3_hdr, uint32_t cls, const Bytes& data) {
    Bytes h(0x28, 0);
    for (int i = 0; i < 4; ++i) h[i] = ps3_hdr[i];
    PL(h, 4, 0x28);
    for (int i = 8; i < 0x18; ++i) h[i] = ps3_hdr[i];
    PL(h, 0x20, cls << 24);
    PL(h, 0x24, 2);
    h.insert(h.end(), data.begin(), data.end());
    return h;
}

uint32_t serial_for(const BlobKey& k, const char* what) {
    std::string s = std::to_string(k.r.forge) + "|" + k.r.bundle + "|" + k.r.res + "|" + std::to_string(k.r.occ) + "|" +
                    std::to_string(k.j) + "|" + what;
    return crc32(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

struct Ogg { Bytes ogg; int ch, rate; uint64_t ns; };

Ogg encode_ogg(const Decoded& d, uint32_t serial) {
    int target = d.ch == 1 ? 32000 : 48000;
    auto f = audio::to_float_for_ogg(d.pcm, d.ch, d.rate, target);
    Bytes ogg = audio::vorbis_encode(f, d.ch, target, serial, 32768);
    auto info = audio::ogg_info(ogg.data(), ogg.size());
    return {std::move(ogg), info->channels, info->rate, info->frames};
}

Bytes silent_ogg(double seconds, uint32_t serial) {
    size_t n = std::max<size_t>(320, static_cast<size_t>(seconds * 32000));
    std::vector<float> z(n, 0.0f);
    return audio::vorbis_encode(z, 1, 32000, serial, 0);
}


// ---- s6_layers helpers ----
size_t header_pages(const Bytes& ogg) {
    size_t p = 0;
    for (int i = 0; i < 2; ++i) {
        uint8_t n = ogg.at(p + 26);
        size_t sum = 0;
        for (int k = 0; k < n; ++k) sum += ogg.at(p + 27 + k);
        p += 27 + n + sum;
    }
    return p;
}

// layered.build with SETUP = the given setup size
Bytes layered_build(const std::vector<Bytes>& oggs, uint32_t nblocks, size_t setup) {
    size_t Lc = oggs.size();
    std::vector<Bytes> setups, rest;
    for (auto& o : oggs) {
        size_t k = std::min(setup, o.size());
        setups.emplace_back(o.begin(), o.begin() + k);
        rest.emplace_back(o.begin() + k, o.end());
    }
    std::vector<std::vector<Bytes>> chunks(nblocks);
    for (uint32_t b = 0; b < nblocks; ++b)
        for (size_t k = 0; k < Lc; ++k) {
            size_t n = rest[k].size();
            size_t a = n * b / nblocks, z = n * (size_t(b) + 1) / nblocks;
            chunks[b].emplace_back(rest[k].begin() + a, rest[k].begin() + z);
        }
    size_t bh = 8 + 4 * Lc;
    std::vector<size_t> bsizes;
    for (auto& row : chunks) {
        size_t t = bh;
        for (auto& c2 : row) t += c2.size();
        bsizes.push_back(t);
    }
    Bytes out(0x5c, 0);
    PL(out, 0, 0x00100009); PL(out, 4, 0); PL(out, 8, static_cast<uint32_t>(Lc)); PL(out, 12, nblocks);
    PL(out, 16, static_cast<uint32_t>(bh));
    size_t ss = 4 * Lc;
    for (auto& s2 : setups) ss += s2.size();
    PL(out, 0x14, static_cast<uint32_t>(ss));
    PL(out, 0x18, nblocks ? static_cast<uint32_t>(bsizes[0]) : 0);
    for (size_t k = 0; k < Lc; ++k) PL(out, 0x1c + 4 * k, static_cast<uint32_t>(rest[k].size()));
    for (auto& s2 : setups) put32(out, static_cast<uint32_t>(s2.size()));
    for (auto& s2 : setups) out.insert(out.end(), s2.begin(), s2.end());
    for (uint32_t b = 0; b < nblocks; ++b) {
        uint32_t nxt = b + 1 < nblocks ? static_cast<uint32_t>(bsizes[b + 1]) : 0;
        put32(out, 3);
        put32(out, nxt);
        for (auto& c2 : chunks[b]) put32(out, static_cast<uint32_t>(c2.size()));
        for (auto& c2 : chunks[b]) out.insert(out.end(), c2.begin(), c2.end());
    }
    return out;
}

// PS3 (BE) layered container -> per-layer streams (setup + chunks in block order)
std::optional<std::vector<Bytes>> layered_split_be(const Bytes& q) {
    auto rb = [&](size_t o) { return rd32(q, o, true); };
    if (q.size() < 0x5c) return std::nullopt;
    uint32_t Lc = rb(8);
    if (Lc < 1 || Lc > 16) return std::nullopt;
    std::vector<uint32_t> hs(Lc);
    for (uint32_t k = 0; k < Lc; ++k) hs[k] = rb(0x5c + 4 * k);
    size_t off = 0x5c + 4 * size_t(Lc);
    std::vector<Bytes> streams(Lc);
    for (uint32_t k = 0; k < Lc; ++k) {
        streams[k].assign(q.begin() + off, q.begin() + off + hs[k]);
        off += hs[k];
    }
    uint32_t nxt = rb(0x18);
    size_t p = off;
    while (p < q.size() && nxt != 0 && nxt != 0xffffffffu) {
        uint32_t bsz = nxt;
        nxt = rb(p + 4);
        size_t o = p + 8 + 4 * size_t(Lc);
        for (uint32_t k = 0; k < Lc; ++k) {
            uint32_t sz = rb(p + 8 + 4 * k);
            streams[k].insert(streams[k].end(), q.begin() + o, q.begin() + o + sz);
            o += sz;
        }
        p += bsz;
    }
    return streams;
}
}  // namespace

// ---------------------------------------------------------------------------------------------
std::vector<std::vector<int16_t>> debug_decode_layers(const Bytes& rec, const Bytes& cont) {
    std::vector<std::vector<int16_t>> out;
    Bytes q(cont.begin() + 0x28, cont.end());
    auto streams = layered_split_be(q);
    if (!streams) return out;
    uint32_t want = B(rec, 0xa4 + 16);
    for (uint32_t kk = 0; kk < B(q, 8); ++kk) {
        size_t e = 0xa4 + 40 * size_t(kk);
        out.push_back(audio::ubi_ima_decode((*streams)[kk].data(), (*streams)[kk].size(), static_cast<int>(B(rec, e + 4)), want));
    }
    return out;
}

ProductResult make_products(const ProductInputs& in) {
    Ctx c(in);
    ProductResult R;
    // ---- PS3 blobs ----
    for (auto& r : in.ps3->res) {
        if (!r.blobs) continue;
        for (size_t j = 0; j < r.blobs->size(); ++j) {
            BlobKey k{r.key, static_cast<int>(j)};
            const Blob& b = (*r.blobs)[j];
            c.blob[k] = &b.data;
            c.tag[k] = b.tag;
            c.nblobs[k] = r.blobs->size();
            const Bytes& bl = b.data;
            if (bl.size() >= 0x28) {
                uint32_t cls = B(bl, 0x20) >> 24;
                if (cls == 0x30 || cls == 0x50) {
                    auto id = blob_id(r.key.res, bl, true);
                    if (id) {
                        c.comp_s3[{*id, b.tag}].push_back(&bl);
                        if (in.twin->count(k)) c.comp_tw[{*id, b.tag}].push_back(&bl);
                        c.comp[*id].push_back({b.tag, &bl});
                    }
                }
            }
            if (bl.size() >= 0xa8 && (B(bl, 0x20) >> 24) == 0x20 && B(bl, 0x2c) == 5)
                for (uint32_t kk = 0; kk < B(bl, 0x54); ++kk)
                    if (0xa4 + 20 * kk + 4 <= bl.size()) c.sub5_kids.insert(B(bl, 0xa4 + 20 * kk));
        }
    }
    // ---- streamed forges ----
    auto rpath = [&](const std::string& fn) { return (fs::path(in.retail->dir()) / fn).string(); };
    c.rs["Common"] = std::make_unique<LazyStreamed>(rpath("DataPC_StreamedSounds.forge"));
    for (int i = 0; i < 5; ++i) c.rs[kLangs[i]] = std::make_unique<LazyStreamed>(rpath(std::string("DataPC_StreamedSounds") + kCaps[i] + ".forge"));
    auto lower = [](std::string s) { for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); return s; };
    // streamed forge file name: dataps3_streamedsounds<lang>[_dlc].forge (PS3) / Data360_StreamedSounds<Lang>[_dlc].forge (Xbox 360)
    auto sname = [&](const std::string& cap, const char* suffix) {
        return in.x360 ? "Data360_StreamedSounds" + cap + suffix : "dataps3_streamedsounds" + lower(cap) + suffix;
    };
    c.ds["Common"] = std::make_unique<LazyStreamed>((fs::path(in.ps3_dlc_dir) / sname("", "_dlc.forge")).string());
    for (int i = 0; i < 5; ++i)
        c.ds[kLangs[i]] = std::make_unique<LazyStreamed>((fs::path(in.ps3_dlc_dir) / sname(kCaps[i], "_dlc.forge")).string());
    if (in.ps3_base_dir) {
        auto bp = [&](const std::string& fn) { return (fs::path(*in.ps3_base_dir) / fn).string(); };
        c.bs["Common"] = std::make_unique<LazyStreamed>(bp(sname("", ".forge")));
        for (int i = 0; i < 5; ++i) c.bs[kLangs[i]] = std::make_unique<LazyStreamed>(bp(sname(kCaps[i], ".forge")));
    }
    for (const char* L : {"Common", "English", "French", "Spanish", "German", "Italian"}) {
        c.st.push_back({L, c.ds[L].get()});
        if (c.bs.count(L)) c.st.push_back({L, c.bs[L].get()});
    }
    // ---- retail: RETLOOP inputs, bootstrap companions ----
    int dp = in.retail->forge_index("DataPC.forge");
    for (const RRes& r : in.retail->sb)
        if (r.forge == dp && r.bundle == "Game Bootstrap" && r.name.rfind("BAO_0x", 0) == 0)
            for (auto& b : r.blobs)
                if (b.companion) if (auto id = hex_after_0x(r.name.substr(6))) c.boot_comps.insert(*id);

    // ================================= s3 =================================
    const auto& twin = *in.twin;
    for (auto& r : in.ps3->res) {
        if (!r.blobs) continue;
        for (size_t j = 0; j < r.blobs->size(); ++j) {
            const Blob& b = (*r.blobs)[j];
            const Bytes& bl = b.data;
            if (bl.size() < 0xa4 || (B(bl, 0x20) >> 24) != 0x20 || B(bl, 0x2c) != 1) continue;
            BlobKey k{r.key, static_cast<int>(j)};
            AudioRec a;
            a.key = k;
            auto tw = twin.find(k);
            a.verdict = tw != twin.end() ? "TWIN" : "NEW";
            a.lang = langtag(b.tag);
            if (r.blobs->size() == 1) a.lang.reset();
            a.cid = B(bl, 0x44);
            uint32_t f58 = B(bl, 0x58), f54 = B(bl, 0x54);
            int64_t tag = b.tag;
            auto has_comp = [&](uint32_t id, std::initializer_list<int64_t> ts) {
                for (int64_t t : ts) if (auto it = c.comp_s3.find({id, t}); it != c.comp_s3.end() && !it->second.empty()) return true;
                return false;
            };
            // Xbox 360 DLCs also carry in-memory data for sounds whose PC copy is retail's own; for those only a
            // companion that IS retail's counts, exactly as in the PS3 files (where the other data is simply absent)
            auto has_comp_tw = [&](uint32_t id, std::initializer_list<int64_t> ts) {
                const auto& m = in.x360 ? c.comp_tw : c.comp_s3;
                for (int64_t t : ts) if (auto it = m.find({id, t}); it != m.end() && !it->second.empty()) return true;
                return false;
            };
            std::string s;
            if (tw != twin.end()) {
                const Bytes& t = tw->second;
                uint32_t pf58 = L(t, 0x58), pf54 = L(t, 0x54), pc = L(t, 0x44);
                if (pf58 == 0) {
                    bool ok = a.lang ? has_comp_tw(pc, {tag, 0}) : has_comp_tw(pc, {tag, 0, 1});
                    s = std::string("TWIN_MEM_") + (ok ? "COMP" : "NOCOMP");
                } else {
                    std::string prim = a.lang ? *a.lang : "Common";
                    bool hit = in_rs(c, prim, pc) || in_rs(c, "Common", pc);
                    s = std::string("TWIN_STR_") + (hit ? "RETAIL" : "NOENTRY") + (pf54 ? "_PRE" : "");
                    if (pf54 && !has_comp_tw(pc, {tag, 0})) s += "_NOPRECOMP";
                }
            } else {
                if (f58 == 0) {
                    bool ok = a.lang ? has_comp(a.cid, {tag, 0}) : has_comp(a.cid, {tag, 0, 1});
                    s = std::string("NEW_MEM_") + (ok ? "COMP" : "NOCOMP");
                } else {
                    std::string src = a.lang ? *a.lang : "Common";
                    bool hit = in_ds(c, src, a.cid) || in_ds(c, "Common", a.cid);
                    bool coll = in_rs(c, "Common", a.cid) || (a.lang && in_rs(c, *a.lang, a.cid));
                    s = std::string("NEW_STR_") + (hit ? "SRC" : "NOSRC") + (f54 ? "_PRE" : "") + (coll ? "_RETAILCOLLIDE" : "");
                }
            }
            a.status = s;
            R.recs.push_back(std::move(a));
        }
    }
    // ---- RETLOOP: first retail looped audio record naming each DLC loop companion ----
    std::set<uint32_t> loop_cids;
    for (auto& a : R.recs)
        if (a.verdict != "TWIN" || a.status == "TWIN_STR_NOENTRY" || a.status == "TWIN_STR_NOENTRY_PRE")
            if (B(*c.blob.at(a.key), 0x84) != 0) loop_cids.insert(a.cid);
    for (const RRes& r : in.retail->sb) {
        for (auto& b : r.blobs) {
            if (b.companion || b.data.size() < 0xa8) continue;
            const Bytes& bl = b.data;
            if ((L(bl, 0x20) >> 24) != 0x20 || L(bl, 0x2c) != 1 || L(bl, 0x84) == 0) continue;
            uint32_t cid = L(bl, 0x44);
            if (!loop_cids.count(cid) || c.retloop_rec.count(cid)) continue;
            c.retloop_rec[cid] = bl;
        }
    }
    for (auto& [cid, rec] : c.retloop_rec) c.retloop_resident[cid] = c.boot_comps.count(cid) != 0;

    // ================================= s4 =================================
    std::vector<size_t> work;
    for (size_t i = 0; i < R.recs.size(); ++i) {
        auto& a = R.recs[i];
        if (a.verdict != "TWIN" || a.status == "TWIN_STR_NOENTRY" || a.status == "TWIN_STR_NOENTRY_PRE") work.push_back(i);
    }
    std::vector<std::optional<Product>> prods(work.size());
    parallel_for(work.size(), in.threads, [&](size_t wi) {
        const AudioRec& a = R.recs[work[wi]];
        const BlobKey& k = a.key;
        const Bytes& b = *c.blob.at(k);
        const auto& lang = a.lang;
        uint32_t cid = a.cid;
        bool loop = B(b, 0x84) != 0;
        Product p;
        // retail collision: the engine finds retail's entry first
        std::optional<Bytes> hit;
        std::vector<std::string> order;
        if (lang) order.push_back(*lang);
        order.push_back("Common");
        for (auto& L2 : order) {
            auto& fo = c.rs.at(L2);
            auto it = fo->by_id.find(cid);
            if (it == fo->by_id.end()) continue;
            hit = from_marker(fo->payload(it->second.second));
            break;
        }
        if (hit && a.verdict != "TWIN") {
            Bytes data(hit->begin() + std::min<size_t>(0x28, hit->size()), hit->end());
            if (data.size() >= 4 && std::memcmp(data.data(), "OggS", 4) == 0) {
                auto info = audio::ogg_info(data.data(), data.size());
                p.kind = "rog";
                p.rec = pc_record(b, CODEC_OGG, info->channels, info->rate, info->frames, data.size(), true);
            } else {
                std::vector<int64_t> want = lang ? std::vector<int64_t>{tagof(*lang), 0} : std::vector<int64_t>{0, 1};
                // RET.get(cid): retail blobs with that id, class 0x30 (LE), tag in want -> first
                std::optional<std::pair<size_t, int>> pre;
                if (auto bi = in.retail->by_blob_id.find(cid); bi != in.retail->by_blob_id.end()) {
                    for (size_t si : bi->second) {
                        const RRes& r = in.retail->sb[si];
                        for (size_t bj = 0; bj < r.blobs.size() && !pre; ++bj) {
                            const RBlob& rb = r.blobs[bj];
                            if (rb.id != cid || !rb.cls || *rb.cls != 0x30) continue;
                            if (std::find(want.begin(), want.end(), rb.tag) == want.end()) continue;
                            pre = std::make_pair(si, static_cast<int>(bj));
                        }
                        if (pre) break;
                    }
                }
                bool done = false;
                if (pre) {
                    Bytes pb = in.retail->fetch({{pre->first, pre->second}}).front();
                    Bytes cat(pb.begin() + 0x28, pb.end());
                    cat.insert(cat.end(), data.begin(), data.end());
                    if (cat.size() >= 4 && std::memcmp(cat.data(), "OggS", 4) == 0) {
                        size_t K = pb.size() - 0x28;
                        auto info = audio::ogg_info(cat.data(), cat.size());
                        Bytes rec = pc_record(b, CODEC_OGG, info->channels, info->rate, info->frames, K + data.size(), true);
                        PL(rec, 0x54, 1);
                        PL(rec, 0x9c, static_cast<uint32_t>(K));
                        p.kind = "rogpre";
                        p.rec = rec;
                        p.add_retail_comp = cid;
                        done = true;
                    }
                }
                if (!done) p.kind = "rog_nonogg";
            }
            prods[wi] = std::move(p);
            return;
        }
        auto [comp, how] = locate(c, b, lang);
        if (!comp) {
            if (a.verdict == "TWIN") {
                p.kind = "none_twin";
            } else {
                double secs = B(b, 0x7c) / static_cast<double>(B(b, 0x74) ? B(b, 0x74) : 48000);
                Bytes ogg = silent_ogg(std::min(secs, 30.0), serial_for(k, "silent"));
                auto info = audio::ogg_info(ogg.data(), ogg.size());
                p.kind = "silent";
                p.rec = pc_record(b, CODEC_OGG, info->channels, info->rate, info->frames, ogg.size(), true);
                p.entry = std::make_tuple(lang ? *lang : std::string("Common"), cid, companion(b, 0x50, ogg));
            }
            prods[wi] = std::move(p);
            return;
        }
        auto d = decode(b, *comp, how);
        if (!d) {
            p.kind = "decode_fail";
            p.how = how;
            prods[wi] = std::move(p);
            return;
        }
        p.how = how;
        if (c.sub5_kids.count(B(b, 0x28)) && !loop) {
            Ogg o = encode_ogg(*d, serial_for(k, "str"));
            p.kind = "str";
            p.rec = pc_record(b, CODEC_OGG, o.ch, o.rate, o.ns, o.ogg.size(), true);
            p.entry = std::make_tuple(lang ? *lang : std::string("Common"), cid, companion(b, 0x50, o.ogg));
            p.sub5child = true;
        } else if (loop && c.retloop_rec.count(cid)) {
            const Bytes& rr = c.retloop_rec.at(cid);
            Bytes rec = pc_record(b, CODEC_PCM, 1, 32000, 0, 0, false, true);
            for (size_t o : {0x30, 0x50, 0x54, 0x58, 0x6c, 0x74, 0x78, 0x7c, 0x80, 0x84, 0x88, 0x8c, 0x9c})
                std::copy(rr.begin() + o, rr.begin() + o + 4, rec.begin() + o);
            p.kind = "retloop";
            p.rec = rec;
            if (!c.retloop_resident.at(cid) && L(rr, 0x58) == 0) p.add_retail_comp = cid;
        } else if (loop && how == "stream") {
            int rate2;
            auto pcm2 = audio::to_pcm16_32k(d->pcm, d->ch, d->rate, 32000, &rate2);
            size_t ns = pcm2.size() / d->ch;
            Bytes raw(reinterpret_cast<const uint8_t*>(pcm2.data()), reinterpret_cast<const uint8_t*>(pcm2.data()) + pcm2.size() * 2);
            p.kind = "memnew";
            p.rec = pc_record(b, CODEC_PCM, d->ch, rate2, ns, raw.size(), false, loop);
            p.newcomp = std::make_pair(cid, companion(b, 0x30, raw));
        } else if ((how == "inb" || how == "prefetch+stream") && a.verdict != "TWIN" || loop) {
            int rate2;
            auto pcm2 = audio::to_pcm16_32k(d->pcm, d->ch, d->rate, 32000, &rate2);
            size_t ns = pcm2.size() / d->ch;
            Bytes raw(reinterpret_cast<const uint8_t*>(pcm2.data()), reinterpret_cast<const uint8_t*>(pcm2.data()) + pcm2.size() * 2);
            p.kind = "mem";
            p.rec = pc_record(b, CODEC_PCM, d->ch, rate2, ns, raw.size(), false, loop);
            p.comp = std::make_pair(cid, companion(b, 0x30, raw));
        } else {
            Ogg o = encode_ogg(*d, serial_for(k, "str"));
            p.kind = "str";
            p.rec = pc_record(b, CODEC_OGG, o.ch, o.rate, o.ns, o.ogg.size(), true);
            p.entry = std::make_tuple(lang ? *lang : std::string("Common"), cid, companion(b, 0x50, o.ogg));
        }
        prods[wi] = std::move(p);
    });
    for (size_t wi = 0; wi < work.size(); ++wi) {
        R.stats[prods[wi]->kind]++;
        R.products.push_back({R.recs[work[wi]].key, std::move(*prods[wi])});
    }

    // ================================= s4b =================================
    static const size_t AUDIO_F[] = {0x30, 0x50, 0x54, 0x58, 0x6c, 0x74, 0x78, 0x7c, 0x80, 0x84, 0x88, 0x8c, 0x9c};
    auto fields_eq = [](const Bytes& a, const Bytes& b) {
        for (size_t o : AUDIO_F) if (L(a, o) != L(b, o)) return false;
        return true;
    };
    std::map<std::pair<uint32_t, int>, Bytes> ref;
    std::set<BlobKey> have_prod;
    for (auto& [k, p] : R.products) have_prod.insert(k);
    for (auto& a : R.recs) {
        if (a.verdict != "TWIN" || have_prod.count(a.key)) continue;
        const Bytes& tw = twin.at(a.key);
        int tag = a.lang ? tagof(*a.lang) : 0;
        ref.emplace(std::make_pair(L(tw, 0x44), tag), tw);
    }
    for (const RRes& r : in.retail->sb) {
        if (r.forge != dp || r.bundle != "Game Bootstrap") continue;
        for (auto& b : r.blobs) {
            if (b.companion || b.data.size() < 0xa8) continue;
            const Bytes& bl = b.data;
            if ((L(bl, 0x20) >> 24) != 0x20 || L(bl, 0x2c) != 1 || !c.boot_comps.count(L(bl, 0x44))) continue;
            int t = r.blobs.size() > 1 ? static_cast<int>(b.tag) : 0;
            ref.emplace(std::make_pair(L(bl, 0x44), t), bl);
        }
    }
    std::map<BlobKey, const AudioRec*> recmap;
    for (auto& a : R.recs) recmap[a.key] = &a;
    for (auto& [k, p] : R.products) {
        if (!p.rec) continue;
        const AudioRec& a = *recmap.at(k);
        int tag = a.lang ? tagof(*a.lang) : 0;
        auto it = ref.find({a.cid, tag});
        if (it == ref.end()) it = ref.find({a.cid, 0});
        if (it == ref.end()) continue;
        const Bytes& rr = it->second;
        if (fields_eq(*p.rec, rr)) { R.stats["already_same"]++; continue; }
        Bytes rec = *p.rec;
        for (size_t o : AUDIO_F) std::copy(rr.begin() + o, rr.begin() + o + 4, rec.begin() + o);
        Product q;
        q.kind = "unified";
        q.rec = rec;
        if (!c.boot_comps.count(a.cid) && (L(rr, 0x58) == 0 || L(rr, 0x54) == 1)) q.add_retail_comp = a.cid;
        R.stats["unified_from_" + p.kind]++;
        p = std::move(q);
    }

    // ================================= s6 =================================
    {
        // ents: DLC streamed forges in order Common, Eng, Fre, Spa, Ger, Ita; first wins
        std::map<uint32_t, std::pair<const LazyStreamed*, size_t>> ents;
        for (const char* L2 : {"Common", "English", "French", "Spanish", "German", "Italian"})
            for (auto& [id, pe] : c.ds.at(L2)->by_id) ents.emplace(id, std::make_pair(c.ds.at(L2).get(), pe.second));
        std::set<uint32_t> done;
        for (auto& r : in.ps3->res) {
            if (!r.blobs) continue;
            for (size_t j = 0; j < r.blobs->size(); ++j) {
                const Bytes& rec = (*r.blobs)[j].data;
                if (rec.size() < 0x30 || (B(rec, 0x20) >> 24) != 0x20 || B(rec, 0x2c) != 6) continue;
                BlobKey k{r.key, static_cast<int>(j)};
                if (twin.count(k)) continue;
                uint32_t i = B(rec, 0x28);
                if (done.count(i) || !ents.count(i)) continue;
                auto [fo, ei] = ents.at(i);
                Bytes cont = from_marker(fo->payload(ei));
                if (cont.size() < 0x2c || B(cont, 0x28) != 0x00100009) continue;
                Bytes q(cont.begin() + 0x28, cont.end());
                uint32_t Lc = B(q, 8), nb = B(q, 12);
                auto streams = layered_split_be(q);
                if (!streams) { R.stats["LAYER_SPLIT_FAIL"]++; continue; }
                uint32_t want = B(rec, 0xa4 + 16);
                std::vector<Bytes> oggs;
                int rate = 0, per = 0;
                bool ok = true;
                for (uint32_t kk = 0; kk < Lc; ++kk) {
                    size_t e = 0xa4 + 40 * size_t(kk);
                    uint32_t lrate = B(rec, e + 0), lch = B(rec, e + 4), lcodec = B(rec, e + 8), lns = B(rec, e + 0x10);
                    if ((lcodec != 3 && lcodec != 5) || lns != want) { ok = false; break; }
                    std::vector<int16_t> pcm;
                    if (lcodec == 5) {   // Xbox 360: each layer is a raw XMA1 stream
                        auto d = audio::vgmstream_decode_xma1_stream((*streams)[kk], static_cast<int>(lch), static_cast<int>(lrate), lns);
                        if (!d || d->ch != static_cast<int>(lch)) { ok = false; break; }
                        pcm = std::move(d->pcm);
                    } else {
                        pcm = audio::ubi_ima_decode((*streams)[kk].data(), (*streams)[kk].size(), static_cast<int>(lch), lns);
                    }
                    std::vector<float> x(pcm.size());
                    for (size_t z = 0; z < pcm.size(); ++z) x[z] = static_cast<float>(pcm[z]) / 32768.0f;
                    oggs.push_back(audio::vorbis_encode(x, static_cast<int>(lch), static_cast<int>(lrate), serial_for(k, ("layer" + std::to_string(kk)).c_str()), 65536));
                    rate = static_cast<int>(lrate);
                    per = static_cast<int>(lch);
                }
                if (!ok) { R.stats["LAYER_UNSUPPORTED"]++; continue; }
                (void)per;
                size_t setup = 0;
                for (auto& o : oggs) setup = std::max(setup, (header_pages(o) + 511) / 512 * 512);
                Bytes container = layered_build(oggs, nb, setup);
                // pc_layer_record
                Bytes t(rec);
                std::reverse(t.begin() + 4, t.begin() + 8);
                for (size_t w = 0x20; w + 3 < t.size(); w += 4) std::reverse(t.begin() + w, t.begin() + w + 4);
                Bytes pr(t.begin(), t.begin() + 0xA4);
                pr.insert(pr.end(), {0, 0, 0, 0});
                pr.insert(pr.end(), t.begin() + 0xA4, t.end());
                for (uint32_t kk = 0; kk < Lc; ++kk) {
                    size_t d = 0xA8 + 40 * size_t(kk);
                    PL(pr, d + 8, 4);
                    PL(pr, d + 20, static_cast<uint32_t>(oggs[kk].size()));
                }
                PL(pr, 0x6c, static_cast<uint32_t>(container.size()));
                uint64_t usable = 0;
                for (uint32_t kk = 0; kk < Lc; ++kk) usable += L(container, 0x1c + 4 * kk);
                double v = static_cast<double>(usable) / (static_cast<double>(want) / static_cast<double>(rate));
                std::fesetround(FE_TONEAREST);
                PL(pr, 0x68, static_cast<uint32_t>(static_cast<int64_t>(std::nearbyint(v))));   // Python round(): half to even
                Bytes comp(0x28, 0);
                std::copy(cont.begin(), cont.begin() + 4, comp.begin());
                PL(comp, 4, 0x28);
                std::copy(cont.begin() + 8, cont.begin() + 0x18, comp.begin() + 8);
                PL(comp, 0x20, 0x50u << 24);
                PL(comp, 0x24, 2);
                comp.insert(comp.end(), container.begin(), container.end());
                R.layers.push_back({i, {pr, comp}});
                done.insert(i);
                R.stats["layer_built"]++;
            }
        }
    }
    return R;
}

}  // namespace pop::sb
