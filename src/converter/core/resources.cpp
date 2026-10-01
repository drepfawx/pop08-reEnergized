#include "core/resources.hpp"

namespace pop {

std::vector<ResInfo> list_resources(const Bundle& b, bool be) {
    const Bytes& body = b.body.data;
    std::vector<ResInfo> out;
    size_t off = 0;
    for (size_t k = 0; k < b.entries.size(); ++k) {
        ResInfo r;
        r.i = k;
        r.body_off = off;
        r.hash = b.entries[k].hash;
        r.size = b.entries[k].size;
        if (r.size >= 12 && off + 12 <= body.size()) {
            r.typehash = rd<uint32_t>(body.data(), body.size(), off, be);
            uint32_t nl = rd<uint32_t>(body.data(), body.size(), off + 8, be) & 0xffff;
            if (nl > 0 && nl < 200 && off + 12 + nl <= body.size()) {
                bool ok = true;
                for (size_t c = 0; c < nl; ++c) {
                    uint8_t ch = body[off + 12 + c];
                    if (ch < 32 || ch >= 127) { ok = false; break; }
                }
                if (ok) r.name.assign(reinterpret_cast<const char*>(&body[off + 12]), nl);
            }
        }
        out.push_back(std::move(r));
        off += b.entries[k].size;
    }
    return out;
}

}  // namespace pop
