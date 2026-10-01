// bytes.hpp -- byte buffers, endian-aware reads/writes, file I/O.
#pragma once
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace pop {

using Bytes = std::vector<uint8_t>;

struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline uint16_t bswap16(uint16_t v) { return static_cast<uint16_t>((v >> 8) | (v << 8)); }
inline uint32_t bswap32(uint32_t v) {
    return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}
inline uint64_t bswap64(uint64_t v) {
    return (static_cast<uint64_t>(bswap32(static_cast<uint32_t>(v))) << 32) | bswap32(static_cast<uint32_t>(v >> 32));
}

// Bounds-checked reads. `be` = the data is big-endian (PS3 / X360 forges).
template <class T> inline T rd(const uint8_t* p, size_t len, size_t off, bool be) {
    if (off + sizeof(T) > len) throw FormatError("read past end of buffer");
    T v;
    std::memcpy(&v, p + off, sizeof(T));
    if (be) {
        if constexpr (sizeof(T) == 2) v = static_cast<T>(bswap16(static_cast<uint16_t>(v)));
        else if constexpr (sizeof(T) == 4) v = static_cast<T>(bswap32(static_cast<uint32_t>(v)));
        else if constexpr (sizeof(T) == 8) v = static_cast<T>(bswap64(static_cast<uint64_t>(v)));
    }
    return v;
}
inline uint16_t rd16(const Bytes& b, size_t off, bool be = false) { return rd<uint16_t>(b.data(), b.size(), off, be); }
inline uint32_t rd32(const Bytes& b, size_t off, bool be = false) { return rd<uint32_t>(b.data(), b.size(), off, be); }
inline uint64_t rd64(const Bytes& b, size_t off, bool be = false) { return rd<uint64_t>(b.data(), b.size(), off, be); }

inline void put16(Bytes& b, uint16_t v) { b.push_back(static_cast<uint8_t>(v)); b.push_back(static_cast<uint8_t>(v >> 8)); }
inline void put32(Bytes& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i))); }
inline void put64(Bytes& b, uint64_t v) { for (int i = 0; i < 8; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i))); }
inline void set32(Bytes& b, size_t off, uint32_t v) {
    if (off + 4 > b.size()) throw FormatError("write past end of buffer");
    std::memcpy(b.data() + off, &v, 4);
}
inline void set64(Bytes& b, size_t off, uint64_t v) {
    if (off + 8 > b.size()) throw FormatError("write past end of buffer");
    std::memcpy(b.data() + off, &v, 8);
}

Bytes read_file(const std::string& path);
void write_file(const std::string& path, const Bytes& data);

}  // namespace pop
