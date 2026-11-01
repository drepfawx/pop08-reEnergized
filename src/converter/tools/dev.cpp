// pop2k8dev -- developer commands used to validate the C++ converter against the Python tools
// (byte-exact comparisons, codec tests). End users run reEnergized-cli (tools/main.cpp).
#include "shaders/shadergen.hpp"
#include "shaders/bank.hpp"
#include <set>
#include <chrono>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include <thread>

#include "core/bundle.hpp"
#include "core/codecs.hpp"
#include "core/converter.hpp"
#include "core/forge.hpp"
#include "core/forge_write.hpp"
#include "core/resources.hpp"
#include "core/xenon_texture.hpp"
#include "audio/atrac3.hpp"
#include "audio/xma.hpp"
#include "audio/resample.hpp"
#include "audio/vorbis.hpp"
#include "sb/sb.hpp"
#include "sb/products.hpp"

using namespace pop;

static uint32_t be32(const uint8_t* b) { return (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | b[3]; }
static uint16_t be16(const uint8_t* b) { return static_cast<uint16_t>((b[0] << 8) | b[1]); }

// ---- tiny DXT decoder, for comparing two encodings of the same image ------------------------------
static void dxt_color(const uint8_t* b, bool dxt1, uint8_t out[16][4]) {
    uint16_t c0 = uint16_t(b[0] | (b[1] << 8)), c1 = uint16_t(b[2] | (b[3] << 8));
    int col[4][3];
    auto expand = [](uint16_t c, int* o) { o[0] = ((c >> 11) & 31) * 255 / 31; o[1] = ((c >> 5) & 63) * 255 / 63; o[2] = (c & 31) * 255 / 31; };
    expand(c0, col[0]); expand(c1, col[1]);
    for (int k = 0; k < 3; ++k) {
        if (c0 > c1 || !dxt1) { col[2][k] = (2 * col[0][k] + col[1][k]) / 3; col[3][k] = (col[0][k] + 2 * col[1][k]) / 3; }
        else { col[2][k] = (col[0][k] + col[1][k]) / 2; col[3][k] = 0; }
    }
    uint32_t idx = uint32_t(b[4]) | (uint32_t(b[5]) << 8) | (uint32_t(b[6]) << 16) | (uint32_t(b[7]) << 24);
    for (int p = 0; p < 16; ++p) {
        int i = (idx >> (2 * p)) & 3;
        out[p][0] = uint8_t(col[i][0]); out[p][1] = uint8_t(col[i][1]); out[p][2] = uint8_t(col[i][2]); out[p][3] = 255;
        if (dxt1 && c0 <= c1 && i == 3) out[p][3] = 0;
    }
}
// decode one block (fmt 18 DXT1 / 19 DXT3 / 20 DXT5) to 16 RGBA texels
static void dxt_block(uint32_t fmt, const uint8_t* b, uint8_t out[16][4]) {
    if (fmt == 18) { dxt_color(b, true, out); return; }
    dxt_color(b + 8, false, out);
    if (fmt == 19) {
        for (int p = 0; p < 16; ++p) out[p][3] = uint8_t(((b[p / 2] >> ((p & 1) * 4)) & 15) * 17);
    } else {
        int a[8]; a[0] = b[0]; a[1] = b[1];
        if (a[0] > a[1]) for (int k = 1; k < 7; ++k) a[k + 1] = ((7 - k) * a[0] + k * a[1]) / 7;
        else { for (int k = 1; k < 5; ++k) a[k + 1] = ((5 - k) * a[0] + k * a[1]) / 5; a[6] = 0; a[7] = 255; }
        uint64_t bits = 0;
        for (int k = 0; k < 6; ++k) bits |= uint64_t(b[2 + k]) << (8 * k);
        for (int p = 0; p < 16; ++p) out[p][3] = uint8_t(a[(bits >> (3 * p)) & 7]);
    }
}
// mean absolute RGBA error between two encodings of `blocks` blocks
static double dxt_mae(uint32_t fmt, const uint8_t* a, const uint8_t* b, size_t blocks) {
    const size_t bs = fmt == 18 ? 8 : 16;
    double sum = 0;
    for (size_t i = 0; i < blocks; ++i) {
        uint8_t x[16][4], y[16][4];
        dxt_block(fmt, a + i * bs, x); dxt_block(fmt, b + i * bs, y);
        for (int p = 0; p < 16; ++p) for (int c = 0; c < 4; ++c) sum += std::abs(int(x[p][c]) - int(y[p][c]));
    }
    return blocks ? sum / (double(blocks) * 64.0) : 0;
}

static bool is_x360(const std::string& path) {
    std::string l;
    for (char ch : std::filesystem::path(path).filename().string()) l.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    return l.find("data360") != std::string::npos;
}

static bool is_be(const std::string& path) {
    if (const char* e = std::getenv("POP2K8_ENDIAN")) return std::string(e) == "be";   // override: be | le
    std::string l;
    for (char ch : path) l.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    return l.find("dataps3") != std::string::npos || l.find("data360") != std::string::npos;
}

static int usage() {
    std::fprintf(stderr,
        "usage:\n"
        "  pop2k8conv list <forge>\n"
        "  pop2k8conv dump <forge> <outdir>     per bundle: <idx>.tbl, <idx>.body, <idx>.sec (re-encoded LE sections)\n"
        "  pop2k8conv encode <infile> <outfile> LZSS-encode one block\n");
    return 2;
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3) return usage();
    std::string cmd = argv[1];
    try {
        auto t0 = std::chrono::steady_clock::now();
        if (cmd == "build") {
            sb::Inputs in;
            for (int i = 2; i + 1 < argc; i += 2) {
                std::string k = argv[i], v = argv[i + 1];
                if (k == "--ps3") in.ps3_dlc_dir = v;
                else if (k == "--retail") in.retail_dir = v;
                else if (k == "--out") in.out_dir = v;
                else if (k == "--ps3-base") in.ps3_base_dir = v;
                else if (k == "--dev-products") in.dev_products = v;
                else if (k == "--check-products") { in.dev_products = v; in.check_products = true; }
                else if (k == "--threads") in.threads = std::stoi(v);
                else return usage();
            }
            if (in.ps3_dlc_dir.empty() || in.retail_dir.empty() || in.out_dir.empty()) return usage();
            return sb::build_all(in);
        } else if (cmd == "list") {
            ForgeFile f(argv[2]);
            std::printf("version=%u count=%u index=%#llx\n", f.version(), f.count(), (unsigned long long)f.index_off());
            for (auto& e : f.entries())
                if (e.has_name)
                    std::printf("%zu\t%016llx\t%#llx\t%llu\t%s\n", e.idx, (unsigned long long)e.uid,
                                (unsigned long long)e.offset, (unsigned long long)e.size, e.name.c_str());
        } else if (cmd == "dump" && argc >= 4) {
            ForgeFile f(argv[2]);
            bool be = is_be(argv[2]);
            std::string out = argv[3];
            int ok = 0, bad = 0;
            for (auto& e : f.entries()) {
                if (!e.has_name) continue;
                try {
                    Bundle b = parse_bundle(f.read_resource(e), be);
                    std::string stem = out + "/" + std::to_string(e.idx);
                    write_file(stem + ".tbl", b.table.data);
                    write_file(stem + ".body", b.body.data);
                    Bytes s = build_section(b.table.ver, b.table.comptype, b.table.data.data(), b.table.data.size());
                    Bytes s2 = build_section(b.body.ver, b.body.comptype, b.body.data.data(), b.body.data.size());
                    s.insert(s.end(), s2.begin(), s2.end());
                    write_file(stem + ".sec", s);
                    ++ok;
                } catch (const std::exception& ex) {
                    std::fprintf(stderr, "%zu %s: %s\n", e.idx, e.name.c_str(), ex.what());
                    ++bad;
                }
            }
            std::printf("bundles ok=%d failed=%d\n", ok, bad);
        } else if (cmd == "cmpres" && argc >= 4) {
            // convert every non-SoundBao resource of a PS3 forge; byte-compare with a PC forge
            ForgeFile ps(argv[2]), pc(argv[3]);
            std::vector<const ForgeEntry*> jobs;
            for (auto& e : ps.entries()) if (e.has_name) jobs.push_back(&e);
            std::atomic<size_t> next{0};
            std::mutex mu;
            size_t same = 0, diff = 0, total = 0;
            auto work = [&]() {
                for (;;) {
                    size_t j = next++;
                    if (j >= jobs.size()) return;
                    const ForgeEntry& e = *jobs[j];
                    const ForgeEntry* pe = e.idx < pc.entries().size() ? &pc.entries()[e.idx] : nullptr;
                    try {
                        Bundle b = parse_bundle(ps.read_resource(e), true);
                        Bundle q = parse_bundle(pc.read_resource(*pe), false);
                        auto rs = list_resources(b, true), qs = list_resources(q, false);
                        std::vector<const ResInfo*> a, c;
                        for (auto& r : rs) if (r.typehash != kSoundBaoTh) a.push_back(&r);
                        for (auto& r : qs) if (r.typehash != kSoundBaoTh) c.push_back(&r);
                        size_t ls = 0, ld = 0;
                        std::string msg;
                        for (size_t k = 0; k < a.size() && k < c.size(); ++k) {
                            const ResInfo& r = *a[k];
                            std::optional<Bytes> conv;
                            if (r.typehash) conv = convert_resource(b.body.data, r.body_off, r.size, true, r.name, nullptr, is_x360(argv[2]));
                            Bytes got = conv ? *conv
                                             : Bytes(b.body.data.begin() + r.body_off, b.body.data.begin() + r.body_off + r.size);
                            const ResInfo& w = *c[k];
                            bool eq = w.size == got.size() && r.hash == w.hash &&
                                      std::memcmp(q.body.data.data() + w.body_off, got.data(), got.size()) == 0;
                            if (eq) ++ls;
                            else {
                                ++ld;
                                if (ld <= 5) {
                                    char t[512];
                                    std::snprintf(t, sizeof t, "  DIFF %s #%zu %s th=%08x size ps3=%u got=%zu want=%u\n",
                                                  e.name.c_str(), r.i, r.name.c_str(), r.typehash.value_or(0), r.size,
                                                  got.size(), w.size);
                                    msg += t;
                                }
                            }
                        }
                        if (a.size() != c.size()) {
                            char t[256];
                            std::snprintf(t, sizeof t, "  COUNT %s: ps3 %zu non-audio, pc %zu\n", e.name.c_str(), a.size(), c.size());
                            msg += t;
                        }
                        std::lock_guard<std::mutex> lk(mu);
                        same += ls; diff += ld; total += a.size();
                        std::fputs(msg.c_str(), stdout);
                    } catch (const std::exception& ex) {
                        std::lock_guard<std::mutex> lk(mu);
                        std::printf("  bundle %s: %s\n", e.name.c_str(), ex.what());
                    }
                }
            };
            std::vector<std::thread> th;
            unsigned nt = std::max(1u, std::thread::hardware_concurrency());
            for (unsigned i = 0; i < nt; ++i) th.emplace_back(work);
            for (auto& t : th) t.join();
            std::printf("non-audio resources: %zu identical, %zu different (of %zu)\n", same, diff, total);
        } else if (cmd == "cmpsb" && argc >= 4) {
            // SoundBao framing check: rebuild every PS3 SoundBao resource with the DEPLOYED blobs
            // spliced in; compare with the deployed resource (deps masked separately).
            ForgeFile ps(argv[2]), pc(argv[3]);
            std::map<std::string, size_t> cat;
            std::mutex mu;
            std::vector<const ForgeEntry*> jobs;
            for (auto& e : ps.entries()) if (e.has_name) jobs.push_back(&e);
            std::atomic<size_t> next{0};
            auto blobs_of = [](const Bytes& body, size_t off, bool be) {
                std::vector<std::pair<size_t, Bytes>> got;   // (pos, blob)
                Converter c(body.data(), body.size(), be);
                c.p = off;
                c.soundbao_hook = [&](Converter& cv, uint32_t size) {
                    bool dup = false;
                    for (auto& g : got) if (g.first == cv.p) dup = true;
                    if (!dup) {
                        size_t e2 = std::min<size_t>(cv.p + size, body.size());
                        got.push_back({cv.p, Bytes(body.begin() + cv.p, body.begin() + e2)});
                    }
                    cv.emit_raw(size);
                };
                try { c.parse_node(); } catch (...) {}
                std::sort(got.begin(), got.end(), [](auto& x, auto& y) { return x.first < y.first; });
                std::vector<Bytes> r;
                for (auto& g : got) r.push_back(std::move(g.second));
                return r;
            };
            auto work = [&]() {
                for (;;) {
                    size_t j = next++;
                    if (j >= jobs.size()) return;
                    const ForgeEntry& e = *jobs[j];
                    try {
                        Bundle b = parse_bundle(ps.read_resource(e), true);
                        Bundle q = parse_bundle(pc.read_resource(pc.entries()[e.idx]), false);
                        auto rs = list_resources(b, true), qs = list_resources(q, false);
                        std::map<std::pair<std::string, int>, const ResInfo*> dep;
                        std::map<std::string, int> occ;
                        for (auto& w : qs) if (w.typehash == kSoundBaoTh) dep[{w.name, ++occ[w.name]}] = &w;
                        occ.clear();
                        std::map<std::string, size_t> local;
                        std::string msg;
                        for (auto& r : rs) {
                            if (r.typehash != kSoundBaoTh) continue;
                            auto it = dep.find({r.name, ++occ[r.name]});
                            if (it == dep.end()) { ++local["ps3_not_deployed"]; continue; }
                            const ResInfo& w = *it->second;
                            Bytes want(q.body.data.begin() + w.body_off, q.body.data.begin() + w.body_off + w.size);
                            auto nb = blobs_of(q.body.data, w.body_off, false);
                            size_t k = 0;
                            bool bad = false;
                            auto hook = [&](Converter& cv, uint32_t size) {
                                if (k >= nb.size()) { bad = true; cv.emit_raw(size); return; }
                                const Bytes& blob = nb[k++];
                                set32(cv.out, cv.out.size() - 4, static_cast<uint32_t>(blob.size()));
                                cv.out.insert(cv.out.end(), blob.begin(), blob.end());
                                cv.p += size;
                                cv.blob_shrink -= static_cast<int64_t>(blob.size()) - static_cast<int64_t>(size);
                            };
                            auto got = convert_resource(b.body.data, r.body_off, r.size, true, r.name, hook);
                            std::string c2;
                            if (!got) c2 = "none";
                            else if (bad || k != nb.size()) c2 = "blobcount";
                            else if (*got == want) c2 = "exact";
                            else if (got->size() == want.size()) {
                                size_t d = 0, first = 0;
                                for (size_t i = 0; i < want.size(); ++i) if ((*got)[i] != want[i]) { if (!d) first = i; ++d; }
                                c2 = "samesize_diff";
                                if (local[c2] < 3) {
                                    char t[256];
                                    std::snprintf(t, sizeof t, "  %s %s: %zu bytes differ, first at %#zx\n", e.name.c_str(), r.name.c_str(), d, first);
                                    msg += t;
                                }
                            } else {
                                c2 = "size_diff";
                                if (local[c2] < 3) {
                                    char t[256];
                                    std::snprintf(t, sizeof t, "  %s %s: got %zu want %zu\n", e.name.c_str(), r.name.c_str(), got->size(), want.size());
                                    msg += t;
                                }
                            }
                            ++local[c2];
                        }
                        std::lock_guard<std::mutex> lk(mu);
                        for (auto& [kk, v] : local) cat[kk] += v;
                        std::fputs(msg.c_str(), stdout);
                    } catch (const std::exception& ex) {
                        std::lock_guard<std::mutex> lk(mu);
                        std::printf("  bundle %s: %s\n", e.name.c_str(), ex.what());
                    }
                }
            };
            std::vector<std::thread> th;
            for (unsigned i = 0; i < std::max(1u, std::thread::hardware_concurrency()); ++i) th.emplace_back(work);
            for (auto& t : th) t.join();
            for (auto& [kk, v] : cat) std::printf("%-20s %zu\n", kk.c_str(), v);
        } else if (cmd == "at3test" && argc >= 3) {
            // at3test <dir>: caseNN.rec/.comp/.pcm from at3dump.py; compare with vgmstream's PCM
            for (int k = 0; k < 100; ++k) {
                char nm[64];
                std::snprintf(nm, sizeof nm, "/case%02d", k);
                std::string base = std::string(argv[2]) + nm;
                Bytes rec, comp, ref;
                try { rec = read_file(base + ".rec"); comp = read_file(base + ".comp"); ref = read_file(base + ".pcm"); }
                catch (...) { break; }
                uint32_t ch = rd32(rec, 0x6c, true), mode = rd32(rec, 0xa0, true), ns = rd32(rec, 0x7c, true);
                uint32_t loopf = rd32(rec, 0x5c, true);
                static const int bt[3] = {0x60, 0x98, 0xC0};
                int ba = bt[mode] * static_cast<int>(ch);
                uint32_t le = rd32(rec, 0x84, true) + ns, rate = rd32(rec, 0x74, true);
                auto pcm = audio::atrac3_render(comp.data() + 0x28, comp.size() - 0x28, static_cast<int>(ch), ba,
                                                ba == 0x60 * static_cast<int>(ch) && ch > 1, ns, loopf != 0, ns, le, rate);
                write_file(base + ".got", Bytes(reinterpret_cast<const uint8_t*>(pcm.data()),
                                                reinterpret_cast<const uint8_t*>(pcm.data()) + pcm.size() * 2));
                size_t nsmp = std::min(pcm.size(), ref.size() / 2), exact = 0, off1 = 0, worse = 0;
                int maxd = 0;
                for (size_t i = 0; i < nsmp; ++i) {
                    int a = pcm[i], b = static_cast<int16_t>(ref[2 * i] | (ref[2 * i + 1] << 8));
                    int d = std::abs(a - b);
                    if (d == 0) ++exact; else if (d == 1) ++off1; else ++worse;
                    maxd = std::max(maxd, d);
                }
                std::printf("case%02d ch=%u mode=%u loop=%u samples got=%zu ref=%zu  exact=%zu +-1=%zu worse=%zu maxdiff=%d\n", k, ch,
                            mode, loopf, pcm.size() / ch, ref.size() / 2 / ch, exact, off1, worse, maxd);
            }
        } else if (cmd == "cmpforge" && argc >= 4) {
            // cmpforge <a> <b>: two PC (LE) forges, per bundle / per resource
            ForgeFile A(argv[2]), Bf(argv[3]);
            size_t n = std::min(A.entries().size(), Bf.entries().size());
            std::map<std::string, size_t> cat;
            int shown = 0;
            for (size_t i = 0; i < n; ++i) {
                const auto& ea = A.entries()[i];
                const auto& eb = Bf.entries()[i];
                if (!ea.has_name) continue;
                Bytes ra = A.read_resource(ea), rb = Bf.read_resource(eb);
                if (ra == rb) { ++cat["bundle_identical"]; continue; }
                Bundle ba, bb;
                try { ba = parse_bundle(ra, false); bb = parse_bundle(rb, false); } catch (...) { ++cat["bundle_unparsable_diff"]; continue; }
                if (std::memcmp(ra.data(), rb.data(), 0x187) != 0) ++cat["bundle_header_diff"];
                auto xa = list_resources(ba, false), xb = list_resources(bb, false);
                if (xa.size() != xb.size()) {
                    ++cat["bundle_rescount_diff"];
                    if (shown++ < 20) std::printf("%s: resource count %zu vs %zu\n", ea.name.c_str(), xa.size(), xb.size());
                }
                for (size_t k = 0; k < std::min(xa.size(), xb.size()); ++k) {
                    const auto& p = xa[k];
                    const auto& q = xb[k];
                    bool same = p.size == q.size && p.hash == q.hash &&
                                std::memcmp(ba.body.data.data() + p.body_off, bb.body.data.data() + q.body_off, p.size) == 0;
                    if (same) { ++cat["res_identical"]; continue; }
                    std::string key = (p.typehash == kSoundBaoTh ? "sb_" : "res_") + std::string(p.size == q.size ? "samesize" : "size") + "_diff";
                    ++cat[key];
                    if (shown++ < 40) {
                        size_t first = 0;
                        for (size_t z = 0; z < std::min(p.size, q.size); ++z)
                            if (ba.body.data[p.body_off + z] != bb.body.data[q.body_off + z]) { first = z; break; }
                        std::printf("%s #%zu %s / %s th=%08x size %u vs %u hash %08x vs %08x first diff %#zx\n", ea.name.c_str(), k,
                                    p.name.c_str(), q.name.c_str(), p.typehash.value_or(0), p.size, q.size, p.hash, q.hash, first);
                    }
                }
            }
            for (auto& [k, v] : cat) std::printf("%-24s %zu\n", k.c_str(), v);
        } else if (cmd == "rstest" && argc >= 7) {
            // rstest <in.f32> <channels> <up> <down> <out.f32>
            Bytes in = read_file(argv[2]);
            std::vector<float> x(in.size() / 4);
            std::memcpy(x.data(), in.data(), x.size() * 4);
            auto y = audio::resample_poly(x, std::stoi(argv[3]), std::stoi(argv[4]), std::stoi(argv[5]));
            write_file(argv[6], Bytes(reinterpret_cast<uint8_t*>(y.data()), reinterpret_cast<uint8_t*>(y.data()) + y.size() * 4));
        } else if (cmd == "vorbistest" && argc >= 7) {
            // vorbistest <in.f32> <channels> <rate> <serial hex> <out.ogg>
            Bytes in = read_file(argv[2]);
            std::vector<float> x(in.size() / 4);
            std::memcpy(x.data(), in.data(), x.size() * 4);
            Bytes o = audio::vorbis_encode(x, std::stoi(argv[3]), std::stoi(argv[4]), static_cast<uint32_t>(std::stoul(argv[5], nullptr, 16)), 32768);
            write_file(argv[6], o);
            auto info = audio::ogg_info(o.data(), o.size());
            if (info) std::printf("ogg: %d ch %d Hz %llu frames %zu bytes\n", info->channels, info->rate, (unsigned long long)info->frames, o.size());
        } else if (cmd == "layertest" && argc >= 5) {
            // layertest <ps3 layer record> <ps3 container (0x28 hdr + 00100009...)> <out prefix>
            auto layers = sb::debug_decode_layers(read_file(argv[2]), read_file(argv[3]));
            for (size_t k = 0; k < layers.size(); ++k)
                write_file(std::string(argv[4]) + std::to_string(k) + ".pcm",
                           Bytes(reinterpret_cast<uint8_t*>(layers[k].data()), reinterpret_cast<uint8_t*>(layers[k].data()) + layers[k].size() * 2));
            std::printf("%zu layers\n", layers.size());
        } else if (cmd == "census") {
            // per resource typehash: count / total bytes / how many the serialized walk converts cleanly
            ForgeFile f(argv[2]);
            bool be = is_be(argv[2]);
            struct Agg { size_t n = 0, bytes = 0, conv = 0, none = 0; std::string sample; };
            std::map<uint32_t, Agg> agg;
            const Schema& S = Schema::get();
            for (auto& e : f.entries()) {
                if (!e.has_name) continue;
                try {
                    Bundle b = parse_bundle(f.read_resource(e), be);
                    std::printf("bundle %s: %zu resources, layout %s, body %zu\n", e.name.c_str(), b.entries.size(),
                                b.table_layout.c_str(), b.body.data.size());
                    for (auto& r : list_resources(b, be)) {
                        uint32_t th = r.typehash ? *r.typehash : 0;
                        Agg& a = agg[th];
                        ++a.n; a.bytes += r.size;
                        if (a.sample.empty()) a.sample = r.name;
                        if (S.has(th)) {
                            auto c = convert_resource(b.body.data, r.body_off, r.size, be, r.name);
                            if (c && c->size() == r.size) ++a.conv; else ++a.none;
                        }
                    }
                } catch (const std::exception& ex) {
                    std::printf("bundle %s: %s\n", e.name.c_str(), ex.what());
                }
            }
            for (auto& [th, a] : agg)
                std::printf("%08x\t%s\tn=%zu\tbytes=%zu\tsamesize=%zu\tother=%zu\t%s\n", th, S.has(th) ? "schema" : "-",
                            a.n, a.bytes, a.conv, a.none, a.sample.c_str());
        } else if (cmd == "grep" && argc >= 4) {
            // grep <text> <forge or folder>...: every resource containing the text (ASCII,
            // UTF-16LE, UTF-16BE), decoded bundles searched in parallel
            std::string text = argv[2];
            std::vector<std::pair<std::string, Bytes>> pats;
            pats.push_back({"ascii", Bytes(text.begin(), text.end())});
            Bytes le, bev;
            for (char ch : text) { le.push_back(static_cast<uint8_t>(ch)); le.push_back(0); bev.push_back(0); bev.push_back(static_cast<uint8_t>(ch)); }
            pats.push_back({"utf16le", le});
            pats.push_back({"utf16be", bev});
            std::vector<std::string> files;
            for (int i = 3; i < argc; ++i) {
                std::filesystem::path p(argv[i]);
                if (std::filesystem::is_directory(p)) {
                    for (auto& de : std::filesystem::directory_iterator(p))
                        if (de.path().extension() == ".forge") files.push_back(de.path().string());
                } else {
                    files.push_back(p.string());
                }
            }
            std::sort(files.begin(), files.end());
            std::mutex mu;
            size_t hits = 0;
            for (auto& fn : files) {
                ForgeFile fo(fn, true);
                bool be = is_be(fn);
                std::vector<const ForgeEntry*> ents;
                for (auto& e : fo.entries()) if (e.has_name && e.offset) ents.push_back(&e);
                std::atomic<size_t> next{0};
                auto work = [&]() {
                    for (;;) {
                        size_t j = next++;
                        if (j >= ents.size()) return;
                        const ForgeEntry& e = *ents[j];
                        Bytes raw = fo.read_resource(e);
                        Bundle b;
                        try { b = parse_bundle(raw, be); } catch (...) {
                            for (auto& [kind, pat] : pats) {
                                auto it = std::search(raw.begin(), raw.end(), pat.begin(), pat.end());
                                if (it != raw.end()) {
                                    std::lock_guard<std::mutex> lk(mu);
                                    ++hits;
                                    std::printf("%s | %s | (raw entry) +%#zx | %s\n", std::filesystem::path(fn).filename().string().c_str(),
                                                e.name.c_str(), static_cast<size_t>(it - raw.begin()), kind.c_str());
                                }
                            }
                            continue;
                        }
                        const Bytes& body = b.body.data;
                        auto rs = list_resources(b, be);
                        for (auto& [kind, pat] : pats) {
                            auto it = body.begin();
                            while ((it = std::search(it, body.end(), pat.begin(), pat.end())) != body.end()) {
                                size_t off = static_cast<size_t>(it - body.begin());
                                const ResInfo* r = nullptr;
                                for (auto& x : rs) if (x.body_off <= off && off < x.body_off + x.size) { r = &x; break; }
                                std::lock_guard<std::mutex> lk(mu);
                                ++hits;
                                std::printf("%s | %s | %s th=%08x +%#zx size %u | %s\n", std::filesystem::path(fn).filename().string().c_str(),
                                            e.name.c_str(), r ? r->name.c_str() : "?", r ? r->typehash.value_or(0) : 0,
                                            r ? off - r->body_off : off, r ? r->size : 0, kind.c_str());
                                it = r ? body.begin() + r->body_off + r->size : it + 1;   // one hit per resource
                            }
                        }
                    }
                };
                std::vector<std::thread> th;
                for (unsigned i = 0; i < std::max(1u, std::thread::hardware_concurrency()); ++i) th.emplace_back(work);
                for (auto& t : th) t.join();
            }
            std::printf("%zu hits in %zu forges\n", hits, files.size());
        } else if (cmd == "dumpres" && argc >= 6) {
            // dumpres <ps3forge> <bundle> <resource index> <out>
            ForgeFile ps(argv[2]);
            const ForgeEntry* e = ps.find(argv[3]);
            if (!e) throw FormatError("no such bundle");
            Bundle b = parse_bundle(ps.read_resource(*e), true);
            auto rs = list_resources(b, true);
            const ResInfo& r = rs.at(std::stoul(argv[4]));
            auto conv = convert_resource(b.body.data, r.body_off, r.size, true, r.name, nullptr, is_x360(argv[2]));
            write_file(argv[5], conv ? *conv : Bytes());
            std::printf("%s th=%08x size=%u -> %s %zu\n", r.name.c_str(), r.typehash.value_or(0), r.size,
                        conv ? "converted" : "None", conv ? conv->size() : 0);
        } else if (cmd == "texcensus") {
            // texcensus <forge> : one line per TextureMap: name, then the platform texture header summary
            ForgeFile ff(argv[2]);
            bool be = is_be(argv[2]);
            std::string base = std::filesystem::path(argv[2]).filename().string();
            for (char& ch : base) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            const bool x360 = base.find("data360") != std::string::npos;
            for (auto& e : ff.entries()) {
                if (!e.has_name) continue;
                Bundle b;
                try { b = parse_bundle(ff.read_resource(e), be); } catch (...) { continue; }
                for (auto& r : list_resources(b, be)) {
                    if (r.typehash.value_or(0) != 0xa2b7e917) continue;
                    const uint8_t* s = b.body.data.data() + r.body_off;
                    size_t n = r.size, ctm = 0;
                    for (size_t k = 0; k + 8 < n; ++k)
                        if (s[k] == 0x13 && s[k + 1] == 0x23 && s[k + 2] == 0x7f && s[k + 3] == 0xe9) { ctm = k; break; }
                    if (!ctm) continue;
                    uint32_t len = be32(s + ctm + 4);
                    const uint8_t* h = s + ctm + 8;
                    if (x360) {
                        uint32_t d0 = be32(h + 32), d1 = be32(h + 36), d2 = be32(h + 40), d3 = be32(h + 44), d4 = be32(h + 48), d5 = be32(h + 52);
                        std::printf("%s\t%s\tfmt=%u\tend=%u\ttiled=%u\t%ux%u\tpitch=%u\tdata=%u\td3=%08x d4=%08x d5=%08x\tD0=%08x\n",
                                    e.name.c_str(), r.name.c_str(), d1 & 63, (d1 >> 6) & 3, d0 >> 31, (d2 & 0x1fff) + 1,
                                    ((d2 >> 13) & 0x1fff) + 1, ((d0 >> 22) & 0x1ff) * 32, len - 84, d3, d4, d5, d0);
                    } else {
                        std::printf("%s\t%s\tfmt=%02x\tmips=%u\tcube=%u\t%ux%u\tdata=%u\n", e.name.c_str(), r.name.c_str(), h[4], h[5], h[7],
                                    be16(h + 12), be16(h + 14), len - 80);
                    }
                }
            }
        } else if (cmd == "texcmp" && argc >= 4) {
            // texcmp <x360 forge> <ps3 forge> : convert every X360 TextureMap and compare with the PS3 texels
            ForgeFile xf(argv[2]), pf(argv[3]);
            struct Tx { Bytes blob; std::string key; };
            auto grab = [&](ForgeFile& ff, std::map<std::string, Bytes>& out) {
                for (auto& e : ff.entries()) {
                    if (!e.has_name) continue;
                    Bundle b;
                    try { b = parse_bundle(ff.read_resource(e), true); } catch (...) { continue; }
                    for (auto& r : list_resources(b, true)) {
                        if (r.typehash.value_or(0) != 0xa2b7e917) continue;
                        const uint8_t* s = b.body.data.data() + r.body_off;
                        for (size_t k = 0; k + 8 < r.size; ++k)
                            if (s[k] == 0x13 && s[k + 1] == 0x23 && s[k + 2] == 0x7f && s[k + 3] == 0xe9) {
                                uint32_t len = be32(s + k + 4);
                                if (k + 8 + len <= r.size) out[e.name + "|" + r.name] = Bytes(s + k + 8, s + k + 8 + len);
                                break;
                            }
                    }
                }
            };
            std::map<std::string, Bytes> xm, pm;
            grab(xf, xm); grab(pf, pm);
            size_t n = 0, sizebad = 0, unsup = 0, good = 0, partial = 0, bad = 0;
            std::map<std::string, std::pair<size_t, size_t>> byclass;   // class -> (ok, total)
            std::map<std::string, size_t> unsup_by;
            for (auto& [key, xb] : xm) {
                auto it = pm.find(key);
                if (it == pm.end()) continue;
                ++n;
                const Bytes& pb = it->second;
                XenonTexInfo ti;
                std::vector<size_t> lv;
                auto out = xenon_texture_to_pc(xb.data(), xb.size(), &ti, &lv);
                char cls[64];
                std::snprintf(cls, sizeof cls, "fmt%u %ux%u m%u", ti.fmt, ti.width, ti.height, ti.mips);
                auto& bc = byclass[cls];
                ++bc.second;
                if (!out) { ++unsup; char u[64]; std::snprintf(u, sizeof u, "unsupported: fmt %u dim %u tiled %d", ti.fmt, ti.dimension, int(ti.tiled)); ++unsup_by[u]; continue; }
                if (pb.size() < 80 || out->size() > pb.size() - 80 || pb.size() - 80 - out->size() > 512) {   // PS3 pads the tail
                    ++sizebad;
                    if (sizebad <= 10) std::printf("size mismatch %s [%s]: x360->%zu ps3 %zu\n", key.c_str(), cls, out->size(), pb.size() - 80);
                    continue;
                }
                // per-level error: decoded image difference for DXT, byte difference otherwise
                const bool dxt = ti.fmt >= 18;
                const size_t bs = ti.fmt == 18 ? 8 : 16;
                std::vector<double> lerr;
                {
                    size_t o2 = 0;
                    for (size_t l = 0; l < lv.size(); ++l) {
                        double e;
                        if (dxt) e = dxt_mae(ti.fmt, out->data() + o2, pb.data() + 80 + o2, lv[l] / bs);
                        else {
                            size_t df = 0;
                            for (size_t i = 0; i < lv[l]; ++i) df += (*out)[o2 + i] != pb[80 + o2 + i];
                            e = 100.0 * double(df) / double(lv[l]);
                        }
                        lerr.push_back(e);
                        o2 += lv[l];
                    }
                }
                if (const char* wn = std::getenv("TEXCMP_NAME"); wn && key.find(wn) != std::string::npos) {
                    std::printf("%s [%s]\n", key.c_str(), cls);
                    for (size_t l = 0; l < lv.size(); ++l) std::printf("  level %zu: %zu bytes, err %.2f\n", l, lv[l], lerr[l]);
                }
                double worst = 0;
                for (size_t l = 0; l < lerr.size(); ++l)
                    if (std::max(1u, ti.width >> (l % ti.mips)) * std::max(1u, ti.height >> (l % ti.mips)) >= 64 || l % ti.mips == 0) worst = std::max(worst, lerr[l]);   // tiny levels are encoded differently per platform
                double ratio = lerr.empty() ? 0 : lerr[0];   // base level error
                if (worst <= 12.0) {
                    ++good; ++bc.first;
                    if (const char* ed = std::getenv("TEXCMP_EXPORT")) {
                        // DDS with the full mip chain
                        Bytes dds(128, 0);
                        auto w32 = [&](size_t o, uint32_t v) { for (int k = 0; k < 4; ++k) dds[o + k] = uint8_t(v >> (8 * k)); };
                        std::memcpy(&dds[0], "DDS ", 4);
                        w32(4, 124); w32(8, 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | (dxt ? 0x80000 : 0x8));
                        w32(12, ti.height); w32(16, ti.width); w32(20, dxt ? uint32_t(lv[0]) : ti.width); w32(28, ti.mips);
                        w32(76, 32);
                        if (dxt) { w32(80, 4); std::memcpy(&dds[84], ti.fmt == 18 ? "DXT1" : ti.fmt == 19 ? "DXT3" : "DXT5", 4); }
                        else { w32(80, 0x20000); w32(88, 8); w32(92, 0xff); }   // 8-bit luminance
                        w32(108, 0x1000 | 0x400000);
                        dds.insert(dds.end(), out->begin(), out->end());
                        std::string nm = key;
                        for (char& ch : nm) if (ch == '|') ch = '_';
                        write_file(std::string(ed) + "/" + nm + ".dds", dds);
                    }
                }
                else if (ratio <= 12.0) { ++partial; if (partial <= 12) std::printf("partial (base ok, worst level %.1f) %s [%s]\n", worst, key.c_str(), cls); }
                else { ++bad; if (bad <= 12) std::printf("bad (base err %.1f) %s [%s]\n", ratio, key.c_str(), cls); }
            }
            std::printf("compared %zu: good %zu partial %zu bad %zu sizebad %zu unsupported %zu\n", n, good, partial, bad, sizebad, unsup);
            for (auto& [u, c] : unsup_by) std::printf("  %s: %zu\n", u.c_str(), c);
            for (auto& [c, v] : byclass) if (v.first != v.second) std::printf("  %-28s ok %zu / %zu\n", c.c_str(), v.first, v.second);
        } else if (cmd == "texfit" && argc >= 6) {
            // texfit <x360 forge> <ps3 forge> <bundle> <name> : best tail-tile position of every tail level
            ForgeFile xf(argv[2]), pf(argv[3]);
            auto find_ctm = [&](ForgeFile& ff, const char* bundle, const char* name) -> Bytes {
                const ForgeEntry* e = ff.find(bundle);
                if (!e) throw FormatError("no such bundle");
                Bundle b = parse_bundle(ff.read_resource(*e), true);
                for (auto& r : list_resources(b, true)) {
                    if (r.typehash.value_or(0) != 0xa2b7e917 || r.name != name) continue;
                    const uint8_t* s = b.body.data.data() + r.body_off;
                    for (size_t k = 0; k + 8 < r.size; ++k)
                        if (s[k] == 0x13 && s[k + 1] == 0x23 && s[k + 2] == 0x7f && s[k + 3] == 0xe9) {
                            uint32_t len = be32(s + k + 4);
                            return Bytes(s + k + 8, s + k + 8 + len);
                        }
                }
                throw FormatError("no such texture");
            };
            Bytes xb = find_ctm(xf, argv[4], argv[5]), pb = find_ctm(pf, argv[4], argv[5]);
            auto ti = parse_xenon_texture_header(xb.data(), xb.size());
            Bytes d = xenon_swapped_data(*ti, xb.data(), xb.size());
            auto plan = xenon_plan(*ti, xb.data());
            std::printf("%ux%u fmt %u mips %u, data %zu\n", ti->width, ti->height, ti->fmt, ti->mips, d.size());
            const size_t bs = ti->fmt == 18 ? 8 : 16;
            size_t po = 80;
            for (size_t l = 0; l < plan.size(); ++l) {
                const XenonLevel& L = plan[l];
                size_t nbytes = size_t(L.bw) * L.bh * bs;
                const bool dxt = ti->fmt >= 18;
                if (!L.tail || !dxt) { std::printf("level %zu %ux%u blocks start %llu%s\n", l, L.bw, L.bh, (unsigned long long)L.start, L.tail ? " tail" : ""); po += nbytes; continue; }
                double best = 1e9; uint32_t bx0 = 0, by0 = 0;
                for (uint32_t py = 0; py + L.bh <= 32; ++py)
                    for (uint32_t px = 0; px + L.bw <= 32; ++px) {
                        Bytes lv = xenon_read_level(d, *ti, L, px, py);
                        double e = dxt_mae(ti->fmt, lv.data(), pb.data() + po, L.bw * L.bh);
                        if (e < best) { best = e; bx0 = px; by0 = py; }
                    }
                std::printf("level %zu %ux%u texels %ux%u blocks: tail best (%u,%u) err %.2f  [rule (%u,%u)]\n", l, L.lw, L.lh, L.bw, L.bh, bx0, by0, best, L.px, L.py);
                po += nbytes;
            }
        } else if (cmd == "texfitall" && argc >= 4) {
            // texfitall <x360 forge> <ps3 forge> : tally the best tail position of each (format, size, level)
            ForgeFile xf(argv[2]), pf(argv[3]);
            std::map<std::string, Bytes> xm, pm;
            auto grab = [&](ForgeFile& ff, std::map<std::string, Bytes>& out) {
                for (auto& e : ff.entries()) {
                    if (!e.has_name) continue;
                    Bundle b;
                    try { b = parse_bundle(ff.read_resource(e), true); } catch (...) { continue; }
                    for (auto& r : list_resources(b, true)) {
                        if (r.typehash.value_or(0) != 0xa2b7e917) continue;
                        const uint8_t* s = b.body.data.data() + r.body_off;
                        for (size_t k = 0; k + 8 < r.size; ++k)
                            if (s[k] == 0x13 && s[k + 1] == 0x23 && s[k + 2] == 0x7f && s[k + 3] == 0xe9) {
                                uint32_t len = be32(s + k + 4);
                                if (k + 8 + len <= r.size) out[e.name + "|" + r.name] = Bytes(s + k + 8, s + k + 8 + len);
                                break;
                            }
                    }
                }
            };
            grab(xf, xm); grab(pf, pm);
            std::map<std::string, std::map<std::string, int>> tally;
            for (auto& [key, xb] : xm) {
                auto it = pm.find(key);
                if (it == pm.end()) continue;
                auto ti = parse_xenon_texture_header(xb.data(), xb.size());
                if (!ti || !ti->tiled || ti->dimension != 1) continue;
                const bool isdxt = ti->fmt >= 18;
                const Bytes& pb = it->second;
                Bytes d = xenon_swapped_data(*ti, xb.data(), xb.size());
                auto plan = xenon_plan(*ti, xb.data());
                const size_t bs = ti->fmt == 18 ? 8 : ti->fmt == 2 ? 1 : ti->fmt == 6 ? 4 : 16;
                size_t po = 80;
                for (size_t l = 0; l < plan.size(); ++l) {
                    const XenonLevel& L = plan[l];
                    size_t nbytes = size_t(L.bw) * L.bh * bs;
                    if (L.tail && po + nbytes <= pb.size()) {
                        double best = 1e9, second = 1e9; uint32_t bx0 = 0, by0 = 0;
                        for (uint32_t py = 0; py + L.bh <= 32; ++py)
                            for (uint32_t px = 0; px + L.bw <= 32; ++px) {
                                Bytes lv = xenon_read_level(d, *ti, L, px, py);
                                double e;
                                if (isdxt) e = dxt_mae(ti->fmt, lv.data(), pb.data() + po, L.bw * L.bh);
                                else { size_t df = 0; for (size_t i = 0; i < lv.size(); ++i) df += lv[i] != pb[po + i]; e = 100.0 * double(df) / double(lv.size()); }
                                if (e < best) { second = best; best = e; bx0 = px; by0 = py; } else if (e < second) second = e;
                            }
                        if (best < 1.5 && second > best + 3) {
                            char k[96], v[32];
                            std::snprintf(k, sizeof k, "%s fmt%u level texels %ux%u", ti->width > ti->height ? "wide  " : ti->width < ti->height ? "tall  " : "square", ti->fmt, L.lw, L.lh);
                            std::snprintf(v, sizeof v, "(%u,%u)", bx0, by0);
                            ++tally[k][v];
                        }
                    }
                    po += nbytes;
                }
            }
            for (auto& [k, m] : tally) {
                std::printf("%s:", k.c_str());
                for (auto& [v, c] : m) std::printf("  %s x%d", v.c_str(), c);
                std::printf("\n");
            }
        } else if (cmd == "texconv" && argc >= 4) {
            // texconv <x360 forge> <ps3 forge> : run both through convert_resource, compare everything but the texels
            ForgeFile xf(argv[2]), pf(argv[3]);
            struct R { Bytes out; std::string bundle; };
            auto run = [&](ForgeFile& ff, std::map<std::string, Bytes>& res) {
                for (auto& e : ff.entries()) {
                    if (!e.has_name) continue;
                    Bundle b;
                    try { b = parse_bundle(ff.read_resource(e), true); } catch (...) { continue; }
                    for (auto& r : list_resources(b, true)) {
                        if (r.typehash.value_or(0) != 0xa2b7e917) continue;
                        auto c = convert_resource(b.body.data, r.body_off, r.size, true, r.name, nullptr, is_x360(ff.path()));
                        if (c) res[e.name + "|" + r.name] = std::move(*c);
                        else res[e.name + "|" + r.name] = Bytes();
                    }
                }
            };
            std::map<std::string, Bytes> xr, pr;
            run(xf, xr); run(pf, pr);
            size_t n = 0, same_head = 0, same_tail = 0, none = 0, sizediff = 0;
            for (auto& [k, xo] : xr) {
                auto it = pr.find(k);
                if (it == pr.end()) continue;
                ++n;
                const Bytes& po = it->second;
                if (xo.empty() || po.empty()) { ++none; continue; }
                auto find_ctm = [](const Bytes& o) -> size_t {
                    for (size_t i = 0; i + 8 < o.size(); ++i) if (o[i] == 0xe9 && o[i + 1] == 0x7f && o[i + 2] == 0x23 && o[i + 3] == 0x13) return i;
                    return size_t(-1);
                };
                size_t xi = find_ctm(xo), pi = find_ctm(po);
                if (xi == size_t(-1) || pi == size_t(-1)) { ++none; continue; }
                uint32_t xl = xo[xi + 4] | (xo[xi + 5] << 8) | (xo[xi + 6] << 16) | (uint32_t(xo[xi + 7]) << 24);
                uint32_t pl = po[pi + 4] | (po[pi + 5] << 8) | (po[pi + 6] << 16) | (uint32_t(po[pi + 7]) << 24);
                if (xl != pl) { ++sizediff; if (sizediff <= 5) std::printf("texel length differs %s: x360 %u ps3 %u\n", k.c_str(), xl, pl); continue; }
                if (xi == pi && std::equal(xo.begin(), xo.begin() + xi + 8, po.begin())) ++same_head;
                else if (same_head + 1 < 5) std::printf("header differs %s\n", k.c_str());
                size_t xt = xi + 8 + xl, pt = pi + 8 + pl;
                if (xo.size() - xt == po.size() - pt && std::equal(xo.begin() + xt, xo.end(), po.begin() + pt)) ++same_tail;
                else if (n - same_tail < 8) {
                    std::printf("tail differs %s (x %zu bytes, p %zu)\n  x:", k.c_str(), xo.size() - xt, po.size() - pt);
                    for (size_t i = xt; i < std::min(xo.size(), xt + 40); ++i) std::printf(" %02x", xo[i]);
                    std::printf("\n  p:");
                    for (size_t i = pt; i < std::min(po.size(), pt + 40); ++i) std::printf(" %02x", po[i]);
                    std::printf("\n");
                }
            }
            std::printf("compared %zu: header-equal %zu, tail-equal %zu, texel-length-differs %zu, not converted %zu\n", n, same_head, same_tail, sizediff, none);
        } else if (cmd == "rescmp" && argc >= 4) {
            // rescmp <x360 forge> <ps3 forge> [typehash] : convert both with convert_resource and compare, per type
            ForgeFile xf(argv[2]), pf(argv[3]);
            std::string only = argc >= 5 ? argv[4] : "";
            struct Item { uint32_t th; Bytes out; bool conv; size_t raw; };
            auto run = [&](ForgeFile& ff, std::map<std::string, Item>& res) {
                for (auto& e : ff.entries()) {
                    if (!e.has_name) continue;
                    Bundle b;
                    try { b = parse_bundle(ff.read_resource(e), true); } catch (...) { continue; }
                    std::map<std::string, int> occ;
                    for (auto& r : list_resources(b, true)) {
                        uint32_t th = r.typehash.value_or(0);
                        char tb[16]; std::snprintf(tb, sizeof tb, "%08x", th);
                        if (!only.empty() && only != tb) continue;
                        if (th == kSoundBaoTh) continue;
                        std::string key = e.name + "|" + tb + "|" + r.name + "|" + std::to_string(occ[tb + std::string(r.name)]++);
                        auto c = convert_resource(b.body.data, r.body_off, r.size, true, r.name, nullptr, is_x360(ff.path()));
                        res[key] = Item{th, c ? std::move(*c) : Bytes(), c.has_value(), r.size};
                    }
                }
            };
            std::map<std::string, Item> xr, pr;
            run(xf, xr); run(pf, pr);
            struct St { size_t n = 0, xconv = 0, pconv = 0, equal = 0, samesize = 0, diffsize = 0, xonly = 0; std::string ex; size_t difbytes = 0, totbytes = 0; };
            std::map<uint32_t, St> st;
            for (auto& [k, xi] : xr) {
                St& a = st[xi.th];
                ++a.n;
                if (xi.conv) ++a.xconv;
                auto it = pr.find(k);
                if (it == pr.end()) { ++a.xonly; continue; }
                const Item& pi = it->second;
                if (pi.conv) ++a.pconv;
                if (xi.out == pi.out && xi.conv && pi.conv) ++a.equal;
                else if (xi.out.size() == pi.out.size()) {
                    ++a.samesize; if (a.ex.empty()) a.ex = k;
                    size_t dd = 0;
                    for (size_t q = 0; q < xi.out.size(); ++q) dd += xi.out[q] != pi.out[q];
                    a.difbytes += dd;
                    a.totbytes += xi.out.size();
                    if (std::getenv("RESCMP_BIG") && xi.out.size() > 2000 && dd * 2 > xi.out.size()) std::printf("big diff %s: %zu of %zu bytes\n", k.c_str(), dd, xi.out.size());
                }
                else { ++a.diffsize; if (a.ex.empty()) a.ex = k; if (a.diffsize <= 4 && std::getenv("RESCMP_LIST")) std::printf("size-diff %s: x360 %zu ps3 %zu (raw %zu / %zu)\n", k.c_str(), xi.out.size(), pi.out.size(), xi.raw, pi.raw); }
            }
            std::printf("type\tn\tx360conv\tps3conv\tequal\tsamesize-diff\tsize-diff\tx360-only\texample\tdiff-bytes\n");
            for (auto& [th, a] : st)
                std::printf("%08x\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%s\t%.2f%%\n", th, a.n, a.xconv, a.pconv, a.equal, a.samesize, a.diffsize,
                            a.xonly, a.ex.c_str(), a.totbytes ? 100.0 * double(a.difbytes) / double(a.totbytes) : 0.0);
        } else if (cmd == "meshstats" && argc >= 3) {
            // meshstats <forge> : strides of the CompiledMesh blobs inside Mesh resources
            ForgeFile ff(argv[2]);
            bool be = is_be(argv[2]);
            std::map<uint32_t, std::pair<size_t, std::string>> by;   // stride -> (count, example)
            for (auto& e : ff.entries()) {
                if (!e.has_name) continue;
                Bundle b;
                try { b = parse_bundle(ff.read_resource(e), be); } catch (...) { continue; }
                for (auto& r : list_resources(b, be)) {
                    if (r.typehash.value_or(0) != 0x415d9568) continue;
                    const uint8_t* s = b.body.data.data() + r.body_off;
                    for (size_t k = 0; k + 24 < r.size; ++k)
                        if (s[k] == 0xfc && s[k + 1] == 0x9e && s[k + 2] == 0x15 && s[k + 3] == 0x95) {
                            uint32_t stride = be32(s + k + 12);
                            auto& v = by[stride];
                            if (!v.first++) v.second = e.name + "|" + r.name;
                            break;
                        }
                }
            }
            for (auto& [st, v] : by) std::printf("stride %u: %zu meshes, e.g. %s\n", st, v.first, v.second.c_str());
        } else if (cmd == "sbstats" && argc >= 3) {
            // sbstats <forge> : histogram of the SoundBao blobs (class byte, subtype, codec words)
            ForgeFile ff(argv[2]);
            std::map<std::string, std::pair<size_t, std::string>> h;
            size_t nres = 0, nblob = 0;
            for (auto& e : ff.entries()) {
                if (!e.has_name) continue;
                Bundle b;
                try { b = parse_bundle(ff.read_resource(e), true); } catch (...) { continue; }
                for (auto& r : list_resources(b, true)) {
                    if (r.typehash.value_or(0) != kSoundBaoTh) continue;
                    ++nres;
                    std::vector<sb::Blob> blobs;
                    try { blobs = sb::walk_blobs(b.body.data, r.body_off, true); } catch (...) { continue; }
                    for (auto& bl : blobs) {
                        ++nblob;
                        const Bytes& d = bl.data;
                        if (d.size() < 0x30) { ++h["short"].first; continue; }
                        char k[128];
                        uint32_t cls = (be32(&d[0x20]) >> 24) & 0xff, sub = be32(&d[0x2c]);
                        uint32_t codec = d.size() > 0x90 ? be32(&d[0x8c]) : 0xffffffff;
                        std::snprintf(k, sizeof k, "class %02x sub %u codec(+8c) %08x", cls, sub, sub == 1 ? codec : 0u);
                        auto& v = h[k];
                        if (!v.first++) v.second = e.name + "|" + r.name;
                    }
                }
            }
            std::printf("%zu SoundBao resources, %zu blobs\n", nres, nblob);
            for (auto& [k, v] : h) std::printf("%-44s %6zu  e.g. %s\n", k.c_str(), v.first, v.second.c_str());
        } else if (cmd == "sbdump" && argc >= 6) {
            // sbdump <forge> <bundle> <resource name> <outdir> : every SoundBao blob of the resource, as <name>_<j>.bin
            ForgeFile ff(argv[2]);
            const bool be = is_be(argv[2]);
            const ForgeEntry* e = ff.find(argv[3]);
            if (!e) throw FormatError("no such bundle");
            Bundle b = parse_bundle(ff.read_resource(*e), be);
            for (auto& r : list_resources(b, be)) {
                if (r.typehash.value_or(0) != kSoundBaoTh || r.name != argv[4]) continue;
                auto blobs = sb::walk_blobs(b.body.data, r.body_off, be);
                for (size_t j = 0; j < blobs.size(); ++j) {
                    write_file(std::string(argv[5]) + "/" + r.name + "_" + std::to_string(j) + ".bin", blobs[j].data);
                    const Bytes& d = blobs[j].data;
                    std::printf("blob %zu: %zu bytes, tag %lld, class %02x sub %u id %08x companion(+44) %08x\n", j, d.size(),
                                (long long)blobs[j].tag, d.size() > 0x20 ? be32(&d[0x20]) >> 24 : 0, d.size() > 0x2c ? be32(&d[0x2c]) : 0,
                                d.size() > 0x28 ? be32(&d[0x28]) : 0, d.size() > 0x44 ? be32(&d[0x44]) : 0);
                }
            }
        } else if (cmd == "x360forge" && argc >= 4) {
            // x360forge <Data360_*.forge> <out PC forge> : convert every resource (no audio work: SoundBao stays XMA)
            ForgeFile src(argv[2]);
            const auto& ents = src.entries();
            std::map<size_t, Bytes> converted;
            size_t nconv = 0, nraw = 0, nbundles = 0;
            for (size_t i = 0; i < ents.size(); ++i) {
                Bytes raw = src.read_resource(ents[i]);
                Bundle b;
                bool ok = ents[i].has_name && !raw.empty();
                if (ok) { try { b = parse_bundle(raw, true); } catch (...) { ok = false; } }
                if (!ok) { converted[i] = std::move(raw); continue; }
                ++nbundles;
                const Bytes& body = b.body.data;
                auto rs = list_resources(b, true);
                Bytes table, nbody;
                table.push_back(uint8_t(rs.size() & 0xff)); table.push_back(uint8_t(rs.size() >> 8));
                auto put32le = [](Bytes& o, uint32_t v) { for (int k = 0; k < 4; ++k) o.push_back(uint8_t(v >> (8 * k))); };
                for (auto& r : rs) {
                    Bytes srcres(body.begin() + std::min<size_t>(r.body_off, body.size()), body.begin() + std::min<size_t>(r.body_off + r.size, body.size()));
                    std::optional<Bytes> conv;
                    if (r.size && r.typehash) conv = convert_resource(body, r.body_off, r.size, true, r.name, nullptr, true);
                    Bytes& use = conv ? *conv : srcres;
                    conv ? ++nconv : ++nraw;
                    put32le(table, r.hash); put32le(table, uint32_t(use.size()));
                    nbody.insert(nbody.end(), use.begin(), use.end());
                }
                Bytes out(raw.begin(), raw.begin() + kSection1Off);
                Bytes s1 = build_section(b.table.ver, b.table.comptype, table.data(), table.size());
                Bytes s2 = build_section(b.body.ver, b.body.comptype, nbody.data(), nbody.size());
                uint32_t tot = uint32_t(s1.size() + s2.size());
                for (int k = 0; k < 4; ++k) out[kScalarHeaderOff + 4 + k] = uint8_t(tot >> (8 * k));
                out.insert(out.end(), s1.begin(), s1.end());
                out.insert(out.end(), s2.begin(), s2.end());
                std::printf("bundle %s: %zu resources (table comptype %u ver %u, body comptype %u ver %u)\n", ents[i].name.c_str(), rs.size(),
                            b.table.comptype, b.table.ver, b.body.comptype, b.body.ver);
                converted[i] = std::move(out);
            }
            write_converted_forge(src, converted, argv[3]);
            std::printf("%zu bundles, %zu resources converted, %zu copied raw -> %s\n", nbundles, nconv, nraw, argv[3]);
        } else if (cmd == "sbnames" && argc >= 4) {
            // sbnames <x360 forge> <ps3 forge> : SoundBao resources present on one platform only
            auto grab = [&](const char* path, std::map<std::string, std::vector<std::string>>& out) {
                ForgeFile ff(path);
                const bool be = is_be(path);
                for (auto& e : ff.entries()) {
                    if (!e.has_name) continue;
                    Bundle b;
                    try { b = parse_bundle(ff.read_resource(e), be); } catch (...) { continue; }
                    for (auto& r : list_resources(b, be)) {
                        if (r.typehash.value_or(0) != kSoundBaoTh) continue;
                        std::string desc;
                        try {
                            for (auto& bl : sb::walk_blobs(b.body.data, r.body_off, be)) {
                                char t[64];
                                std::snprintf(t, sizeof t, "[%02x/%u]", bl.data.size() > 0x20 ? (be ? be32(&bl.data[0x20]) : (bl.data[0x20] | (bl.data[0x21] << 8) | (bl.data[0x22] << 16) | (uint32_t(bl.data[0x23]) << 24))) >> 24 : 0, 0u);
                                desc += t;
                            }
                        } catch (...) {}
                        out[e.name + "|" + r.name].push_back(desc);
                    }
                }
            };
            std::map<std::string, std::vector<std::string>> xm, pm;
            grab(argv[2], xm); grab(argv[3], pm);
            std::map<std::string, size_t> xonly_kinds, ponly_kinds;
            size_t xo = 0, po = 0, both = 0, dupdiff = 0;
            for (auto& [k, v] : xm) {
                auto it = pm.find(k);
                if (it == pm.end()) { ++xo; if (xo <= 6) std::printf("x360 only: %s %s\n", k.c_str(), v[0].c_str()); ++xonly_kinds[v[0]]; }
                else { ++both; if (it->second.size() != v.size()) ++dupdiff; }
            }
            for (auto& [k, v] : pm) if (!xm.count(k)) { ++po; if (po <= 6) std::printf("ps3 only: %s %s\n", k.c_str(), v[0].c_str()); ++ponly_kinds[v[0]]; }
            std::printf("both %zu, x360-only %zu, ps3-only %zu, occurrence-count differs %zu\n", both, xo, po, dupdiff);
            std::printf("x360-only kinds:\n"); for (auto& [k, c] : xonly_kinds) if (c > 2) std::printf("  %s %zu\n", k.c_str(), c);
            std::printf("ps3-only kinds:\n"); for (auto& [k, c] : ponly_kinds) if (c > 2) std::printf("  %s %zu\n", k.c_str(), c);
        } else if (cmd == "sbdiff" && argc >= 4) {
            // sbdiff <forge A> <forge B> : SoundBao blobs of the same resources, compared byte for byte (PC forges)
            auto grab = [&](const char* path, std::map<std::string, std::vector<Bytes>>& out) {
                ForgeFile ff(path);
                const bool be = is_be(path);
                for (auto& e : ff.entries()) {
                    if (!e.has_name) continue;
                    Bundle b;
                    try { b = parse_bundle(ff.read_resource(e), be); } catch (...) { continue; }
                    std::map<std::string, int> occ;
                    for (auto& r : list_resources(b, be)) {
                        if (r.typehash.value_or(0) != kSoundBaoTh) continue;
                        std::vector<Bytes> bl;
                        try { for (auto& x : sb::walk_blobs(b.body.data, r.body_off, be)) bl.push_back(std::move(x.data)); } catch (...) {}
                        out[e.name + "|" + r.name + "|" + std::to_string(occ[r.name]++)] = std::move(bl);
                    }
                }
            };
            std::map<std::string, std::vector<Bytes>> am, bm;
            grab(argv[2], am); grab(argv[3], bm);
            size_t same = 0, diff = 0, ona = 0, onb = 0;
            std::map<std::string, std::pair<size_t, std::string>> kinds;
            for (auto& [k, av] : am) {
                auto it = bm.find(k);
                if (it == bm.end()) { ++ona; continue; }
                {   // the content hash (0x08..0x18) is the console build's own: compare everything else
                    auto strip = [](std::vector<Bytes> v) { for (auto& b2 : v) if (b2.size() > 0x18) std::fill(b2.begin() + 8, b2.begin() + 0x18, 0); return v; };
                    if (strip(av) == strip(it->second)) { ++same; continue; }
                }
                ++diff;
                const Bytes* a0 = av.empty() ? nullptr : &av[0];
                char kind[96] = "empty";
                if (a0 && a0->size() > 0x30) std::snprintf(kind, sizeof kind, "class %02x sub %u", (*a0)[0x23], uint32_t((*a0)[0x2c]) | (uint32_t((*a0)[0x2d]) << 8) | (uint32_t((*a0)[0x2e]) << 16) | (uint32_t((*a0)[0x2f]) << 24));
                auto& kv = kinds[kind];
                if (!kv.first++) kv.second = k;
            }
            for (auto& [k, b2] : bm) if (!am.count(k)) ++onb;
            std::printf("same %zu, different %zu, only in A %zu, only in B %zu\n", same, diff, ona, onb);
            for (auto& [kind, v] : kinds) std::printf("  differing %-16s %6zu  e.g. %s\n", kind.c_str(), v.first, v.second.c_str());
        } else if (cmd == "xmadec" && argc >= 4) {
            // xmadec <record.bin> <companion.bin> : decode one Xbox 360 sound through vgmstream-cli
            Bytes rec = read_file(argv[2]), comp = read_file(argv[3]);
            if (!audio::vgmstream_available()) throw FormatError("vgmstream-cli not found (set POP2K8_VGMSTREAM)");
            auto d = audio::vgmstream_decode(rec, comp);
            if (!d) std::printf("decode failed\n");
            else std::printf("%d ch, %d Hz, %zu samples\n", d->ch, d->rate, d->pcm.size() / std::max(1, d->ch));
        } else if (cmd == "xmastream" && argc >= 6) {
            // xmastream <raw stream> <channels> <rate> <samples> : decode one raw XMA1 stream (32-byte header first)
            Bytes s = read_file(argv[2]);
            auto d = audio::vgmstream_decode_xma1_stream(s, std::stoi(argv[3]), std::stoi(argv[4]), std::stoull(argv[5]));
            if (!d) std::printf("decode failed\n");
            else std::printf("%d ch, %d Hz, %zu samples\n", d->ch, d->rate, d->pcm.size() / std::max(1, d->ch));
        } else if (cmd == "uidcmp" && argc >= 4) {
            // uidcmp <x360 forge> <ps3 forge> : the table hash (uid) of the same-named resources
            auto grab = [&](const char* path, std::map<std::string, uint32_t>& out, std::map<std::string, uint32_t>* types = nullptr) {
                ForgeFile ff(path);
                const bool be = is_be(path);
                for (auto& e : ff.entries()) {
                    if (!e.has_name) continue;
                    Bundle b;
                    try { b = parse_bundle(ff.read_resource(e), be); } catch (...) { continue; }
                    std::map<std::string, int> occ;
                    for (auto& r : list_resources(b, be)) { std::string kk = e.name + "|" + r.name + "|" + std::to_string(occ[r.name]++); out[kk] = r.hash; if (types) (*types)[kk] = r.typehash.value_or(0); }
                }
            };
            std::map<std::string, uint32_t> xm, pm, xt;
            grab(argv[2], xm, &xt); grab(argv[3], pm);
            std::map<uint32_t, std::pair<size_t, size_t>> bytype;   // type -> (same, different)
            size_t same = 0, diff = 0;
            for (auto& [k, h] : xm) {
                auto it = pm.find(k);
                if (it == pm.end()) continue;
                if (it->second == h) { ++same; ++bytype[xt[k]].first; }
                else { ++bytype[xt[k]].second; ++diff; if (diff <= 8) std::printf("%s: x360 %08x ps3 %08x\n", k.c_str(), h, it->second); }
            }
            for (auto& [t, c] : bytype) if (c.second) std::printf("  type %08x: %zu same uid, %zu different\n", t, c.first, c.second);
            std::printf("same uid %zu, different %zu\n", same, diff);
        } else if (cmd == "findtype" && argc >= 4) {
            // findtype <forge> <hex typehash> : which resource types embed that typehash (big-endian bytes)
            ForgeFile ff(argv[2]);
            const bool be = is_be(argv[2]);
            const uint32_t want = static_cast<uint32_t>(std::stoul(argv[3], nullptr, 16));
            uint8_t pat[4] = {uint8_t(want >> 24), uint8_t(want >> 16), uint8_t(want >> 8), uint8_t(want)};
            std::map<uint32_t, std::pair<size_t, std::string>> by;
            for (auto& e : ff.entries()) {
                if (!e.has_name) continue;
                Bundle b;
                try { b = parse_bundle(ff.read_resource(e), be); } catch (...) { continue; }
                for (auto& r : list_resources(b, be)) {
                    const uint8_t* s = b.body.data.data() + r.body_off;
                    for (size_t k = 0; k + 4 <= r.size; ++k)
                        if (std::memcmp(s + k, pat, 4) == 0) {
                            auto& v = by[r.typehash.value_or(0)];
                            if (!v.first++) v.second = e.name + "|" + r.name;
                            break;
                        }
                }
            }
            for (auto& [t, v] : by) std::printf("resource type %08x: %zu resources, e.g. %s\n", t, v.first, v.second.c_str());
        } else if (cmd == "uidfind" && argc >= 4) {
            // uidfind <forge> <hex uid> : which resource carries that table hash
            ForgeFile ff(argv[2]);
            const bool be = is_be(argv[2]);
            const uint32_t want = static_cast<uint32_t>(std::stoul(argv[3], nullptr, 16));
            for (auto& e : ff.entries()) {
                if (!e.has_name) continue;
                Bundle b;
                try { b = parse_bundle(ff.read_resource(e), be); } catch (...) { continue; }
                for (auto& r : list_resources(b, be))
                    if (r.hash == want) std::printf("%s|%s type %08x size %u\n", e.name.c_str(), r.name.c_str(), r.typehash.value_or(0), r.size);
            }
        } else if (cmd == "meshmap" && argc >= 4) {
            // meshmap <x360 forge> <ps3 forge> : which Xbox 360 vertex byte equals which PS3 byte, over every Mesh
            auto grab = [&](const char* path, std::map<std::string, Bytes>& out) {
                ForgeFile ff(path);
                for (auto& e : ff.entries()) {
                    if (!e.has_name) continue;
                    Bundle b;
                    try { b = parse_bundle(ff.read_resource(e), true); } catch (...) { continue; }
                    for (auto& r : list_resources(b, true)) {
                        if (r.typehash.value_or(0) != 0x415d9568) continue;
                        const uint8_t* s = b.body.data.data() + r.body_off;
                        for (size_t k = 0; k + 60 < r.size; ++k)
                            if (s[k] == 0xfc && s[k + 1] == 0x9e && s[k + 2] == 0x15 && s[k + 3] == 0x95) {
                                uint32_t len = be32(s + k + 48);
                                if (k + 52 + len <= r.size) out[e.name + "|" + r.name] = Bytes(s + k + 4, s + k + 52 + len);
                                break;
                            }
                    }
                }
            };
            std::map<std::string, Bytes> xm, pm;
            grab(argv[2], xm); grab(argv[3], pm);
            for (uint32_t stride : {28u, 12u, 40u}) {
                std::vector<std::array<std::array<size_t, 40>, 40>> cnt(1);
                std::array<size_t, 40> total{};
                size_t pairs = 0;
                for (auto& [key, xb] : xm) {
                    auto it = pm.find(key);
                    if (it == pm.end() || xb.size() < 60 || it->second.size() < 60) continue;
                    // blob = [size][stride][s0size][isize]... after the typehash: dwords at +4 (size), +8.. -> see header layout
                    uint32_t st = be32(&xb[8]), s0 = be32(&xb[12]);
                    if (st != stride || s0 % st) continue;
                    uint32_t ps0 = be32(&it->second[12]);
                    if (ps0 != s0) continue;
                    const uint8_t* xv = &xb[48];
                    const uint8_t* pv = &it->second[48];
                    size_t n = s0 / st;
                    if (48 + n * st > xb.size() || 48 + n * st > it->second.size()) continue;
                    const size_t K = stride == 12 ? 6 : 8;
                    std::multimap<std::string, size_t> idx;
                    for (size_t v = 0; v < n; ++v) idx.insert({std::string(reinterpret_cast<const char*>(pv + v * st), K), v});
                    ++pairs;
                    for (size_t v = 0; v < n; ++v) {
                        auto r = idx.equal_range(std::string(reinterpret_cast<const char*>(xv + v * st), K));
                        if (r.first == r.second || std::distance(r.first, r.second) != 1) continue;
                        const uint8_t* q = pv + r.first->second * st;
                        for (uint32_t a = 0; a < st; ++a) {
                            ++total[a];
                            for (uint32_t b2 = 0; b2 < st; ++b2) if (q[a] == xv[v * st + b2]) ++cnt[0][a][b2];
                        }
                    }
                }
                std::printf("stride %u: %zu meshes\n", stride, pairs);
                for (uint32_t a = 0; a < stride; ++a) {
                    std::printf("  ps3 byte %2u:", a);
                    // list the three best x360 positions
                    std::vector<std::pair<size_t, uint32_t>> best;
                    for (uint32_t b2 = 0; b2 < stride; ++b2) best.push_back({cnt[0][a][b2], b2});
                    std::sort(best.rbegin(), best.rend());
                    for (int k = 0; k < 3; ++k) std::printf("  x360[%u]=%.1f%%", best[k].second, total[a] ? 100.0 * best[k].first / total[a] : 0.0);
                    std::printf("\n");
                }
            }
        } else if (cmd == "rawres" && argc >= 6) {
            // rawres <forge> <bundle> <typehash hex|*> <nth> [out]   raw (unconverted) resource; lists when no out
            ForgeFile ff(argv[2]);
            bool be = is_be(argv[2]);
            const ForgeEntry* e = ff.find(argv[3]);
            if (!e) throw FormatError("no such bundle");
            Bundle b = parse_bundle(ff.read_resource(*e), be);
            std::string want = argv[4];
            const bool byname = !std::isdigit(static_cast<unsigned char>(argv[5][0]));
            size_t nth = byname ? 0 : std::stoul(argv[5]), seen = 0;
            for (auto& r : list_resources(b, be)) {
                char buf[16];
                std::snprintf(buf, sizeof buf, "%08x", r.typehash.value_or(0));
                if (want != "*" && want != buf) continue;
                if (byname ? r.name != argv[5] : seen++ != nth) continue;
                std::printf("%zu %s th=%s size=%u off=%zu\n", r.i, r.name.c_str(), buf, r.size, r.body_off);
                if (argc >= 7)
                    write_file(argv[6], Bytes(b.body.data.begin() + r.body_off, b.body.data.begin() + r.body_off + r.size));
                break;
            }
        } else if (cmd == "shaders" && argc >= 5) {
            // shaders <retail ekshaderspccompress.bin> <console dlc bank|-> <out .bin> [logical out] [d3dcompiler dll]
            auto ts = std::chrono::steady_clock::now();
            auto r = pop::shaders::build_shader_bank(argv[2], std::string(argv[3]) == "-" ? "" : argv[3], argv[4],
                                                     argc >= 7 ? argv[6] : "", argc >= 6 ? argv[5] : "");
            double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - ts).count();
            std::printf("shader bank: %d retail + %d generated, %d failed (%.1f s)\n", r.retail, r.generated, r.failed, s);
            for (auto& e : r.errors) std::printf("  %s\n", e.c_str());
            return r.failed ? 1 : 0;
        } else if (cmd == "dumpkeys" && argc >= 4) {
            // dumpkeys <console shader bank> <out .inc> : the bank's permutation keys, as shaders/ps3_dlc_keys.inc
            std::set<uint64_t> keys;
            for (uint64_t k : pop::shaders::bank_keys(pop::shaders::container_decompress(read_file(argv[2])))) keys.insert(k);
            FILE* f = std::fopen(argv[3], "wb");
            if (!f) throw FormatError("cannot write output");
            std::fprintf(f, "// GENERATED by `pop2k8dev dumpkeys` from the PS3 DLC shader bank -- do not edit.\n"
                            "// Permutation keys the DLC asks for (the Xbox 360 files use the same list).\n"
                            "static const uint64_t kDlcBankKeys[] = {\n");
            size_t n = 0;
            for (uint64_t k : keys) std::fprintf(f, "%s0x%016llXull,%s", n++ % 4 ? " " : "    ", static_cast<unsigned long long>(k), n % 4 ? "" : "\n");
            std::fprintf(f, "%s};\n", n % 4 ? "\n" : "");
            std::fclose(f);
            std::printf("%zu keys\n", keys.size());
        } else if (cmd == "bankpack" && argc >= 4) {
            // bankpack <logical bank> <out compressed container>
            write_file(argv[3], pop::shaders::container_compress(read_file(argv[2])));
        } else if (cmd == "encode" && argc >= 4) {
            Bytes in = read_file(argv[2]);
            write_file(argv[3], lzss_encode(in.data(), in.size()));
        } else {
            return usage();
        }
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        std::fprintf(stderr, "done in %lld ms\n", static_cast<long long>(ms));
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "error: %s\n", ex.what());
        return 1;
    }
    return 0;
}
