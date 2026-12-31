// Which build of the game this is, and where things are in it.
//
// The sources name every engine address by its place in the Steam exe. The GOG exe is a different
// build of the same code (linked six days earlier), so nearly everything in it sits a little off:
//
//            exe name                       PE timestamp   entry point
//   Steam    PrinceOfPersia_Launcher.exe    492309B0       0xB076BD
//   GOG      Prince of Persia.exe           491B2932       0xB0781D
//
// EXE(0x00855477) is the Steam address in the Steam exe and its counterpart in the GOG exe, taken from
// exe_map_gog.inc. An address missing from that table does not compile. Never write a bare engine
// address in code, only in comments; inline asm loads it from a `static const uintptr_t`.
//
// Bytes a hook compares before patching can hold addresses too: exe::Pick chooses between two arrays.
#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace exe {

struct Pair { uint32_t steam, gog; };
static constexpr Pair kGogMap[] = {      // sorted by the Steam address
#include "exe_map_gog.inc"
};
static constexpr size_t kGogMapN = sizeof(kGogMap) / sizeof(kGogMap[0]);

constexpr uint32_t FindGog(uint32_t steam) {   // 0 = not in the table
    size_t lo = 0, hi = kGogMapN;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (kGogMap[mid].steam < steam) lo = mid + 1; else hi = mid;
    }
    return lo < kGogMapN && kGogMap[lo].steam == steam ? kGogMap[lo].gog : 0;
}

static const uintptr_t kImageBase = 0x00400000;   // both builds: no ASLR, no relocations

inline const IMAGE_NT_HEADERS* Headers() {
    const uint8_t* b = reinterpret_cast<const uint8_t*>(kImageBase);
    if (reinterpret_cast<const uint8_t*>(GetModuleHandleA(nullptr)) != b) return nullptr;
    return reinterpret_cast<const IMAGE_NT_HEADERS*>(b + reinterpret_cast<const IMAGE_DOS_HEADER*>(b)->e_lfanew);
}

inline bool DetectGog() {
    const IMAGE_NT_HEADERS* nt = Headers();
    return nt && nt->FileHeader.TimeDateStamp == 0x491B2932 && nt->OptionalHeader.AddressOfEntryPoint == 0x0070781D;
}

// Set before any other static of the including file: the EXE() constants below it depend on it.
static const bool g_isGog = DetectGog();

template <uint32_t Steam> inline uintptr_t Addr() {
    constexpr uint32_t gog = FindGog(Steam);
    static_assert(gog != 0, "engine address missing from src/common/exe_map_gog.inc");
    return g_isGog ? gog : Steam;
}

template <typename T, size_t N> inline const T (&Pick(const T (&steam)[N], const T (&gog)[N]))[N] {
    if (g_isGog) return gog;
    return steam;
}

}  // namespace exe

#define EXE(steamAddress) (::exe::Addr<steamAddress>())
