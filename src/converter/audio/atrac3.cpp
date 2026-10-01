// Port of FFmpeg's ATRAC3 decoder (libavcodec/atrac3.c, atrac.c, atrac3data.h).
// Copyright (c) 2006-2008 Maxim Poliakovski, Benjamin Larsson -- LGPL-2.1-or-later.
#include "audio/atrac3.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <mutex>

namespace pop::audio {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int SAMPLES_PER_FRAME = 1024;
constexpr int MDCT_SIZE = 512;
constexpr int JOINT_STEREO = 0x12;
constexpr int SINGLE = 0x2;

// ---- atrac3data.h ----
const uint8_t atrac3_hufftabs[][2] = {
    {31, 1}, {32, 3}, {33, 3}, {34, 4}, {35, 4}, {36, 5}, {37, 5}, {38, 5}, {39, 5},
    {31, 1}, {32, 3}, {30, 3}, {33, 3}, {29, 3},
    {31, 1}, {32, 3}, {30, 3}, {33, 4}, {29, 4}, {34, 4}, {28, 4},
    {31, 1}, {32, 3}, {30, 3}, {33, 4}, {29, 4}, {34, 5}, {28, 5}, {35, 5}, {27, 5},
    {31, 2}, {32, 3}, {30, 3}, {33, 4}, {29, 4}, {34, 4}, {28, 4}, {38, 4}, {24, 4}, {35, 5},
    {27, 5}, {36, 6}, {26, 6}, {37, 6}, {25, 6},
    {31, 3}, {32, 4}, {30, 4}, {33, 4}, {29, 4}, {34, 4}, {28, 4}, {46, 4}, {16, 4}, {35, 5}, {27, 5}, {36, 5},
    {26, 5}, {37, 5}, {25, 5}, {38, 6}, {24, 6}, {39, 6}, {23, 6}, {40, 6}, {22, 6}, {41, 6}, {21, 6}, {42, 7},
    {20, 7}, {43, 7}, {19, 7}, {44, 7}, {18, 7}, {45, 7}, {17, 7},
    {31, 3}, {62, 4}, {0, 4},   {32, 5}, {30, 5}, {33, 5}, {29, 5}, {34, 5}, {28, 5}, {35, 5}, {27, 5}, {36, 5},
    {26, 5}, {37, 6}, {25, 6}, {38, 6}, {24, 6}, {39, 6}, {23, 6}, {40, 6}, {22, 6}, {41, 6}, {21, 6}, {42, 6},
    {20, 6}, {43, 6}, {19, 6}, {44, 6}, {18, 6}, {45, 7}, {17, 7}, {46, 7}, {16, 7}, {47, 7}, {15, 7}, {48, 7},
    {14, 7}, {49, 7}, {13, 7}, {50, 7}, {12, 7}, {51, 7}, {11, 7}, {52, 8}, {10, 8}, {53, 8}, {9, 8},  {54, 8},
    {8, 8},  {55, 8}, {7, 8},   {56, 8}, {6, 8},  {57, 8}, {5, 8},  {58, 8}, {4, 8},  {59, 8}, {3, 8},  {60, 8},
    {2, 8},  {61, 8}, {1, 8},
};
const uint8_t huff_tab_sizes[7] = {9, 5, 7, 9, 15, 31, 63};
const uint8_t clc_length_tab[8] = {0, 4, 3, 3, 4, 4, 5, 6};
const int8_t mantissa_clc_tab[4] = {0, 1, -2, -1};
const int8_t mantissa_vlc_tab[18] = {0, 0, 0, 1, 0, -1, 1, 0, -1, 0, 1, 1, 1, -1, -1, 1, -1, -1};
const float inv_max_quant[8] = {0.0f, 1.0f / 1.5f, 1.0f / 2.5f, 1.0f / 3.5f,
                                1.0f / 4.5f, 1.0f / 7.5f, 1.0f / 15.5f, 1.0f / 31.5f};
const uint16_t subband_tab[33] = {0,   8,   16,  24,  32,  40,  48,  56,  64,  80,  96,  112, 128, 144, 160, 176, 192,
                                  224, 256, 288, 320, 352, 384, 416, 448, 480, 512, 576, 640, 704, 768, 896, 1024};
const float matrix_coeffs[8] = {0.0f, 2.0f, 2.0f, 2.0f, 0.0f, 0.0f, 1.0f, 1.0f};
const float qmf_48tap_half[24] = {
    -0.00001461907f,  -0.00009205479f, -0.000056157569f, 0.00030117269f, 0.0002422519f,  -0.00085293897f,
    -0.0005205574f,   0.0020340169f,   0.00078333891f,   -0.0042153862f, -0.00075614988f, 0.0078402944f,
    -0.000061169922f, -0.01344162f,    0.0024626821f,    0.021736089f,   -0.007801671f,   -0.034090221f,
    0.01880949f,      0.054326009f,    -0.043596379f,    -0.099384367f,  0.13207909f,     0.46424159f};

struct Tables {
    float sf_table[64];
    float qmf_window[48];
    float mdct_window[MDCT_SIZE];
    float gain_tab1[16];
    float gain_tab2[31];
    // VLC: per table, 256-entry lookup of (symbol, length) for the next 8 bits
    struct V { int8_t sym; uint8_t len; };
    V vlc[7][256];
    // IMDCT (n = 512): twiddles + bit reversal for the 128-point complex FFT
    double tcos[128], tsin[128];
    int revtab[128];
};

const Tables& tables() {
    static Tables t;
    static std::once_flag once;
    std::call_once(once, [] {
        for (int i = 0; i < 64; ++i) t.sf_table[i] = static_cast<float>(std::pow(2.0, (i - 15) / 3.0));
        for (int i = 0; i < 24; ++i) {
            float s = static_cast<float>(qmf_48tap_half[i] * 2.0);
            t.qmf_window[i] = t.qmf_window[47 - i] = s;
        }
        for (int i = 0, j = 255; i < 128; ++i, --j) {
            float wi = static_cast<float>(std::sin(((i + 0.5) / 256.0 - 0.5) * kPi) + 1.0);
            float wj = static_cast<float>(std::sin(((j + 0.5) / 256.0 - 0.5) * kPi) + 1.0);
            float w = static_cast<float>(0.5 * (wi * wi + wj * wj));
            t.mdct_window[i] = t.mdct_window[511 - i] = wi / w;
            t.mdct_window[j] = t.mdct_window[511 - j] = wj / w;
        }
        // ff_atrac_init_gain_compensation(4, 3)
        const int id2exp_offset = 4, loc_scale = 3, loc_size = 1 << loc_scale;
        for (int i = 0; i < 16; ++i) t.gain_tab1[i] = std::pow(2.0f, static_cast<float>(id2exp_offset - i));
        for (int i = -15; i < 16; ++i) t.gain_tab2[i + 15] = std::pow(2.0f, -1.0f / loc_size * i);
        // VLC tables (ff_vlc_init_from_lengths, symbol offset -31, codes canonical in list order)
        const uint8_t(*h)[2] = atrac3_hufftabs;
        for (int tb = 0; tb < 7; ++tb) {
            for (auto& v : t.vlc[tb]) v = {0, 0};
            uint32_t code = 0;
            for (int e = 0; e < huff_tab_sizes[tb]; ++e) {
                int sym = h[e][0] - 31, len = h[e][1];
                uint32_t c8 = code >> 24;   // left-aligned in 32 bits -> top 8 bits
                for (uint32_t f = 0; f < (1u << (8 - len)); ++f) t.vlc[tb][c8 + f] = {static_cast<int8_t>(sym), static_cast<uint8_t>(len)};
                code += 1u << (32 - len);
            }
            h += huff_tab_sizes[tb];
        }
        // IMDCT twiddles, FFmpeg ff_mdct_init(nbits=9, inverse, scale=1/32768) layout
        const int n = 512, n4 = 128;
        double scale = std::sqrt(1.0 / 32768.0);
        double theta = 1.0 / 8.0;
        for (int i = 0; i < n4; ++i) {
            double alpha = 2 * kPi * (i + theta) / n;
            t.tcos[i] = -std::cos(alpha) * scale;
            t.tsin[i] = -std::sin(alpha) * scale;
        }
        for (int i = 0; i < 128; ++i) {
            int r = 0;
            for (int b = 0; b < 7; ++b) if (i & (1 << b)) r |= 1 << (6 - b);
            t.revtab[i] = r;
        }
    });
    return t;
}

// in-place complex FFT, size 128, exp(+2*pi*i*jk/N) (FFmpeg's inverse FFT used by the IMDCT)
void fft128(std::complex<double>* z) {
    const int N = 128;
    for (int len = 2; len <= N; len <<= 1) {
        double ang = 2 * kPi / len;
        std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (int i = 0; i < N; i += len) {
            std::complex<double> w(1, 0);
            for (int j = 0; j < len / 2; ++j) {
                std::complex<double> u = z[i + j], v = z[i + j + len / 2] * w;
                z[i + j] = u + v;
                z[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

// Full IMDCT: 256 coefficients -> 512 samples, x[n] = s * sum X[k] cos(pi/256 (n + 1/2 + 128)(k + 1/2))
void imdct_full(const float* input, float* output) {
    const Tables& T = tables();
    const int n = 512, n2 = 256, n4 = 128, n8 = 64;
    std::complex<double> z[128];
    for (int k = 0; k < n4; ++k) {
        int j = T.revtab[k];
        double are = input[n2 - 1 - 2 * k], aim = input[2 * k];
        z[j] = {are * T.tcos[k] - aim * T.tsin[k], are * T.tsin[k] + aim * T.tcos[k]};
    }
    fft128(z);
    for (int k = 0; k < n8; ++k) {
        int a = n8 - k - 1, b = n8 + k;
        // CMUL(r0, i1, z[a].im, z[a].re, tsin[a], tcos[a])
        double r0 = z[a].imag() * T.tsin[a] - z[a].real() * T.tcos[a];
        double i1 = z[a].imag() * T.tcos[a] + z[a].real() * T.tsin[a];
        double r1 = z[b].imag() * T.tsin[b] - z[b].real() * T.tcos[b];
        double i0 = z[b].imag() * T.tcos[b] + z[b].real() * T.tsin[b];
        z[a] = {r0, i0};
        z[b] = {r1, i1};
    }
    // imdct_half output (n2 samples) lands at output + n4, interleaved as FFmpeg does
    double half[256];
    for (int k = 0; k < n4; ++k) { half[2 * k] = z[k].real(); half[2 * k + 1] = z[k].imag(); }
    // FFmpeg imdct_half writes z as floats into output[n4 .. n4+n2); then imdct_calc mirrors
    float* out = output;
    for (int k = 0; k < n2; ++k) out[n4 + k] = static_cast<float>(half[k]);
    for (int k = 0; k < n4; ++k) {
        out[k] = -out[n2 - k - 1];
        out[n - k - 1] = out[n2 + k];
    }
}

struct GainInfo { int num_points = 0; int lev_code[7]{}; int loc_code[7]{}; };
struct GainBlock { GainInfo g[4]; };
struct Tonal { int pos = 0; int num_coefs = 0; float coef[8]{}; };

struct Channel {
    int bands_coded = 0;
    int num_components = 0;
    float prev_frame[SAMPLES_PER_FRAME]{};
    int gc_blk_switch = 0;
    Tonal components[64];
    GainBlock gain_block[2];
    float spectrum[SAMPLES_PER_FRAME]{};
    float imdct_buf[SAMPLES_PER_FRAME]{};
    float delay_buf1[46]{}, delay_buf2[46]{}, delay_buf3[46]{};
};

struct BitReader {
    const uint8_t* b;
    size_t nbits;
    size_t pos = 0;
    BitReader(const uint8_t* d, size_t bits) : b(d), nbits(bits) {}
    unsigned bit(size_t i) const { return i < nbits ? (b[i >> 3] >> (7 - (i & 7))) & 1 : 0; }
    unsigned get(int n) {
        unsigned v = 0;
        for (int i = 0; i < n; ++i) v = (v << 1) | bit(pos++);
        return v;
    }
    int gets(int n) {
        unsigned v = get(n);
        if (n && (v & (1u << (n - 1)))) return static_cast<int>(v) - (1 << n);
        return static_cast<int>(v);
    }
    unsigned show(int n) const {
        unsigned v = 0;
        for (int i = 0; i < n; ++i) v = (v << 1) | bit(pos + i);
        return v;
    }
    int left() const { return static_cast<int>(nbits) - static_cast<int>(pos); }
};

struct DecodeError {};

void read_quant_spectral_coeffs(BitReader& gb, int selector, int coding_flag, int* mantissas, int num_codes) {
    const Tables& T = tables();
    if (selector == 1) num_codes /= 2;
    if (coding_flag != 0) {
        int num_bits = clc_length_tab[selector];
        if (selector > 1) {
            for (int i = 0; i < num_codes; ++i) mantissas[i] = num_bits ? gb.gets(num_bits) : 0;
        } else {
            for (int i = 0; i < num_codes; ++i) {
                int code = num_bits ? static_cast<int>(gb.get(num_bits)) : 0;
                mantissas[i * 2] = mantissa_clc_tab[code >> 2];
                mantissas[i * 2 + 1] = mantissa_clc_tab[code & 3];
            }
        }
    } else {
        const auto& tab = T.vlc[selector - 1];
        auto vlc = [&]() -> int {
            const auto& e = tab[gb.show(8)];
            if (e.len == 0) { gb.pos += 8; return -1; }   // invalid code (FFmpeg returns -1)
            gb.pos += e.len;
            return e.sym;
        };
        if (selector != 1) {
            for (int i = 0; i < num_codes; ++i) mantissas[i] = vlc();
        } else {
            for (int i = 0; i < num_codes; ++i) {
                int s = vlc();
                if (s < 0 || s > 8) throw DecodeError{};
                mantissas[i * 2] = mantissa_vlc_tab[s * 2];
                mantissas[i * 2 + 1] = mantissa_vlc_tab[s * 2 + 1];
            }
        }
    }
}

int decode_spectrum(BitReader& gb, float* output) {
    const Tables& T = tables();
    int subband_vlc_index[32], sf_index[32], mantissas[128];
    int num_subbands = static_cast<int>(gb.get(5));
    int coding_mode = static_cast<int>(gb.get(1));
    for (int i = 0; i <= num_subbands; ++i) subband_vlc_index[i] = static_cast<int>(gb.get(3));
    for (int i = 0; i <= num_subbands; ++i)
        if (subband_vlc_index[i] != 0) sf_index[i] = static_cast<int>(gb.get(6));
    int i;
    for (i = 0; i <= num_subbands; ++i) {
        int first = subband_tab[i], last = subband_tab[i + 1];
        int subband_size = last - first;
        if (subband_vlc_index[i] != 0) {
            read_quant_spectral_coeffs(gb, subband_vlc_index[i], coding_mode, mantissas, subband_size);
            float scale_factor = T.sf_table[sf_index[i]] * inv_max_quant[subband_vlc_index[i]];
            for (int j = 0; first < last; ++first, ++j) output[first] = mantissas[j] * scale_factor;
        } else {
            std::memset(output + first, 0, subband_size * sizeof(float));
        }
    }
    int first = subband_tab[i];
    std::memset(output + first, 0, (SAMPLES_PER_FRAME - first) * sizeof(float));
    return num_subbands;
}

int decode_tonal_components(BitReader& gb, Tonal* components, int num_bands) {
    const Tables& T = tables();
    int band_flags[4], mantissa[8];
    int component_count = 0;
    int nb_components = static_cast<int>(gb.get(5));
    if (nb_components == 0) return 0;
    int coding_mode_selector = static_cast<int>(gb.get(2));
    if (coding_mode_selector == 2) throw DecodeError{};
    int coding_mode = coding_mode_selector & 1;
    for (int i = 0; i < nb_components; ++i) {
        for (int b = 0; b <= num_bands; ++b) band_flags[b] = static_cast<int>(gb.get(1));
        int coded_values_per_component = static_cast<int>(gb.get(3));
        int quant_step_index = static_cast<int>(gb.get(3));
        if (quant_step_index <= 1) throw DecodeError{};
        if (coding_mode_selector == 3) coding_mode = static_cast<int>(gb.get(1));
        for (int b = 0; b < (num_bands + 1) * 4; ++b) {
            if (band_flags[b >> 2] == 0) continue;
            int coded_components = static_cast<int>(gb.get(3));
            for (int c = 0; c < coded_components; ++c) {
                Tonal* cmp = &components[component_count];
                int sf_index = static_cast<int>(gb.get(6));
                if (component_count >= 64) throw DecodeError{};
                cmp->pos = b * 64 + static_cast<int>(gb.get(6));
                int max_coded_values = SAMPLES_PER_FRAME - cmp->pos;
                int coded_values = std::min(max_coded_values, coded_values_per_component + 1);
                float scale_factor = T.sf_table[sf_index] * inv_max_quant[quant_step_index];
                read_quant_spectral_coeffs(gb, quant_step_index, coding_mode, mantissa, coded_values);
                cmp->num_coefs = coded_values;
                for (int m = 0; m < coded_values; ++m) cmp->coef[m] = mantissa[m] * scale_factor;
                ++component_count;
            }
        }
    }
    return component_count;
}

void decode_gain_control(BitReader& gb, GainBlock* block, int num_bands) {
    GainInfo* gain = block->g;
    int b;
    for (b = 0; b <= num_bands; ++b) {
        gain[b].num_points = static_cast<int>(gb.get(3));
        for (int j = 0; j < gain[b].num_points; ++j) {
            gain[b].lev_code[j] = static_cast<int>(gb.get(4));
            gain[b].loc_code[j] = static_cast<int>(gb.get(5));
            if (j && gain[b].loc_code[j] <= gain[b].loc_code[j - 1]) throw DecodeError{};
        }
    }
    for (; b < 4; ++b) gain[b].num_points = 0;
}

int add_tonal_components(float* spectrum, int num_components, const Tonal* components) {
    int last_pos = -1;
    for (int i = 0; i < num_components; ++i) {
        last_pos = std::max(components[i].pos + components[i].num_coefs, last_pos);
        float* out = &spectrum[components[i].pos];
        for (int j = 0; j < components[i].num_coefs; ++j) out[j] += components[i].coef[j];
    }
    return last_pos;
}

void gain_compensation(float* in, float* prev, const GainInfo* gc_now, const GainInfo* gc_next, int num_samples, float* out) {
    const Tables& T = tables();
    const int id2exp_offset = 4, loc_scale = 3, loc_size = 8;
    float gc_scale = gc_next->num_points ? T.gain_tab1[gc_next->lev_code[0]] : 1.0f;
    if (!gc_now->num_points) {
        for (int pos = 0; pos < num_samples; ++pos) out[pos] = in[pos] * gc_scale + prev[pos];
    } else {
        int pos = 0;
        for (int i = 0; i < gc_now->num_points; ++i) {
            int lastpos = gc_now->loc_code[i] << loc_scale;
            float lev = T.gain_tab1[gc_now->lev_code[i]];
            float gain_inc = T.gain_tab2[(i + 1 < gc_now->num_points ? gc_now->lev_code[i + 1] : id2exp_offset) -
                                         gc_now->lev_code[i] + 15];
            for (; pos < lastpos; ++pos) out[pos] = (in[pos] * gc_scale + prev[pos]) * lev;
            for (; pos < lastpos + loc_size; ++pos) {
                out[pos] = (in[pos] * gc_scale + prev[pos]) * lev;
                lev *= gain_inc;
            }
        }
        for (; pos < num_samples; ++pos) out[pos] = in[pos] * gc_scale + prev[pos];
    }
    std::memcpy(prev, &in[num_samples], num_samples * sizeof(float));
}

void iqmf(float* inlo, float* inhi, unsigned nIn, float* pOut, float* delayBuf, float* temp) {
    const Tables& T = tables();
    std::memcpy(temp, delayBuf, 46 * sizeof(float));
    float* p3 = temp + 46;
    for (unsigned i = 0; i < nIn; i += 2) {
        p3[2 * i + 0] = inlo[i] + inhi[i];
        p3[2 * i + 1] = inlo[i] - inhi[i];
        p3[2 * i + 2] = inlo[i + 1] + inhi[i + 1];
        p3[2 * i + 3] = inlo[i + 1] - inhi[i + 1];
    }
    float* p1 = temp;
    for (unsigned j = nIn; j != 0; --j) {
        float s1 = 0.0f, s2 = 0.0f;
        for (int i = 0; i < 48; i += 2) {
            s1 += p1[i] * T.qmf_window[i];
            s2 += p1[i + 1] * T.qmf_window[i + 1];
        }
        pOut[0] = s2;
        pOut[1] = s1;
        p1 += 2;
        pOut += 2;
    }
    std::memcpy(delayBuf, temp + nIn * 2, 46 * sizeof(float));
}

void imlt(float* input, float* output, int odd_band) {
    const Tables& T = tables();
    if (odd_band)
        for (int i = 0; i < 128; ++i) std::swap(input[i], input[255 - i]);
    imdct_full(input, output);
    for (int i = 0; i < MDCT_SIZE; ++i) output[i] = output[i] * T.mdct_window[i];
}

void decode_channel_sound_unit(BitReader& gb, Channel* snd, float* output, int channel_num, int coding_mode) {
    GainBlock* gain1 = &snd->gain_block[snd->gc_blk_switch];
    GainBlock* gain2 = &snd->gain_block[1 - snd->gc_blk_switch];
    if (coding_mode == JOINT_STEREO && (channel_num % 2) == 1) {
        if (gb.get(2) != 3) throw DecodeError{};
    } else {
        if (gb.get(6) != 0x28) throw DecodeError{};
    }
    snd->bands_coded = static_cast<int>(gb.get(2));
    decode_gain_control(gb, gain2, snd->bands_coded);
    snd->num_components = decode_tonal_components(gb, snd->components, snd->bands_coded);
    int num_subbands = decode_spectrum(gb, snd->spectrum);
    int last_tonal = add_tonal_components(snd->spectrum, snd->num_components, snd->components);
    // FFmpeg 5.1 (vgmstream r2117 ships avcodec-59): subband_tab[num_subbands], not [+ 1] as in
    // current FFmpeg -- the shipped audio was decoded by that build.
    int num_bands = (subband_tab[num_subbands] - 1) >> 8;
    if (last_tonal >= 0) num_bands = std::max((last_tonal + 256) >> 8, num_bands);
    for (int band = 0; band < 4; ++band) {
        if (band <= num_bands) imlt(&snd->spectrum[band * 256], snd->imdct_buf, band & 1);
        else std::memset(snd->imdct_buf, 0, 512 * sizeof(float));
        gain_compensation(snd->imdct_buf, &snd->prev_frame[band * 256], &gain1->g[band], &gain2->g[band], 256,
                          &output[band * 256]);
    }
    snd->gc_blk_switch ^= 1;
}

void reverse_matrixing(float* su1, float* su2, const int* prev_code, const int* curr_code) {
    for (int i = 0, band = 0; band < 4 * 256; band += 256, ++i) {
        int s1 = prev_code[i], s2 = curr_code[i];
        int nsample = band;
        if (s1 != s2) {
            float mc1_l = matrix_coeffs[s1 * 2], mc1_r = matrix_coeffs[s1 * 2 + 1];
            float mc2_l = matrix_coeffs[s2 * 2], mc2_r = matrix_coeffs[s2 * 2 + 1];
            for (; nsample < band + 8; ++nsample) {
                float c1 = su1[nsample], c2 = su2[nsample];
                c2 = static_cast<float>(c1 * (mc1_l + (nsample - band) * 0.125 * (mc2_l - mc1_l)) +
                                        c2 * (mc1_r + (nsample - band) * 0.125 * (mc2_r - mc1_r)));
                su1[nsample] = c2;
                su2[nsample] = static_cast<float>(c1 * 2.0 - c2);
            }
        }
        switch (s2) {
        case 0:
            for (; nsample < band + 256; ++nsample) {
                float c1 = su1[nsample], c2 = su2[nsample];
                su1[nsample] = static_cast<float>(c2 * 2.0);
                su2[nsample] = static_cast<float>((c1 - c2) * 2.0);
            }
            break;
        case 1:
            for (; nsample < band + 256; ++nsample) {
                float c1 = su1[nsample], c2 = su2[nsample];
                su1[nsample] = static_cast<float>((c1 + c2) * 2.0);
                su2[nsample] = static_cast<float>(c2 * -2.0);
            }
            break;
        default:
            for (; nsample < band + 256; ++nsample) {
                float c1 = su1[nsample], c2 = su2[nsample];
                su1[nsample] = c1 + c2;
                su2[nsample] = c1 - c2;
            }
            break;
        }
    }
}

void get_channel_weights(int index, int flag, float ch[2]) {
    if (index == 7) { ch[0] = 1.0f; ch[1] = 1.0f; }
    else {
        ch[0] = static_cast<float>((index & 7) / 7.0);
        ch[1] = static_cast<float>(std::sqrt(2 - ch[0] * ch[0]));
        if (flag) std::swap(ch[0], ch[1]);
    }
}

void channel_weighting(float* su1, float* su2, const int* p3) {
    float w[2][2];
    if (p3[1] != 7 || p3[3] != 7) {
        get_channel_weights(p3[1], p3[0], w[0]);
        get_channel_weights(p3[3], p3[2], w[1]);
        for (int band = 256; band < 4 * 256; band += 256) {
            int nsample;
            for (nsample = band; nsample < band + 8; ++nsample) {
                su1[nsample] = static_cast<float>(su1[nsample] * (w[0][0] + (nsample - band) * 0.125 * (w[0][1] - w[0][0])));
                su2[nsample] = static_cast<float>(su2[nsample] * (w[1][0] + (nsample - band) * 0.125 * (w[1][1] - w[1][0])));
            }
            for (; nsample < band + 256; ++nsample) {
                su1[nsample] *= w[1][0];
                su2[nsample] *= w[1][1];
            }
        }
    }
}

}  // namespace

struct Atrac3Decoder::State {
    int channels, block_align, coding_mode;
    std::vector<Channel> units;
    int matrix_prev[4][4], matrix_now[4][4], matrix_next[4][4], weighting_delay[4][6];
    std::vector<uint8_t> dbuf;
    float temp_buf[1070];
};

Atrac3Decoder::Atrac3Decoder(int channels, int block_align, bool joint_stereo) : st_(new State) {
    tables();
    State& q = *st_;
    q.channels = channels;
    q.block_align = block_align;
    q.coding_mode = joint_stereo ? JOINT_STEREO : SINGLE;
    q.units.resize(channels);
    for (int p = 0; p < 4; ++p) {
        int wd[6] = {0, 7, 0, 7, 0, 7};
        std::memcpy(q.weighting_delay[p], wd, sizeof wd);
        for (int i = 0; i < 4; ++i) q.matrix_prev[p][i] = q.matrix_now[p][i] = q.matrix_next[p][i] = 3;
    }
    q.dbuf.assign(((block_align + 3) & ~3) + 64, 0);
}

Atrac3Decoder::~Atrac3Decoder() = default;

bool Atrac3Decoder::decode_frame(const uint8_t* databuf, float* const* fo) {
    State& q = *st_;
    const int channels = q.channels;
    try {
        if (q.coding_mode == JOINT_STEREO) {
            int js_block_align = (q.block_align / channels) * 2;
            for (int ch = 0; ch < channels; ch += 2) {
                int js_pair = ch / 2;
                const uint8_t* js = databuf + js_pair * js_block_align;
                BitReader gb1(js, size_t(js_block_align) * 8);
                decode_channel_sound_unit(gb1, &q.units[ch], fo[ch], ch, JOINT_STEREO);
                const uint8_t* p2 = js + js_block_align - 1;
                for (int i = 0; i < js_block_align; ++i) q.dbuf[i] = *p2--;
                const uint8_t* p1 = q.dbuf.data();
                for (int i = 4; *p1 == 0xF8; ++i, ++p1)
                    if (i >= js_block_align) throw DecodeError{};
                BitReader gb2(p1, size_t(q.dbuf.data() + js_block_align - p1) * 8);
                std::memmove(q.weighting_delay[js_pair], &q.weighting_delay[js_pair][2], 4 * sizeof(int));
                q.weighting_delay[js_pair][4] = static_cast<int>(gb2.get(1));
                q.weighting_delay[js_pair][5] = static_cast<int>(gb2.get(3));
                for (int i = 0; i < 4; ++i) {
                    q.matrix_prev[js_pair][i] = q.matrix_now[js_pair][i];
                    q.matrix_now[js_pair][i] = q.matrix_next[js_pair][i];
                    q.matrix_next[js_pair][i] = static_cast<int>(gb2.get(2));
                }
                decode_channel_sound_unit(gb2, &q.units[ch + 1], fo[ch + 1], ch + 1, JOINT_STEREO);
                reverse_matrixing(fo[ch], fo[ch + 1], q.matrix_prev[js_pair], q.matrix_now[js_pair]);
                channel_weighting(fo[ch], fo[ch + 1], q.weighting_delay[js_pair]);
            }
        } else {
            for (int i = 0; i < channels; ++i) {
                BitReader gb(databuf + i * q.block_align / channels, size_t(q.block_align) * 8 / channels);
                decode_channel_sound_unit(gb, &q.units[i], fo[i], i, q.coding_mode);
            }
        }
        for (int i = 0; i < channels; ++i) {
            float* p1 = fo[i];
            float *p2 = p1 + 256, *p3 = p2 + 256, *p4 = p3 + 256;
            iqmf(p1, p2, 256, p1, q.units[i].delay_buf1, q.temp_buf);
            iqmf(p4, p3, 256, p3, q.units[i].delay_buf2, q.temp_buf);
            iqmf(p1, p3, 512, p1, q.units[i].delay_buf3, q.temp_buf);
        }
    } catch (const DecodeError&) {
        return false;
    }
    return true;
}

static int16_t atrac3_to_s16(float x) {
    float y = x * -1.0f;                        // vgmstream: invert ATRAC3 floats
    int v = static_cast<int>(y * 32767.0f);     // CONV_FLT_S16: truncate
    return static_cast<int16_t>(std::clamp(v, -32768, 32767));
}

std::vector<int16_t> atrac3_render(const uint8_t* data, size_t len, int channels, int block_align, bool joint_stereo,
                                   size_t num_samples, bool loop, size_t loop_start, size_t loop_end, uint32_t rate) {
    size_t total, fade = 0, fstart = 0;
    if (loop) {
        fade = size_t(10) * rate;
        fstart = loop_start + 2 * (loop_end - loop_start);
        total = fstart + fade;
    } else {
        total = num_samples;
    }
    std::vector<int16_t> out(total * channels, 0);
    if (channels < 1 || channels > 8 || block_align <= 0) return out;
    Atrac3Decoder dec(channels, block_align, joint_stereo);
    std::vector<std::vector<float>> fo(channels, std::vector<float>(1024));
    std::vector<float*> fp(channels);
    for (int c = 0; c < channels; ++c) fp[c] = fo[c].data();
    const size_t nframes = len / block_align;
    const size_t limit = loop ? loop_end : num_samples;
    size_t t = 0;             // output position
    size_t pos = 0;           // stream position of the next sample wanted
    while (t < total) {
        size_t frame = pos / 1024;
        if (frame >= nframes) break;
        if (!dec.decode_frame(data + frame * block_align, fp.data())) break;
        size_t f0 = frame * 1024, f1 = f0 + 1024;
        for (size_t s = pos; s < f1 && s < limit && t < total; ++s, ++t) {
            for (int c = 0; c < channels; ++c) {
                int16_t v = atrac3_to_s16(fo[c][s - f0]);
                if (loop && t >= fstart) {
                    float fd = static_cast<float>(fade - (t - fstart)) / fade;
                    v = static_cast<int16_t>(static_cast<int>(v * fd));
                }
                out[t * channels + c] = v;
            }
        }
        pos = std::min(f1, limit);
        if (pos >= limit) {
            if (!loop) break;
            pos = loop_start;     // jump back; decoder state is kept
        }
    }
    return out;
}

std::vector<int16_t> atrac3_decode(const uint8_t* data, size_t len, int channels, int block_align, bool joint_stereo,
                                   size_t num_samples) {
    return atrac3_render(data, len, channels, block_align, joint_stereo, num_samples, false, 0, 0, 0);
}

}  // namespace pop::audio
