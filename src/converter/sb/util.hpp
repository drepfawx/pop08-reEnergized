// util.hpp -- small shared helpers for the SoundBao stages.
#pragma once
#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "core/bytes.hpp"

namespace pop::sb {

inline uint32_t B(const Bytes& b, size_t o) { return rd32(b, o, true); }
inline uint32_t L(const Bytes& b, size_t o) { return rd32(b, o, false); }
inline void PL(Bytes& b, size_t o, uint32_t v) { set32(b, o, v); }

uint32_t crc32(const uint8_t* d, size_t n);

// s5_build.swap_all: [4:8] reversed + every u32 from 0x20 reversed (0x08..0x20 kept raw)
Bytes swap_all(const Bytes& b);
// soundbao_atomic.swap_record / soundbao_transcoder.swap_record: every u32 except 0x00 and 0x08..0x18
Bytes swap_record(const Bytes& b);
// s5_build.keep_identity: retail PC body, DLC identity (marker + content hash)
Bytes keep_identity(const Bytes& pc, const Bytes& ps3);

// Python int(s, 16) on the text after the last "0x" (s1_scan.blob_id's name parse)
std::optional<uint32_t> hex_after_0x(const std::string& name);
// s1_scan.blob_id
std::optional<uint32_t> blob_id(const std::string& res, const Bytes& blob, bool be);

std::string bao_name(uint32_t cid);   // "BAO_0x%08x"

// run fn(i) for i in [0, n) on `threads` workers (0 = hardware)
void parallel_for(size_t n, int threads, const std::function<void(size_t)>& fn);

}  // namespace pop::sb
