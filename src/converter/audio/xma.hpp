// xma.hpp -- Xbox 360 audio (XMA) decoding through vgmstream-cli (an external tool, not built in).
//
// vgmstream reads a SoundBao record and its data companion straight from files named after their
// ids (<id>.bao), so the record and the companion are written to a private temp folder, vgmstream-cli
// renders a WAV and that is read back as 16-bit PCM.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "core/bytes.hpp"

namespace pop::audio {

struct XmaDecoded {
    std::vector<int16_t> pcm;   // interleaved
    int ch = 0, rate = 0;
};

// Where vgmstream-cli.exe lives: the given folder (or exe), else $POP2K8_VGMSTREAM, else next to this
// program (also in a vgmstream subfolder). Returns false if it cannot be found.
bool set_vgmstream(const std::string& dir_or_exe);
bool vgmstream_available();
std::string vgmstream_path();

// Decode one audio record (class 0x20, subtype 1) whose data is `companion` (a whole class 0x30/0x50 blob,
// 0x28-byte header included). nullopt if vgmstream fails or is missing.
std::optional<XmaDecoded> vgmstream_decode(const Bytes& record, const Bytes& companion);

// Decode one raw XMA1 stream: the 32-byte XMAWAVEFORMAT header followed by the packets (the layered music
// streams are stored like this). The stream is handed to vgmstream-cli with a TXTH sidecar describing it.
std::optional<XmaDecoded> vgmstream_decode_xma1_stream(const Bytes& stream, int channels, int rate, size_t samples);

// Decode raw XMA1 packets without any header (an optional seek table in front, then 2048-byte packets), the
// way a BAO companion holds them. Used where the record + companion cannot be handed to vgmstream as they are,
// e.g. when the data is a memory prefetch joined to its streamed rest.
std::optional<XmaDecoded> vgmstream_decode_xma1_raw(const Bytes& data, int channels, int rate, size_t samples);

}  // namespace pop::audio
