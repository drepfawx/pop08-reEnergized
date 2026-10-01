#include "core/bundle.hpp"

#include <algorithm>

#include "core/codecs.hpp"

namespace pop {

Section decompress_section(const uint8_t* raw, size_t len, size_t off, bool be) {
    if (off + 17 > len) throw FormatError("section truncated");
    if (rd<uint64_t>(raw, len, off, be) != kSectionMagic) throw FormatError("bad section magic (endianness wrong?)");
    Section s;
    s.ver = rd<uint16_t>(raw, len, off + 8, be);
    s.comptype = raw[off + 10];
    uint16_t cnt = rd<uint16_t>(raw, len, off + 15, be);
    if (cnt == 0 || cnt > 60000) throw FormatError("bogus block count");
    size_t p = off + 17;
    std::vector<std::pair<uint16_t, uint16_t>> blocks(cnt);
    for (size_t k = 0; k < cnt; ++k) {
        uint16_t us = rd<uint16_t>(raw, len, p + k * 4, be), cs = rd<uint16_t>(raw, len, p + k * 4 + 2, be);
        if (!(us > 0 && us <= 0x8000 && cs > 0 && cs <= us)) throw FormatError("bogus block sizes");
        blocks[k] = {us, cs};
    }
    using Dec = Bytes (*)(const uint8_t*, size_t, size_t, size_t*);
    Dec dec;
    switch (s.comptype) {
    case 0: case 1: dec = lzo1x_decode; break;
    case 2: dec = lzss_decode; break;
    case 5: dec = lzo1c_decode; break;
    default: throw FormatError("unsupported compression type " + std::to_string(s.comptype));
    }
    size_t cur = p + cnt * size_t{4};
    for (auto [us, cs] : blocks) {
        cur += 4;
        if (cur + cs > len) throw FormatError("block runs past end");
        if (cs == us) {
            s.data.insert(s.data.end(), raw + cur, raw + cur + cs);
        } else {
            Bytes d = dec(raw, len, cur, nullptr);
            if (d.size() != us) throw FormatError("block decode size mismatch");
            s.data.insert(s.data.end(), d.begin(), d.end());
        }
        cur += cs;
    }
    s.end = cur;
    return s;
}

std::vector<ResEntry> parse_resource_table(const Bytes& t, bool be, std::string* layout) {
    std::vector<ResEntry> out;
    auto grab = [&](size_t base, size_t stride, size_t n) {
        for (size_t k = 0; k < n; ++k)
            out.push_back({rd<uint32_t>(t.data(), t.size(), base + k * stride, be),
                           rd<uint32_t>(t.data(), t.size(), base + k * stride + 4, be)});
    };
    if (t.size() >= 2) {
        size_t n = rd<uint16_t>(t.data(), t.size(), 0, be);
        if (n && 2 + n * 8 == t.size()) { grab(2, 8, n); if (layout) *layout = "pop2008"; return out; }
    }
    if (t.size() >= 4) {
        size_t n = rd<uint16_t>(t.data(), t.size(), 2, be);
        if (n && 4 + n * 10 == t.size()) { grab(4, 10, n); if (layout) *layout = "forgottensands"; return out; }
    }
    size_t n = t.size() >= 2 ? rd<uint16_t>(t.data(), t.size(), 0, be) : 0;
    if (2 + n * 8 > t.size()) throw FormatError("resource table count overflows (no known layout fits)");
    grab(2, 8, n);
    if (layout) *layout = "pop2008?";
    return out;
}

Bundle parse_bundle(const Bytes& raw, bool be) {
    if (raw.size() < 8 || std::memcmp(raw.data(), "FILEDATA", 8) != 0) throw FormatError("no FILEDATA magic");
    Bundle b;
    for (size_t i = 8; i < 8 + 0x100 && i < raw.size() && raw[i]; ++i) b.name.push_back(static_cast<char>(raw[i]));
    b.payload_size = rd<uint32_t>(raw.data(), raw.size(), kScalarHeaderOff + 4, be);
    b.table = decompress_section(raw.data(), raw.size(), kSection1Off, be);
    b.entries = parse_resource_table(b.table.data, be, &b.table_layout);
    b.body = decompress_section(raw.data(), raw.size(), b.table.end, be);
    uint64_t sum = 0;
    for (auto& e : b.entries) sum += e.size;
    b.size_matches = sum == b.body.data.size();
    return b;
}

// lzss_encode.repack_lzss(b'', content), blk = 0x8000.
static Bytes repack_lzss(const uint8_t* c, size_t n) {
    constexpr size_t blk = 0x8000;
    std::vector<std::pair<size_t, size_t>> chunks;           // (pos, len)
    if (n == 0) {
        chunks.push_back({0, 0});
    } else {
        size_t pos = 0;
        while (pos < n) {
            size_t end = std::min(pos + blk, n);
            bool uniform = true;
            for (size_t i = pos + 1; i < end && uniform; ++i) uniform = c[i] == c[pos];
            if (!uniform) {
                int tries = 0;
                while (block_checksum(c + pos, end - pos) == 0 && end > pos + 1 && tries < 64) { --end; ++tries; }
            }
            chunks.push_back({pos, end - pos});
            pos = end;
        }
    }
    struct Blk { size_t us; Bytes stored; };
    std::vector<Blk> out;
    out.reserve(chunks.size());
    for (auto [pos, len] : chunks) {
        if (len && block_checksum(c + pos, len) == 0) {
            Bytes z = lzss_encode(c + pos, len);
            if (block_checksum(z.data(), z.size()) != 0 && z.size() < len) { out.push_back({len, std::move(z)}); continue; }
        }
        out.push_back({len, Bytes(c + pos, c + pos + len)});
    }
    Bytes r;
    put16(r, static_cast<uint16_t>(out.size()));
    for (auto& b : out) { put16(r, static_cast<uint16_t>(b.us)); put16(r, static_cast<uint16_t>(b.stored.size())); }
    for (auto& b : out) {
        put32(r, block_checksum(b.stored.data(), b.stored.size()));
        r.insert(r.end(), b.stored.begin(), b.stored.end());
    }
    return r;
}

Bytes build_section(uint16_t ver, uint8_t comptype, const uint8_t* content, size_t n) {
    Bytes r;
    put64(r, kSectionMagic);
    put16(r, ver);
    r.push_back(comptype);
    put32(r, 0x80008000u);
    Bytes body = repack_lzss(content, n);
    r.insert(r.end(), body.begin(), body.end());
    return r;
}

Bytes rebuild_bundle(const Bytes& le, const Bytes& new_table, const Bytes& new_body) {
    Section s1 = decompress_section(le.data(), le.size(), kSection1Off, false);
    Section s2 = decompress_section(le.data(), le.size(), s1.end, false);
    Bytes a = build_section(s1.ver, s1.comptype, new_table.data(), new_table.size());
    Bytes b = build_section(s2.ver, s2.comptype, new_body.data(), new_body.size());
    Bytes out(le.begin(), le.begin() + kSection1Off);
    set32(out, kScalarHeaderOff + 4, static_cast<uint32_t>(a.size() + b.size()));
    out.insert(out.end(), a.begin(), a.end());
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

}  // namespace pop
