#include "sb/util.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <exception>
#include <mutex>

namespace pop::sb {

uint32_t crc32(const uint8_t* d, size_t n) {
    static uint32_t table[256];
    static std::once_flag once;
    std::call_once(once, [] {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    });
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) c = table[(c ^ d[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

Bytes swap_all(const Bytes& b) {
    Bytes o(b);
    if (b.size() >= 8) std::reverse(o.begin() + 4, o.begin() + 8);
    else if (b.size() > 4) std::reverse(o.begin() + 4, o.end());
    for (size_t i = 0x20; i + 3 < b.size(); i += 4) std::reverse(o.begin() + i, o.begin() + i + 4);
    return o;
}

Bytes swap_record(const Bytes& b) {
    Bytes o(b);
    for (size_t off = 0; off + 3 < b.size(); off += 4) {
        if (off == 0 || (off >= 8 && off < 0x18)) continue;
        std::reverse(o.begin() + off, o.begin() + off + 4);
    }
    return o;
}

Bytes keep_identity(const Bytes& pc, const Bytes& ps3) {
    Bytes o(pc);
    // o[0:4] = ps3[0:4]; o[8:0x18] = ps3[8:0x18]  (slice assignment: lengths are always 4 / 16 here)
    for (size_t i = 0; i < 4 && i < o.size() && i < ps3.size(); ++i) o[i] = ps3[i];
    for (size_t i = 8; i < 0x18 && i < o.size() && i < ps3.size(); ++i) o[i] = ps3[i];
    return o;
}

std::optional<uint32_t> hex_after_0x(const std::string& name) {
    size_t k = name.rfind("0x");
    std::string t = k == std::string::npos ? name : name.substr(k + 2);
    // Python int(t, 16): surrounding whitespace, optional sign, digits with single underscores
    size_t a = 0, e = t.size();
    while (a < e && std::isspace(static_cast<unsigned char>(t[a]))) ++a;
    while (e > a && std::isspace(static_cast<unsigned char>(t[e - 1]))) --e;
    if (a == e) return std::nullopt;
    bool neg = false;
    if (t[a] == '+' || t[a] == '-') { neg = t[a] == '-'; ++a; }
    if (a == e) return std::nullopt;
    uint64_t v = 0;
    bool prev_us = true;
    for (size_t i = a; i < e; ++i) {
        char ch = t[i];
        if (ch == '_') { if (prev_us) return std::nullopt; prev_us = true; continue; }
        int dgt;
        if (ch >= '0' && ch <= '9') dgt = ch - '0';
        else if (ch >= 'a' && ch <= 'f') dgt = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'F') dgt = ch - 'A' + 10;
        else return std::nullopt;
        prev_us = false;
        v = (v << 4) | static_cast<uint64_t>(dgt);
        if (v > 0xFFFFFFFFull) return std::nullopt;   // never happens for BAO names
    }
    if (prev_us) return std::nullopt;
    if (neg && v) return std::nullopt;
    return static_cast<uint32_t>(v);
}

std::optional<uint32_t> blob_id(const std::string& res, const Bytes& blob, bool be) {
    std::optional<uint32_t> cls;
    if (blob.size() >= 0x2c) cls = rd32(blob, 0x20, be) >> 24;
    if (blob.size() < 0x2c || *cls == 0x30 || *cls == 0x50) return hex_after_0x(res);
    return rd32(blob, 0x28, be);
}

std::string bao_name(uint32_t cid) {
    char t[32];
    std::snprintf(t, sizeof t, "BAO_0x%08x", cid);
    return t;
}

void parallel_for(size_t n, int threads, const std::function<void(size_t)>& fn) {
    unsigned nt = threads > 0 ? static_cast<unsigned>(threads) : std::max(1u, std::thread::hardware_concurrency());
    nt = static_cast<unsigned>(std::min<size_t>(nt, std::max<size_t>(n, 1)));
    std::atomic<size_t> next{0};
    std::exception_ptr err;
    std::mutex mu;
    std::vector<std::thread> th;
    for (unsigned i = 0; i < nt; ++i)
        th.emplace_back([&] {
            for (;;) {
                size_t j = next++;
                if (j >= n) return;
                try {
                    fn(j);
                } catch (...) {
                    std::lock_guard<std::mutex> lk(mu);
                    if (!err) err = std::current_exception();
                }
            }
        });
    for (auto& t : th) t.join();
    if (err) std::rethrow_exception(err);
}

}  // namespace pop::sb
