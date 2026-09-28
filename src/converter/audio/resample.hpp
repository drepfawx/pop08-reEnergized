// resample.hpp -- scipy.signal.resample_poly (scipy 1.17, float32 input, window=('kaiser', 5.0),
// padtype='constant'), reproduced operation-for-operation so the float32 output is bit-identical:
// firwin in float64 (numpy sinc, cephes i0, numpy pairwise sum), cast to float32, then
// _upfirdn_apply's exact accumulation order in float32.
#pragma once
#include <cstdint>
#include <vector>

namespace pop::audio {

// x: interleaved float32, `channels` columns (axis=0 resampling). Returns interleaved float32.
std::vector<float> resample_poly(const std::vector<float>& x, int channels, int up, int down);

// the float32 filter resample_poly uses (after `h *= up`), for testing
std::vector<float> resample_poly_filter(int up, int down);

// soundbao_transcoder.encode_to_pcm16_le: resample int16 in chunks of down*16000 input frames
// (float32, unscaled), clip, truncate to int16. Returns (pcm, frames, rate).
std::vector<int16_t> to_pcm16_32k(const std::vector<int16_t>& pcm, int channels, int in_rate, int target_rate,
                                  int* out_rate);

// soundbao_transcoder.encode_to_ogg_vorbis's resampling half: int16 / 32768 as float32, chunked
// resample_poly to target_rate (or unchanged). Returns float32 interleaved.
std::vector<float> to_float_for_ogg(const std::vector<int16_t>& pcm, int channels, int in_rate, int target_rate);

}  // namespace pop::audio
