// adpcm.hpp -- the two ADPCM flavours the PS3 DLC uses.
#pragma once
#include <cstdint>
#include <vector>

namespace pop::audio {

// soundbao_v2/src_audio.decode_psx_adpcm: PS-ADPCM (VAG), 16-byte frames of 28 samples, mono only
// (returns empty for channels != 1, like the Python).
std::vector<int16_t> psx_adpcm_decode(const uint8_t* data, size_t len);

// vgmstream decode_ubi_ima (layout_none): Ubisoft IMA stream with its own header (version byte,
// per-channel hist/step, 10 raw PCM samples), then nibbles (mono: high first; stereo: high = L).
std::vector<int16_t> ubi_ima_decode(const uint8_t* data, size_t len, int channels, size_t num_samples);

}  // namespace pop::audio
