// resources.hpp -- resources inside a decoded bundle body (forge_explorer.list_resources).
#pragma once
#include <optional>

#include "core/bundle.hpp"

namespace pop {

constexpr uint32_t kSoundBaoTh = 0xd8295dcb;

struct ResInfo {
    size_t i = 0;
    size_t body_off = 0;
    uint32_t hash = 0;
    uint32_t size = 0;
    std::optional<uint32_t> typehash;
    std::string name;
};

std::vector<ResInfo> list_resources(const Bundle& b, bool be);

}  // namespace pop
