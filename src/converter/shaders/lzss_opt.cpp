// lzss_opt.cpp -- a size-optimizing encoder for the bank's LZSS (comptype 2, the format lzss_decode reads):
//   flag 0                  literal byte                                   9 bits
//   flag 1,0 + 2 bits LL    match len LL+2 (2..5), 1 byte: distance-1 (1..256)   12 bits
//   flag 1,1 + 2 bytes      b0 = (l3<<5) | dist&31, b1 = dist>>5 (dist 1..8191)
//                             l3 1..7 -> len l3+2 (3..9)                      18 bits
//                             l3 0    -> len 9 + 255*zeros + last (last 1..255) (>= 10)
//   end marker              flag 1,1 + bytes 0x20 0x00
// Flag bits live in flag bytes written inline whenever the next event needs more bits than remain
// (the same interleaving as core/codecs.cpp lzss_encode, which the decoder is proven against).
// Matches: hash chains over 2-byte keys, every candidate in the window; parse: per-block dynamic
// programming on exact bit cost. Not byte-identical to Ubisoft's tool (no format requires that).
#include "shaders/lzss_opt.hpp"
#include <algorithm>
#include <vector>

namespace pop::shaders {

Bytes lzss_encode_opt(const uint8_t* d, size_t n) {
    constexpr size_t kWin = 8191, kMaxLen = 2000, kChain = 256;
    // ---- longest match per length, smallest distance first
    std::vector<int> head(1 << 16, -1), prev(n, -1);
    // best[i] = list of (len, dist): for increasing len, the smallest distance reaching it
    std::vector<std::vector<std::pair<uint16_t, uint16_t>>> opts(n);
    for (size_t i = 0; i + 1 < n; ++i) {
        const uint32_t key = d[i] | (d[i + 1] << 8);
        int j = head[key];
        size_t bestLen = 1, depth = 0;
        const size_t maxk = std::min(kMaxLen, n - i);
        while (j >= 0 && i - j <= kWin && depth++ < kChain) {
            size_t k = 0;
            while (k < maxk && d[j + k] == d[i + k]) ++k;
            if (k > bestLen) {
                opts[i].push_back({static_cast<uint16_t>(k), static_cast<uint16_t>(i - j)});
                bestLen = k;
                if (k == maxk) break;
            }
            j = prev[j];
        }
        prev[i] = head[key];
        head[key] = static_cast<int>(i);
    }
    // ---- dynamic programming on bits
    auto longBits = [](size_t L) -> size_t {
        if (L <= 9) return 18;
        return 18 + 8 * (1 + (L - 10) / 255);
    };
    std::vector<size_t> cost(n + 1, SIZE_MAX);
    struct Step { uint16_t len, dist; };
    std::vector<Step> how(n + 1);
    cost[0] = 0;
    for (size_t i = 0; i < n; ++i) {
        if (cost[i] == SIZE_MAX) continue;
        if (cost[i] + 9 < cost[i + 1]) { cost[i + 1] = cost[i] + 9; how[i + 1] = {1, 0}; }
        size_t lo = 2;
        for (auto [len, dist] : opts[i]) {       // lengths lo..len are reachable at distance `dist`
            for (size_t L = lo; L <= len; ++L) {
                size_t c;
                if (L <= 5 && dist <= 256) c = 12;
                else if (L >= 3) c = longBits(L);
                else continue;                    // len 2 only exists in the short form
                if (cost[i] + c < cost[i + L]) { cost[i + L] = cost[i] + c; how[i + L] = {static_cast<uint16_t>(L), dist}; }
            }
            lo = len + 1;
        }
    }
    std::vector<Step> path;
    for (size_t p = n; p > 0;) {
        Step s = how[p];
        path.push_back(s);
        p -= s.len;
    }
    std::reverse(path.begin(), path.end());
    // ---- emit with the inline flag-byte interleaving
    struct Ev { std::vector<uint8_t> bits; Bytes bytes; };
    std::vector<Ev> evs;
    size_t pos = 0;
    for (const Step& s : path) {
        Ev e;
        if (s.len == 1) {
            e.bits = {0};
            e.bytes = {d[pos]};
        } else if (s.len <= 5 && s.dist <= 256) {
            e.bits = {1, 0, static_cast<uint8_t>((s.len - 2) & 1), static_cast<uint8_t>(((s.len - 2) >> 1) & 1)};
            e.bytes = {static_cast<uint8_t>(s.dist - 1)};
        } else {
            e.bits = {1, 1};
            const uint8_t lo5 = static_cast<uint8_t>(s.dist & 0x1F), hi = static_cast<uint8_t>(s.dist >> 5);
            if (s.len <= 9) {
                e.bytes = {static_cast<uint8_t>(((s.len - 2) << 5) | lo5), hi};
            } else {
                e.bytes = {lo5, hi};
                size_t rem = s.len - 9;
                while (rem > 255) { e.bytes.push_back(0); rem -= 255; }
                e.bytes.push_back(static_cast<uint8_t>(rem));
            }
        }
        pos += s.len;
        evs.push_back(std::move(e));
    }
    evs.push_back({{1, 1}, {0x20, 0x00}});       // end marker
    std::vector<uint8_t> flat;
    for (auto& e : evs) flat.insert(flat.end(), e.bits.begin(), e.bits.end());
    while (flat.size() % 8) flat.push_back(0);
    Bytes out;
    size_t bitIdx = 0;
    int bc = 0;
    for (auto& e : evs) {
        // a decoder reads each event's flag bits first (refilling one flag byte at a time), then its bytes
        for (size_t k = 0; k < e.bits.size(); ++k) {
            if (bc == 0) {
                uint8_t v = 0;
                for (int q = 0; q < 8; ++q) v |= static_cast<uint8_t>(flat[bitIdx + q] << q);
                bitIdx += 8;
                out.push_back(v);
                bc = 8;
            }
            --bc;
        }
        out.insert(out.end(), e.bytes.begin(), e.bytes.end());
    }
    return out;
}

}  // namespace pop::shaders
