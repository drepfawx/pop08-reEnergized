// pop2k8dev -- developer commands used to validate the C++ converter against the Python tools
// (byte-exact comparisons, codec tests). End users run reEnergized-cli (tools/main.cpp).
#include "shaders/shadergen.hpp"
#include <chrono>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <thread>

#include "core/bundle.hpp"
#include "core/codecs.hpp"
#include "core/converter.hpp"
#include "core/forge.hpp"
#include "core/resources.hpp"
#include "audio/atrac3.hpp"
#include "audio/resample.hpp"
#include "audio/vorbis.hpp"
#include "sb/sb.hpp"
#include "sb/products.hpp"

using namespace pop;

static bool is_be(const std::string& path) {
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
                            if (r.typehash) conv = convert_resource(b.body.data, r.body_off, r.size, true, r.name);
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
            auto conv = convert_resource(b.body.data, r.body_off, r.size, true, r.name);
            write_file(argv[5], conv ? *conv : Bytes());
            std::printf("%s th=%08x size=%u -> %s %zu\n", r.name.c_str(), r.typehash.value_or(0), r.size,
                        conv ? "converted" : "None", conv ? conv->size() : 0);
        } else if (cmd == "shaders" && argc >= 5) {
            // shaders <retail ekshaderspccompress.bin> <console dlc bank|-> <out .bin> [logical out] [d3dcompiler dll]
            auto ts = std::chrono::steady_clock::now();
            auto r = pop::shaders::build_shader_bank(argv[2], std::string(argv[3]) == "-" ? "" : argv[3], argv[4],
                                                     argc >= 7 ? argv[6] : "", argc >= 6 ? argv[5] : "");
            double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - ts).count();
            std::printf("shader bank: %d retail + %d generated, %d failed (%.1f s)\n", r.retail, r.generated, r.failed, s);
            for (auto& e : r.errors) std::printf("  %s\n", e.c_str());
            return r.failed ? 1 : 0;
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
