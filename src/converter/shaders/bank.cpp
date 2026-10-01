#include "shaders/bank.hpp"
#include "core/bundle.hpp"
#include "core/codecs.hpp"
#include "shaders/lzss_opt.hpp"
#include <cstring>
#include <stdexcept>
#include <atomic>
#include <thread>

namespace pop::shaders {

// ---------------------------------------------------------------------------------------------
// container
Bytes container_decompress(const Bytes& f) {
    if (f.size() >= 4 && (std::memcmp(f.data(), "SDB2", 4) == 0 || std::memcmp(f.data(), "2BDS", 4) == 0)) return f;
    if (f.size() < 20 || f[0] != 0xF5) throw std::runtime_error("shader bank: no 0xF5 marker");
    const uint32_t total = rd32(f, 1);
    if (rd64(f, 5) != kSectionMagic || f[15] != 2) throw std::runtime_error("shader bank: bad section header");
    Bytes out;
    out.reserve(total);
    size_t ip = 20;
    while (ip < f.size() && out.size() < total) {
        const uint8_t flag = f[ip];
        if (flag == 1) {
            const uint32_t cs = rd32(f, ip + 1), us = rd32(f, ip + 5);
            size_t used = 0;
            Bytes blk = lzss_decode(f.data(), f.size(), ip + 13, &used);
            if (blk.size() != us || used != cs) throw std::runtime_error("shader bank: block size mismatch");
            out.insert(out.end(), blk.begin(), blk.end());
            ip += 13 + cs;
        } else {
            const uint32_t sz = rd32(f, ip + 1);
            out.insert(out.end(), f.begin() + ip + 5, f.begin() + ip + 5 + sz);
            ip += 5 + sz;
        }
    }
    if (out.size() != total) throw std::runtime_error("shader bank: decompressed size mismatch");
    return out;
}

Bytes container_compress(const Bytes& d) {
    // blocks are independent: compress them in parallel
    const size_t nblk = (d.size() + 0x7FFF) / 0x8000;
    std::vector<Bytes> z(nblk);
    std::atomic<size_t> next{0};
    auto work = [&]() {
        for (size_t b; (b = next++) < nblk;) {
            const size_t pos = b * 0x8000, len = std::min<size_t>(0x8000, d.size() - pos);
            z[b] = lzss_encode_opt(d.data() + pos, len);
        }
    };
    std::vector<std::thread> th;
    const unsigned nt = std::max(1u, std::thread::hardware_concurrency());
    for (unsigned t = 0; t < nt; ++t) th.emplace_back(work);
    for (auto& t : th) t.join();
    Bytes r;
    r.push_back(0xF5);
    put32(r, static_cast<uint32_t>(d.size()));
    put64(r, kSectionMagic);
    put16(r, 1);
    r.push_back(2);
    put32(r, 0x8000);
    for (size_t b = 0; b < nblk; ++b) {
        const size_t pos = b * 0x8000, len = std::min<size_t>(0x8000, d.size() - pos);
        if (z[b].size() < len) {
            r.push_back(1);
            put32(r, static_cast<uint32_t>(z[b].size()));
            put32(r, static_cast<uint32_t>(len));
            put32(r, block_checksum(z[b].data(), z[b].size()));
            r.insert(r.end(), z[b].begin(), z[b].end());
        } else {
            r.push_back(0);
            put32(r, static_cast<uint32_t>(len));
            r.insert(r.end(), d.begin() + pos, d.begin() + pos + len);
        }
    }
    // never write a file that does not decode back to exactly the input
    if (container_decompress(r) != d) throw std::runtime_error("shader bank: compressed container does not round-trip");
    return r;
}

std::vector<uint64_t> bank_keys(const Bytes& d) {
    const bool be = std::memcmp(d.data(), "2BDS", 4) == 0;
    const uint32_t n = rd32(d, 12, be), tbl = rd32(d, 20, be);
    std::vector<uint64_t> k(n);
    for (uint32_t i = 0; i < n; ++i) k[i] = rd64(d, tbl + 28 * i + 4, be);
    return k;
}

// ---------------------------------------------------------------------------------------------
// records
Bytes Record::vs() const {
    const uint32_t v = rd32(blob, 8);
    return Bytes(blob.begin() + 48, blob.begin() + 48 + v);
}
Bytes Record::ps() const {
    const uint32_t v = rd32(blob, 8), p = rd32(blob, 12);
    return Bytes(blob.begin() + 48 + v, blob.begin() + 48 + v + p);
}
uint64_t Record::f16() const { return rd64(blob, 16); }
uint64_t Record::f24() const { return rd64(blob, 24); }

static std::string cstr(const Bytes& b, size_t& p) {
    size_t e = p;
    while (e < b.size() && b[e]) ++e;
    std::string s(reinterpret_cast<const char*>(b.data() + p), e - p);
    p = e + 1;
    return s;
}

Tables Record::tables() const {
    const Bytes& b = blob;
    const uint8_t nPairs = b[2], nS = b[3], nA = b[4], nB = b[5];
    size_t p = 48 + rd32(b, 8) + rd32(b, 12);
    Tables t;
    for (int i = 0; i < nPairs; ++i, p += 8) t.pairs.push_back({rd32(b, p), rd32(b, p + 4)});
    auto params = [&](std::vector<SamplerEntry>& out, int n) {
        for (int i = 0; i < n; ++i) {
            SamplerEntry e;
            e.sampler = cstr(b, p);
            e.texture = cstr(b, p);
            e.a = rd32(b, p); e.slot = rd32(b, p + 4); e.bits = rd32(b, p + 8);
            const uint32_t k = rd32(b, p + 12);
            p += 16;
            for (uint32_t j = 0; j < k; ++j) {
                std::string kn = cstr(b, p);
                e.kv.push_back({kn, rd32(b, p)});
                p += 4;
            }
            out.push_back(std::move(e));
        }
    };
    params(t.A, nA);
    params(t.B, nB);
    for (int i = 0; i < nS; ++i) t.strings.push_back(cstr(b, p));
    if (p != b.size()) throw std::runtime_error("shader record: table parse did not land on the blob end");
    return t;
}

Bytes build_blob(const Bytes& vs, const Bytes& ps, uint64_t f16, uint64_t f24, uint32_t x3,
                 uint32_t psInstr, const Tables& t) {
    Bytes r;
    put16(r, 0xBEEF);
    r.push_back(static_cast<uint8_t>(t.pairs.size()));
    r.push_back(static_cast<uint8_t>(t.strings.size()));
    r.push_back(static_cast<uint8_t>(t.A.size()));
    r.push_back(static_cast<uint8_t>(t.B.size()));
    put16(r, 0);
    put32(r, static_cast<uint32_t>(vs.size()));
    put32(r, static_cast<uint32_t>(ps.size()));
    put64(r, f16);
    put64(r, f24);
    put32(r, x3);
    put32(r, psInstr);
    put32(r, 0);
    put32(r, 0);
    r.insert(r.end(), vs.begin(), vs.end());
    r.insert(r.end(), ps.begin(), ps.end());
    for (auto& pr : t.pairs) { put32(r, pr.first); put32(r, pr.second); }
    auto str = [&](const std::string& s) { r.insert(r.end(), s.begin(), s.end()); r.push_back(0); };
    for (const auto* lst : {&t.A, &t.B})
        for (const auto& e : *lst) {
            str(e.sampler); str(e.texture);
            put32(r, e.a); put32(r, e.slot); put32(r, e.bits); put32(r, static_cast<uint32_t>(e.kv.size()));
            for (auto& [k, v] : e.kv) { str(k); put32(r, v); }
        }
    for (auto& s : t.strings) str(s);
    return r;
}

// ---------------------------------------------------------------------------------------------
// bank
std::string Source::basename() const {
    std::string s(reinterpret_cast<const char*>(name), strnlen(reinterpret_cast<const char*>(name), 64));
    size_t k = s.find_last_of("/\\");
    return k == std::string::npos ? s : s.substr(k + 1);
}

Bank parse_bank(const Bytes& d) {
    if (d.size() < 24 || std::memcmp(d.data(), "SDB2", 4) != 0) throw std::runtime_error("not a PC (SDB2) shader bank");
    Bank b;
    b.version = rd32(d, 4);
    const uint32_t nsrc = rd32(d, 8), nperm = rd32(d, 12);
    b.h16 = rd32(d, 16);
    const uint32_t tbl = rd32(d, 20);
    size_t p = 24;
    for (uint32_t i = 0; i < nsrc; ++i) {
        Source s;
        std::memcpy(s.name, d.data() + p, 64);
        s.hash = rd32(d, p + 64);
        const uint32_t tl = rd32(d, p + 68);
        s.flag = rd32(d, p + 72);
        s.pad = rd32(d, p + 76);
        s.text.assign(d.begin() + p + 80, d.begin() + p + 80 + tl);
        p += 80 + tl;
        b.sources.push_back(std::move(s));
    }
    if (p != tbl) throw std::runtime_error("shader bank: source region does not end at the table");
    b.blob_base = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < nperm; ++i) {
        const size_t q = tbl + 28 * i;
        Record r;
        r.type = rd32(d, q);
        r.key = rd64(d, q + 4);
        r.flags = rd64(d, q + 12);
        const uint32_t off = rd32(d, q + 20), size = rd32(d, q + 24);
        r.blob.assign(d.begin() + off, d.begin() + off + size);
        b.blob_base = std::min(b.blob_base, off);
        b.records.push_back(std::move(r));
    }
    return b;
}

Bytes write_bank(const Bank& b) {
    Bytes src;
    for (const auto& s : b.sources) {
        src.insert(src.end(), s.name, s.name + 64);
        put32(src, s.hash); put32(src, static_cast<uint32_t>(s.text.size())); put32(src, s.flag); put32(src, s.pad);
        src.insert(src.end(), s.text.begin(), s.text.end());
    }
    const uint32_t tbl = static_cast<uint32_t>(24 + src.size());
    const uint32_t n = static_cast<uint32_t>(b.records.size());
    // the blob area starts at a fixed offset; the table grows into the zero reserve in front of it
    const uint32_t base = std::max<uint32_t>(tbl + 28 * n, b.blob_base);
    Bytes r;
    r.insert(r.end(), {'S', 'D', 'B', '2'});
    put32(r, b.version); put32(r, static_cast<uint32_t>(b.sources.size())); put32(r, n); put32(r, b.h16); put32(r, tbl);
    r.insert(r.end(), src.begin(), src.end());
    uint32_t off = base;
    for (const auto& rec : b.records) {
        put32(r, rec.type); put64(r, rec.key); put64(r, rec.flags);
        put32(r, off); put32(r, static_cast<uint32_t>(rec.blob.size()));
        off += static_cast<uint32_t>(rec.blob.size());
    }
    r.resize(base, 0);
    for (const auto& rec : b.records) r.insert(r.end(), rec.blob.begin(), rec.blob.end());
    return r;
}

}  // namespace pop::shaders
