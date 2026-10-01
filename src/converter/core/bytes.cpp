#include "core/bytes.hpp"

#include <cstdio>

namespace pop {

Bytes read_file(const std::string& path) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) throw FormatError("cannot open " + path);
    _fseeki64(f, 0, SEEK_END);
    long long n = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    Bytes b(static_cast<size_t>(n));
    size_t got = n ? fread(b.data(), 1, b.size(), f) : 0;
    fclose(f);
    if (got != b.size()) throw FormatError("short read on " + path);
    return b;
}

void write_file(const std::string& path, const Bytes& data) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) throw FormatError("cannot create " + path);
    size_t put = data.empty() ? 0 : fwrite(data.data(), 1, data.size(), f);
    fclose(f);
    if (put != data.size()) throw FormatError("short write on " + path);
}

}  // namespace pop
