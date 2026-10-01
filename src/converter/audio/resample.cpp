#include "audio/resample.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <numeric>

namespace pop::audio {

namespace {

constexpr double kPi = 3.141592653589793;

// cephes i0 (scipy.special.i0)
double chbevl(double x, const double* a, int n) {
    double b0 = *a++, b1 = 0.0, b2 = 0.0;
    int i = n - 1;
    do {
        b2 = b1;
        b1 = b0;
        b0 = x * b1 - b2 + *a++;
    } while (--i);
    return 0.5 * (b0 - b2);
}

const double I0_A[30] = {
    -4.41534164647933937950E-18, 3.33079451882223809783E-17,  -2.43127984654795469359E-16, 1.71539128555513303061E-15,
    -1.16853328779934516808E-14, 7.67618549860493561688E-14,  -4.85644678311192946090E-13, 2.95505266312963983461E-12,
    -1.72682629144155570723E-11, 9.67580903537323691224E-11,  -5.18979560163526290666E-10, 2.65982372468238665035E-9,
    -1.30002500998624804212E-8,  6.04699502254191894932E-8,   -2.67079385394061173391E-7,  1.11738753912010371815E-6,
    -4.41673835845875056359E-6,  1.64484480707288970893E-5,   -5.75419501008210370398E-5,  1.88502885095841655729E-4,
    -5.76375574538582365885E-4,  1.63947561694133579842E-3,   -4.32430999505057594430E-3,  1.05464603945949983183E-2,
    -2.37374148058994688156E-2,  4.93052842396707084878E-2,   -9.49010970480476444210E-2,  1.71620901522208775349E-1,
    -3.04682672343198398683E-1,  6.76795274409476084995E-1};
const double I0_B[25] = {
    -7.23318048787475395456E-18, -4.83050448594418207126E-18, 4.46562142029675999901E-17, 3.46122286769746109310E-17,
    -2.82762398051658348494E-16, -3.42548561967721913462E-16, 1.77256013305652638360E-15, 3.81168066935262242075E-15,
    -9.55484669882830764870E-15, -4.15056934728722208663E-14, 1.54008621752140982691E-14, 3.85277838274214270114E-13,
    7.18012445138366623367E-13,  -1.79417853150680611778E-12, -1.32158118404477131188E-11, -3.14991652796324136454E-11,
    1.18891471078464383424E-11,  4.94060238822496958910E-10,  3.39623202570838634515E-9,  2.26666899049817806459E-8,
    2.04891858946906374183E-7,   2.89137052083475648297E-6,   6.88975834691682398426E-5,  3.36911647825569408990E-3,
    8.04490411014108831608E-1};

double i0(double x) {
    if (x < 0) x = -x;
    if (x <= 8.0) return std::exp(x) * chbevl(x / 2.0 - 2.0, I0_A, 30);
    return std::exp(x) * chbevl(32.0 / x - 2.0, I0_B, 25) / std::sqrt(x);
}

// numpy pairwise_sum_DOUBLE
double pairwise_sum(const double* a, size_t n) {
    if (n < 8) {
        double res = 0.0;
        for (size_t i = 0; i < n; ++i) res += a[i];
        return res;
    }
    if (n <= 128) {
        double r[8];
        for (int j = 0; j < 8; ++j) r[j] = a[j];
        size_t i;
        for (i = 8; i < n - (n % 8); i += 8)
            for (int j = 0; j < 8; ++j) r[j] += a[i + j];
        double res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) res += a[i];
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwise_sum(a, n2) + pairwise_sum(a + n2, n - n2);
}

double np_sinc(double x) {
    double y = kPi * (x == 0 ? 1.0e-20 : x);
    return std::sin(y) / y;
}

// firwin(numtaps, 1/max_rate, window=('kaiser', 5.0)) in float64
std::vector<double> firwin_kaiser5(int numtaps, double cutoff) {
    // cutoff / nyq with fs=2 -> nyq=1
    double right = cutoff / 1.0;
    double alpha = 0.5 * (numtaps - 1);
    std::vector<double> h(numtaps);
    for (int i = 0; i < numtaps; ++i) {
        double m = static_cast<double>(i) - alpha;
        double v = 0.0;
        v += right * np_sinc(right * m);
        v -= 0.0 * np_sinc(0.0 * m);
        h[i] = v;
    }
    // kaiser(M, 5.0, sym=True)
    const double beta = 5.0;
    double wa = (numtaps - 1) / 2.0;
    double den = i0(beta);
    for (int i = 0; i < numtaps; ++i) {
        double r = (static_cast<double>(i) - wa) / wa;
        double w = i0(beta * std::sqrt(1 - r * r)) / den;   // numpy ** 2.0 == square
        h[i] *= w;
    }
    // scale: left == 0 -> c = cos(pi*m*0) = 1; s = sum(h * c) (numpy: add.reduce -> pairwise)
    std::vector<double> hc(numtaps);
    for (int i = 0; i < numtaps; ++i) {
        double m = static_cast<double>(i) - alpha;
        hc[i] = h[i] * std::cos(kPi * m * 0.0);
    }
    double s = pairwise_sum(hc.data(), hc.size());
    for (auto& v : h) v /= s;
    return h;
}

struct Plan {
    int up, down, half_len;
    std::vector<float> h_trans_flip;   // _pad_h of the padded filter
    size_t len_h;                      // padded filter length
    int n_pre_remove;
};

int64_t output_len(int64_t len_h, int64_t in_len, int64_t up, int64_t down) {
    return (((in_len - 1) * up + len_h) - 1) / down + 1;
}

std::vector<float> make_filter(int up, int down) {
    int max_rate = std::max(up, down);
    int half_len = 10 * max_rate;
    auto hd = firwin_kaiser5(2 * half_len + 1, 1.0 / max_rate);
    std::vector<float> h(hd.size());
    for (size_t i = 0; i < hd.size(); ++i) h[i] = static_cast<float>(hd[i]);
    for (auto& v : h) v *= static_cast<float>(up);
    return h;
}

}  // namespace

std::vector<float> resample_poly_filter(int up, int down) {
    int g = std::gcd(up, down);
    return make_filter(up / g, down / g);
}

std::vector<float> resample_poly(const std::vector<float>& x, int channels, int up, int down) {
    int g = std::gcd(up, down);
    up /= g;
    down /= g;
    if (up == 1 && down == 1) return x;
    int64_t n_in = static_cast<int64_t>(x.size() / channels);
    int64_t n_out = n_in * up;
    n_out = n_out / down + (n_out % down ? 1 : 0);
    static std::mutex mu;
    static std::map<std::pair<int, int>, std::vector<float>> cache;
    std::vector<float> h;
    {
        std::lock_guard<std::mutex> lk(mu);
        auto it = cache.find({up, down});
        if (it == cache.end()) it = cache.emplace(std::make_pair(up, down), make_filter(up, down)).first;
        h = it->second;
    }
    int half_len = 10 * std::max(up, down);
    int64_t n_pre_pad = down - half_len % down;
    int64_t n_post_pad = 0;
    int64_t n_pre_remove = (half_len + n_pre_pad) / down;
    while (output_len(static_cast<int64_t>(h.size()) + n_pre_pad + n_post_pad, n_in, up, down) < n_out + n_pre_remove)
        ++n_post_pad;
    std::vector<float> hp(static_cast<size_t>(n_pre_pad), 0.0f);
    hp.insert(hp.end(), h.begin(), h.end());
    hp.resize(hp.size() + static_cast<size_t>(n_post_pad), 0.0f);
    // _pad_h: pad to a multiple of up, reshape(-1, up).T[:, ::-1].ravel()
    size_t hlen = hp.size();
    size_t padlen = hlen + ((up - hlen % up) % up);
    std::vector<float> hfull(padlen, 0.0f);
    std::copy(hp.begin(), hp.end(), hfull.begin());
    size_t rows = padlen / up;
    std::vector<float> htf(padlen);
    for (int ph = 0; ph < up; ++ph)
        for (size_t r = 0; r < rows; ++r) htf[ph * rows + r] = hfull[(rows - 1 - r) * up + ph];
    int64_t len_h = static_cast<int64_t>(hlen);
    int64_t len_out_full = output_len(len_h, n_in, up, down);
    int64_t h_per_phase = static_cast<int64_t>(padlen) / up;
    int64_t padded_len = n_in + h_per_phase - 1;
    std::vector<float> y(static_cast<size_t>(n_out) * channels, 0.0f);
    std::vector<float> out(static_cast<size_t>(len_out_full));
    std::vector<float> xc(static_cast<size_t>(n_in));
    for (int ch = 0; ch < channels; ++ch) {
        for (int64_t i = 0; i < n_in; ++i) xc[i] = x[static_cast<size_t>(i) * channels + ch];
        std::fill(out.begin(), out.end(), 0.0f);
        // _apply_impl, mode constant, cval 0 (zpad)
        int64_t x_idx = 0, y_idx = 0, t = 0;
        bool done = len_out_full == 0;
        while (!done && x_idx < n_in) {
            int64_t h_idx = t * h_per_phase;
            int64_t xci = x_idx - h_per_phase + 1;
            if (xci < 0) { h_idx -= xci; xci = 0; }
            for (; xci < x_idx + 1; ++xci) {
                out[y_idx] = out[y_idx] + xc[xci] * htf[h_idx];
                ++h_idx;
            }
            ++y_idx;
            if (y_idx >= len_out_full) { done = true; break; }
            t += down;
            x_idx += t / up;
            t = t % up;
        }
        while (!done && x_idx < padded_len) {
            int64_t h_idx = t * h_per_phase;
            int64_t xci = x_idx - h_per_phase + 1;
            for (; xci < x_idx + 1; ++xci) {
                float xv = (xci >= n_in || xci < 0) ? 0.0f : xc[xci];
                out[y_idx] += xv * htf[h_idx];
                ++h_idx;
            }
            ++y_idx;
            if (y_idx >= len_out_full) break;
            t += down;
            x_idx += t / up;
            t = t % up;
        }
        for (int64_t i = 0; i < n_out; ++i) y[static_cast<size_t>(i) * channels + ch] = out[static_cast<size_t>(n_pre_remove + i)];
    }
    return y;
}

static std::vector<float> chunked(const std::vector<float>& xf, int channels, int in_rate, int target_rate) {
    int g = std::gcd(in_rate, target_rate);
    int up = target_rate / g, down = in_rate / g;
    size_t chunk_in = static_cast<size_t>(down) * 16000;
    size_t frames = xf.size() / channels;
    std::vector<float> out;
    for (size_t i = 0; i < frames; i += chunk_in) {
        size_t n = std::min(chunk_in, frames - i);
        std::vector<float> c(xf.begin() + i * channels, xf.begin() + (i + n) * channels);
        auto r = resample_poly(c, channels, up, down);
        out.insert(out.end(), r.begin(), r.end());
    }
    return out;
}

std::vector<int16_t> to_pcm16_32k(const std::vector<int16_t>& pcm, int channels, int in_rate, int target_rate, int* out_rate) {
    if (in_rate == target_rate || target_rate == 0) {
        *out_rate = in_rate;
        size_t frames = pcm.size() / channels;
        return std::vector<int16_t>(pcm.begin(), pcm.begin() + frames * channels);
    }
    *out_rate = target_rate;
    std::vector<float> xf(pcm.size());
    for (size_t i = 0; i < pcm.size(); ++i) xf[i] = static_cast<float>(pcm[i]);
    auto r = chunked(xf, channels, in_rate, target_rate);
    std::vector<int16_t> o(r.size());
    for (size_t i = 0; i < r.size(); ++i) {
        float v = std::clamp(r[i], -32768.0f, 32767.0f);
        o[i] = static_cast<int16_t>(v);   // numpy astype(int16): truncation toward zero
    }
    return o;
}

std::vector<float> to_float_for_ogg(const std::vector<int16_t>& pcm, int channels, int in_rate, int target_rate) {
    std::vector<float> xf(pcm.size());
    for (size_t i = 0; i < pcm.size(); ++i) xf[i] = static_cast<float>(pcm[i]) / 32768.0f;
    if (in_rate == target_rate) return xf;
    return chunked(xf, channels, in_rate, target_rate);
}

}  // namespace pop::audio
