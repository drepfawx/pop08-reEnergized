#include "audio/vorbis.hpp"

#include <cstring>

#include <ogg/ogg.h>
#include <vorbis/vorbisenc.h>

namespace pop::audio {

Bytes vorbis_encode(const std::vector<float>& x, int channels, int rate, uint32_t serial, size_t feed) {
    Bytes out;
    vorbis_info vi;
    vorbis_comment vc;
    vorbis_dsp_state vd;
    vorbis_block vb;
    ogg_stream_state os;
    ogg_page og;
    ogg_packet op;
    vorbis_info_init(&vi);
    if (vorbis_encode_init_vbr(&vi, channels, rate, 0.4f) != 0) {
        vorbis_info_clear(&vi);
        throw FormatError("vorbis_encode_init_vbr failed");
    }
    vorbis_comment_init(&vc);
    vorbis_comment_add_tag(&vc, "ENCODER", "libsndfile");
    vorbis_analysis_init(&vd, &vi);
    vorbis_block_init(&vd, &vb);
    ogg_stream_init(&os, static_cast<int>(serial));
    auto write_page = [&]() {
        out.insert(out.end(), og.header, og.header + og.header_len);
        out.insert(out.end(), og.body, og.body + og.body_len);
    };
    {
        ogg_packet h, hc, hcode;
        vorbis_analysis_headerout(&vd, &vc, &h, &hc, &hcode);
        ogg_stream_packetin(&os, &h);
        ogg_stream_packetin(&os, &hc);
        ogg_stream_packetin(&os, &hcode);
        while (ogg_stream_flush(&os, &og) != 0) write_page();
    }
    bool eos = false;
    auto drain = [&]() {
        while (vorbis_analysis_blockout(&vd, &vb) == 1) {
            vorbis_analysis(&vb, nullptr);
            vorbis_bitrate_addblock(&vb);
            while (vorbis_bitrate_flushpacket(&vd, &op)) {
                ogg_stream_packetin(&os, &op);
                while (!eos) {
                    if (ogg_stream_pageout(&os, &og) == 0) break;
                    write_page();
                    if (ogg_page_eos(&og)) eos = true;
                }
            }
        }
    };
    const size_t frames = x.size() / channels;
    const size_t block = feed ? feed : std::max<size_t>(frames, 1);
    for (size_t pos = 0; pos < frames; pos += block) {
        size_t n = std::min(block, frames - pos);
        float** buf = vorbis_analysis_buffer(&vd, static_cast<int>(n));
        for (size_t i = 0; i < n; ++i)
            for (int c = 0; c < channels; ++c) buf[c][i] = x[(pos + i) * channels + c];
        vorbis_analysis_wrote(&vd, static_cast<int>(n));
        drain();
    }
    vorbis_analysis_wrote(&vd, 0);
    drain();
    ogg_stream_clear(&os);
    vorbis_block_clear(&vb);
    vorbis_dsp_clear(&vd);
    vorbis_comment_clear(&vc);
    vorbis_info_clear(&vi);
    return out;
}

std::optional<OggInfo> ogg_info(const uint8_t* d, size_t n) {
    OggInfo info;
    size_t p = 0;
    bool first = true;
    int64_t last_gp = -1;
    while (p + 27 <= n) {
        if (std::memcmp(d + p, "OggS", 4) != 0) return std::nullopt;
        int64_t gp;
        std::memcpy(&gp, d + p + 6, 8);
        uint8_t nseg = d[p + 26];
        if (p + 27 + nseg > n) return std::nullopt;
        size_t body = 0;
        for (int i = 0; i < nseg; ++i) body += d[p + 27 + i];
        size_t b0 = p + 27 + nseg;
        if (b0 + body > n) return std::nullopt;
        if (first) {
            if (body < 30 || d[b0] != 1 || std::memcmp(d + b0 + 1, "vorbis", 6) != 0) return std::nullopt;
            info.channels = d[b0 + 11];
            uint32_t r;
            std::memcpy(&r, d + b0 + 12, 4);
            info.rate = static_cast<int>(r);
            first = false;
        }
        if (gp >= 0) last_gp = gp;
        p = b0 + body;
    }
    if (first || last_gp < 0) return std::nullopt;
    info.frames = static_cast<uint64_t>(last_gp);
    return info;
}

}  // namespace pop::audio
