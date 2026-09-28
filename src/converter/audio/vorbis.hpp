// vorbis.hpp -- Ogg Vorbis encoding exactly the way libsndfile 1.2.2 does it (what
// python-soundfile used to write the shipped streamed audio): VBR quality 0.4, comment
// "ENCODER=libsndfile", headers flushed to their own pages, then packet-by-packet pageout.
#pragma once
#include <cstdint>
#include <optional>
#include <vector>

#include "core/bytes.hpp"

namespace pop::audio {

// interleaved float32 in [-1, 1]; `serial` = the Ogg stream serial (libsndfile uses a random one).
// `feed` = frames per sf.write() call (0 = one call): libvorbis's block decisions depend on how much
// look-ahead is buffered, so this must match the Python writer (32768 in s4, 65536 in s6, 0 for
// silent_ogg) for identical output.
Bytes vorbis_encode(const std::vector<float>& interleaved, int channels, int rate, uint32_t serial, size_t feed);

struct OggInfo { int channels = 0; int rate = 0; uint64_t frames = 0; };
// channels / rate from the identification header, frames = last page's granule position
std::optional<OggInfo> ogg_info(const uint8_t* data, size_t len);

}  // namespace pop::audio
