#include "audio/adpcm.hpp"

#include <algorithm>

namespace pop::audio {

std::vector<int16_t> psx_adpcm_decode(const uint8_t* data, size_t len) {
    static const int COEF[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};
    std::vector<int16_t> out;
    if (len < 16) return out;
    out.reserve((len / 16) * 28);
    int h1 = 0, h2 = 0;
    for (size_t f = 0; f + 15 < len; f += 16) {
        int pred = std::min(data[f] >> 4, 4), shift = data[f] & 0x0f;
        int c1 = COEF[pred][0], c2 = COEF[pred][1];
        for (int i = 0; i < 28; ++i) {
            int byte = data[f + 2 + (i >> 1)];
            int nib = (i & 1) ? (byte >> 4) : (byte & 0x0f);
            if (nib >= 8) nib -= 16;
            int v = shift <= 12 ? (nib << 12) >> shift : 0;   // Python >> on negatives = arithmetic
            v += (h1 * c1 + h2 * c2 + 32) >> 6;
            v = std::clamp(v, -32768, 32767);
            out.push_back(static_cast<int16_t>(v));
            h2 = h1;
            h1 = v;
        }
    }
    return out;
}

namespace {
const int ima_index_table[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
const int ima_step_size_table[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
    544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
    9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

inline uint8_t u8(const uint8_t* d, size_t len, size_t o) { return o < len ? d[o] : 0; }
inline int16_t s16(const uint8_t* d, size_t len, size_t o, bool be) {
    uint8_t a = u8(d, len, o), b = u8(d, len, o + 1);
    return static_cast<int16_t>(be ? (a << 8) | b : (b << 8) | a);
}
inline int32_t s32(const uint8_t* d, size_t len, size_t o, bool be) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        uint32_t x = u8(d, len, o + i);
        v |= be ? x << (24 - 8 * i) : x << (8 * i);
    }
    return static_cast<int32_t>(v);
}
}  // namespace

std::vector<int16_t> ubi_ima_decode(const uint8_t* d, size_t len, int channels, size_t num_samples) {
    std::vector<int16_t> out(num_samples * channels, 0);
    if (channels < 1 || len < 4) return out;
    size_t offset = 0;
    int version = u8(d, len, 0);
    bool be;
    if (version == 0) {
        version = 7;
        // guess_endian16: big endian if the LE reading is larger than the BE one
        uint16_t le = static_cast<uint16_t>(u8(d, len, 0x0c) | (u8(d, len, 0x0d) << 8));
        uint16_t bev = static_cast<uint16_t>((u8(d, len, 0x0c) << 8) | u8(d, len, 0x0d));
        be = le > bev;
    } else {
        offset += 2;
        be = version < 5;
    }
    int header_samples = s16(d, len, offset + 0x0c, be);
    std::vector<int32_t> hist(channels), step(channels);
    for (int ch = 0; ch < channels; ++ch) {
        hist[ch] = s16(d, len, offset + 0x0E + ch * 4, be);
        step[ch] = static_cast<int8_t>(u8(d, len, offset + 0x10 + ch * 4));
    }
    offset += 0x0E + 0x08;
    if (version >= 3) offset += 4;
    if (version == 6) {
        uint32_t seek_size = static_cast<uint32_t>(s32(d, len, offset + 4, be));
        offset += 8 + seek_size;
    } else if (version >= 7) {
        offset += 6;
        int32_t seek_entries = s32(d, len, offset, be);
        if (seek_entries) offset += 4 + (static_cast<size_t>(seek_entries) + 1) * 8;
    }
    size_t hs = std::min<size_t>(static_cast<size_t>(std::max(header_samples, 0)), num_samples);
    for (size_t i = 0; i < hs; ++i)
        for (int ch = 0; ch < channels; ++ch)
            out[i * channels + ch] = s16(d, len, offset + ch * 2 + i * channels * 2, be);
    size_t data = offset + static_cast<size_t>(std::max(header_samples, 0)) * channels * 2;
    for (int ch = 0; ch < channels; ++ch) step[ch] = std::clamp(step[ch], 0, 88);
    for (size_t s = hs; s < num_samples; ++s) {
        size_t i = s - static_cast<size_t>(std::max(header_samples, 0));
        for (int ch = 0; ch < channels; ++ch) {
            size_t byte_offset = channels == 1 ? data + i / 2 : data + i;
            int nibble_shift = channels == 1 ? (!(i % 2) ? 4 : 0) : (ch == 0 ? 4 : 0);
            int nib = (u8(d, len, byte_offset) >> nibble_shift) & 0xf;
            int stp = ima_step_size_table[step[ch]];
            int delta = ((nib & 7) * 2 + 1) * stp >> 3;
            if (nib & 8) delta = -delta;
            int v = std::clamp(hist[ch] + delta, -32768, 32767);
            hist[ch] = v;
            step[ch] = std::clamp(step[ch] + ima_index_table[nib], 0, 88);
            out[s * channels + ch] = static_cast<int16_t>(v);
        }
    }
    return out;
}

}  // namespace pop::audio
