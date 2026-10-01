// atrac3.hpp -- ATRAC3 decoder (port of FFmpeg's libavcodec/atrac3.c + atrac.c, LGPL-2.1+),
// restricted to what PS3 BAO audio uses: raw frames, WAV-style (unscrambled) streams,
// single-channel or joint-stereo coding. Output matches vgmstream's raw-ATRAC3 path:
// floats are negated ("invert", as vgmstream does for AT3) and converted with
// (int)(x * 32767) clamped to int16.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace pop::audio {

// Decode `data` (whole frames of block_align bytes) into interleaved int16, `num_samples`
// per channel (zero-padded if the data runs out, truncated otherwise).
std::vector<int16_t> atrac3_decode(const uint8_t* data, size_t len, int channels, int block_align,
                                   bool joint_stereo, size_t num_samples);

// vgmstream-cli's default render of a BAO ATRAC3 stream: with `loop`, plays to loop_end, jumps to
// loop_start (decoder state carried over, as FFmpeg's ATRAC3 has no flush) for 2 loops in all,
// then fades out linearly over 10 s.
std::vector<int16_t> atrac3_render(const uint8_t* data, size_t len, int channels, int block_align,
                                   bool joint_stereo, size_t num_samples, bool loop, size_t loop_start,
                                   size_t loop_end, uint32_t rate);

class Atrac3Decoder {
public:
    Atrac3Decoder(int channels, int block_align, bool joint_stereo);
    ~Atrac3Decoder();
    // one frame (block_align bytes) -> 1024 float samples per channel; false on a decode error
    bool decode_frame(const uint8_t* frame, float* const* out);

private:
    struct State;
    std::unique_ptr<State> st_;
};

}  // namespace pop::audio
