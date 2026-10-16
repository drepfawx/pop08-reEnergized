// =================================================================================================
// energize.dll  <->  dinput8.dll  interface
//
// energize.dll ports the DLC Energize magic plate (MagicType_Energizer): the plate hooks, the wall
// cycle, the FX pinning and the Cheat Engine plate/wall toggles. It reads everything else straight
// out of the exe (fixed base, no ASLR). What crosses the boundary:
//
//   LogV                  one log file, one timeline
//   CfgHas / CfgFloat     dlc_dll.cfg, shared
//   energizeObjectVtable  the synthesized EnergizeObject vtable dinput8 registers (set before any
//                         world loads), so the tick can verify an object's class
//
// dinput8 calls EnergizeTick from its 50 ms main-thread tick and EnergizeWorldReset whenever the
// world is rebuilt (the cycle state refers to entities the rebuild destroyed).
// =================================================================================================
#pragma once
#include <stdint.h>
#include <stdarg.h>

#define ENERGIZE_ABI_VERSION 1

extern "C" {

struct EnergizeHost {
    uint32_t size;              // sizeof(EnergizeHost) as the HOST compiled it
    uint32_t abiVersion;        // ENERGIZE_ABI_VERSION

    void     (*LogV)(const char* fmt, va_list ap);
    bool     (*CfgHas)(const char* key);
    float    (*CfgFloat)(const char* key, float dflt);
    void* const* energizeObjectVtable;
};

__declspec(dllexport) bool EnergizeInit(const EnergizeHost* host);
__declspec(dllexport) void EnergizeTick(void);
__declspec(dllexport) void EnergizeFrameTick(void);   // every frame: the wall cycle
__declspec(dllexport) void EnergizeWorldReset(void);

typedef bool (*EnergizeInitFn)(const EnergizeHost*);
typedef void (*EnergizeTickFn)(void);
typedef void (*EnergizeWorldResetFn)(void);

}  // extern "C"
