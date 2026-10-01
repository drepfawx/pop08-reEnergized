#include "core/codecs.hpp"

#include <array>

namespace pop {

// ---------------------------------------------------------------------------------------------
// LZSS (comptype 2). Bit-packed flags, LSB first, refilled a byte at a time on demand:
//   0            literal byte
//   1 0 LL       short match, length LL+2, distance next byte + 1
//   1 1          long match: b0,b1 -> distance (b1<<5)|(b0&31), length (b0>>5)+2;
//                (b0>>5)==0 means extended length 9 + [0x00 bytes add 255] + last byte;
//                a long match with distance 0 ends the block.
Bytes lzss_decode(const uint8_t* src, size_t len, size_t ip, size_t* consumed) {
    Bytes out;
    out.reserve(0x8000);
    const size_t start = ip;
    uint32_t bb = 0;
    int bc = 0;
    auto need = [&](int n) {
        while (bc < n) {
            if (ip >= len) throw FormatError("LZSS: ran past end of input");
            bb |= static_cast<uint32_t>(src[ip++]) << bc;
            bc += 8;
        }
    };
    auto byte = [&]() -> uint8_t {
        if (ip >= len) throw FormatError("LZSS: ran past end of input");
        return src[ip++];
    };
    auto copy = [&](size_t m, size_t count) {
        if (m > out.size()) throw FormatError("LZSS: match before start of output");
        for (size_t i = 0; i < count; ++i) out.push_back(out[m + i]);   // overlap is legal
    };
    for (;;) {
        need(1);
        uint32_t bit = bb & 1; bb >>= 1; --bc;
        if (!bit) { out.push_back(byte()); continue; }
        need(1);
        uint32_t tb = bb & 1; bb >>= 1; --bc;
        if (!tb) {
            need(2);
            size_t L = (bb & 3) + 2; bb >>= 2; bc -= 2;
            size_t o = byte();
            if (o + 1 > out.size()) throw FormatError("LZSS: short match before start");
            copy(out.size() - o - 1, L);
        } else {
            uint8_t b0 = byte(), b1 = byte();
            size_t o = (static_cast<size_t>(b1) << 5) | (b0 & 0x1F);
            uint32_t l3 = b0 >> 5;
            size_t L;
            if (l3 == 0) {
                L = 9;
                for (uint8_t c; (c = byte()) == 0;) L += 0xFF;
                L += src[ip - 1];
            } else {
                if (o == 0) break;                    // end of block
                L = l3 + 2;
            }
            if (o > out.size()) throw FormatError("LZSS: long match before start");
            copy(out.size() - o, L);
        }
    }
    if (consumed) *consumed = ip - start;
    return out;
}

// ---------------------------------------------------------------------------------------------
// LZO1X-1 (comptype 0/1). Structured exactly like lzo1x.py's state machine.
Bytes lzo1x_decode(const uint8_t* src, size_t len, size_t ip, size_t* consumed) {
    Bytes out;
    out.reserve(0x8000);
    const size_t start = ip;
    auto at = [&](size_t i) -> uint8_t {
        if (i >= len) throw FormatError("LZO1X: ran past end of input");
        return src[i];
    };
    auto lit = [&](size_t n) {
        if (ip + n > len) throw FormatError("LZO1X: literal run past end of input");
        out.insert(out.end(), src + ip, src + ip + n);
        ip += n;
    };
    auto copy = [&](long long m, size_t count) {
        if (m < 0) throw FormatError("LZO1X: match distance past start of output");
        for (size_t i = 0; i < count; ++i) out.push_back(out[static_cast<size_t>(m) + i]);
    };
    auto rdle16 = [&](size_t i) -> uint32_t { return at(i) | (static_cast<uint32_t>(at(i + 1)) << 8); };

    enum { START, TOP, FIRST_LIT, MATCH, MATCH_DONE, MATCH_NEXT } st = START;
    uint32_t t = 0;
    for (;;) {
        switch (st) {
        case START:
            if (at(ip) > 17) {
                t = at(ip) - 17; ++ip;
                if (t < 4) { st = MATCH_NEXT; break; }
                lit(t);
                st = FIRST_LIT; break;
            }
            st = TOP; break;
        case TOP:
            t = at(ip++);
            if (t >= 16) { st = MATCH; break; }
            if (t == 0) {
                while (at(ip) == 0) { t += 255; ++ip; }
                t += 15 + at(ip); ++ip;
            }
            lit(t + 3);
            st = FIRST_LIT; break;
        case FIRST_LIT: {
            t = at(ip++);
            if (t >= 16) { st = MATCH; break; }
            long long m = static_cast<long long>(out.size()) - (1 + 0x0800) - (t >> 2) - (static_cast<long long>(at(ip)) << 2);
            ++ip;
            copy(m, 3);
            st = MATCH_DONE; break;
        }
        case MATCH: {
            long long m;
            if (t >= 64) {
                m = static_cast<long long>(out.size()) - 1 - ((t >> 2) & 7) - (static_cast<long long>(at(ip)) << 3); ++ip;
                t = (t >> 5) - 1;
            } else if (t >= 32) {
                t &= 31;
                if (t == 0) {
                    while (at(ip) == 0) { t += 255; ++ip; }
                    t += 31 + at(ip); ++ip;
                }
                m = static_cast<long long>(out.size()) - 1 - (rdle16(ip) >> 2);
                ip += 2;
            } else if (t >= 16) {
                m = static_cast<long long>(out.size()) - ((t & 8) << 11);
                t &= 7;
                if (t == 0) {
                    while (at(ip) == 0) { t += 255; ++ip; }
                    t += 7 + at(ip); ++ip;
                }
                m -= rdle16(ip) >> 2;
                ip += 2;
                if (m == static_cast<long long>(out.size())) {          // distance 0: end
                    if (consumed) *consumed = ip - start;
                    return out;
                }
                m -= 0x4000;
            } else {
                m = static_cast<long long>(out.size()) - 1 - (t >> 2) - (static_cast<long long>(at(ip)) << 2); ++ip;
                copy(m, 2);
                st = MATCH_DONE; break;
            }
            copy(m, t + 2);
            st = MATCH_DONE; break;
        }
        case MATCH_DONE:
            t = at(ip - 2) & 3;
            st = t == 0 ? TOP : MATCH_NEXT; break;
        case MATCH_NEXT:
            lit(t);
            t = at(ip++);
            st = MATCH; break;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// LZO1C (comptype 5). Structured exactly like lzo1c.py.
Bytes lzo1c_decode(const uint8_t* src, size_t len, size_t ip, size_t* consumed) {
    Bytes out;
    out.reserve(0x8000);
    const size_t start = ip;
    auto at = [&](size_t i) -> uint8_t {
        if (i >= len) throw FormatError("LZO1C: ran past end of input");
        return src[i];
    };
    auto lit = [&](size_t from, size_t n) {
        if (from + n > len) throw FormatError("LZO1C: literal run past end of input");
        out.insert(out.end(), src + from, src + from + n);
    };
    auto grab = [&](long long m, size_t count) {
        if (m < 0) throw FormatError("LZO1C: match distance past start of output");
        for (size_t i = 0; i < count; ++i) out.push_back(out[static_cast<size_t>(m) + i]);
    };
    enum { TOP, INNER, MATCH_TOKEN } st = TOP;
    uint32_t t = 0;
    size_t ip9 = 0;
    for (;;) {
        if (st == TOP) {
            t = at(ip);
            ip9 = ip + 1;
            if (t >= 0x20) { st = MATCH_TOKEN; continue; }
            if (t == 0) {
                uint32_t b = at(ip9);
                ip += 2;
                if (b > 0xF7) {
                    uint32_t k = b - 0xF8;
                    size_t ln = k == 0 ? 0x118 : (static_cast<size_t>(0x100) << k);
                    lit(ip, ln); ip += ln;
                    st = TOP; continue;
                }
                t = b + 0x20;
                ip9 = ip;
            }
            ip = ip9;
            lit(ip, t); ip += t;
            st = INNER; continue;
        }
        if (st == INNER) {
            t = at(ip);
            ip9 = ip + 1;
            while (t < 0x20) {
                long long d = (static_cast<long long>(at(ip9)) << 5) | t;
                long long m = static_cast<long long>(out.size()) - d;
                if (m - 1 < 0) throw FormatError("LZO1C: short-match distance past start");
                uint8_t a = out[m - 1], b = out[m], c = out[m + 1];   // before any append
                out.push_back(a); out.push_back(b); out.push_back(c);
                out.push_back(at(ip9 + 1));
                t = at(ip9 + 2);
                ip9 += 3;
            }
            st = MATCH_TOKEN; continue;
        }
        // MATCH_TOKEN
        uint32_t u = t & 0x1F;
        if (t >= 0x40) {
            ip = ip9 + 1;
            long long d = (static_cast<long long>(at(ip9)) << 5) | u;
            grab(static_cast<long long>(out.size()) - d - 1, (t >> 5) + 1);
            st = TOP; continue;
        }
        if (u == 0) {
            uint32_t b = at(ip9), ext = 0;
            if (b == 0) {
                for (;;) { b = at(ip9 + 1); ++ip9; ext += 0xFF; if (b != 0) break; }
            }
            u = ext + 0x1F + b;
            ++ip9;
        }
        ip = ip9 + 2;
        long long d = (static_cast<long long>(at(ip9 + 1)) << 6) | (at(ip9) & 0x3F);
        if (d == 0) {
            if (consumed) *consumed = ip - start;
            return out;
        }
        grab(static_cast<long long>(out.size()) - d, u + 3);
        t = at(ip9) >> 6;
        if (t == 0) { st = TOP; continue; }
        lit(ip, t); ip += t;
        st = INNER;
    }
}

// ---------------------------------------------------------------------------------------------
// LZSS encoder, byte-exact with lzss_encode.lzss_compress_block: same 3-byte hash (16-bit table,
// last position wins), window 8191, max length 264, greedy; long for k>=3, short for k==2 with
// distance <= 256. Output interleaving follows LzssEncoder.build(): a flag byte holding the NEXT
// 8 bits of the flat flag stream is written whenever an event needs more bits than remain.
Bytes lzss_encode(const uint8_t* data, size_t n) {
    struct Ev { uint8_t nbits; uint8_t bits; uint32_t off, count; };   // bytes live in `payload`
    std::vector<Ev> evs;
    std::vector<uint8_t> flat;      // all flag bits in order
    Bytes payload;
    auto bits = [&](std::initializer_list<uint8_t> b) {
        Ev e{static_cast<uint8_t>(b.size()), 1, 0, 0};
        for (uint8_t x : b) flat.push_back(x);
        evs.push_back(e);
    };
    auto bytes = [&](std::initializer_list<uint8_t> b) {
        Ev e{0, 0, static_cast<uint32_t>(payload.size()), static_cast<uint32_t>(b.size())};
        payload.insert(payload.end(), b.begin(), b.end());
        evs.push_back(e);
    };
    auto bytesv = [&](const Bytes& b) {
        Ev e{0, 0, static_cast<uint32_t>(payload.size()), static_cast<uint32_t>(b.size())};
        payload.insert(payload.end(), b.begin(), b.end());
        evs.push_back(e);
    };
    auto add_end = [&]() { bits({1}); bits({1}); bytes({0x20, 0x00}); };

    if (n > 0) {
        std::vector<int> idx(1 << 16, -1);
        size_t i = 0;
        while (i < n) {
            if (i + 2 < n) {
                uint32_t key = (data[i] ^ (data[i + 1] << 4) ^ (data[i + 2] << 8)) & 0xFFFF;
                int j = idx[key];
                idx[key] = static_cast<int>(i);
                if (j >= 0 && i - j <= 8191) {
                    size_t off = i - j;
                    size_t maxk = (n - i) < 264 ? (n - i) : 264;
                    size_t k = 0;
                    while (k < maxk && data[j + k] == data[i + k]) ++k;
                    if (k >= 3) {
                        bits({1}); bits({1});
                        uint8_t b0lo = static_cast<uint8_t>(off & 0x1F);
                        uint8_t b1 = static_cast<uint8_t>(off >> 5);
                        if (k <= 9) {
                            bytes({static_cast<uint8_t>(((k - 2) << 5) | b0lo), b1});
                        } else {
                            Bytes d{b0lo, b1};
                            size_t rem = k - 9;
                            while (rem > 255) { d.push_back(0); rem -= 255; }
                            d.push_back(static_cast<uint8_t>(rem));
                            bytesv(d);
                        }
                        i += k;
                        continue;
                    } else if (k == 2 && off <= 256) {
                        bits({1}); bits({0}); bits({0, 0});           // length 2 -> LL = 0
                        bytes({static_cast<uint8_t>(off - 1)});
                        i += 2;
                        continue;
                    }
                }
            }
            bits({0});
            bytes({data[i]});
            ++i;
        }
    }
    add_end();

    while (flat.size() % 8) flat.push_back(0);
    Bytes out;
    size_t bitIdx = 0;
    int bc = 0;
    for (const Ev& e : evs) {
        if (e.bits) {
            while (bc < e.nbits) {
                uint8_t v = 0;
                for (int k = 0; k < 8; ++k) v |= static_cast<uint8_t>(flat[bitIdx + k] << k);
                bitIdx += 8;
                out.push_back(v);
                bc += 8;
            }
            bc -= e.nbits;
        } else {
            out.insert(out.end(), payload.begin() + e.off, payload.begin() + e.off + e.count);
        }
    }
    return out;
}

uint32_t block_checksum(const uint8_t* d, size_t n) {
    if (!n) return 0;
    uint64_t a = 0, b = 0;
    for (size_t i = 0; i < n; ++i) {
        a += d[i];
        b += static_cast<uint64_t>(d[i]) * (n - i);
        if ((i & 0xFFF) == 0xFFF) { a %= 65521; b %= 65521; }
    }
    a %= 65521; b %= 65521;
    return static_cast<uint32_t>((b << 16) | a);
}

}  // namespace pop
