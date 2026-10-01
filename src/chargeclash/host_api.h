// =================================================================================================
// chargeclash.dll  <->  dinput8.dll  interface
//
// Deliberately tiny. Everything else -- the fight manager, the duellist records, the entities,
// every engine function -- chargeclash reads directly from the exe, which has no ASLR (fixed base
// 0x400000), so none of that needs passing.
//
// The four things that DO cross the boundary, and why each one has to:
//
//   LogV            one log file, one timeline, so host and mechanic interleave.
//   GetDuellists    which entity is the Prince and which the current enemy. The host already
//                   tracks this from the fight manager and the DLC spawn events.
//   TakeJumpPress   deviation [D2]: PC's input leaf (X360 sub_6438F0) has never been found. The
//                   host runs a 200 Hz pad sampler and hands over edges.
//   GetDuelDataAddon  the GoDuelDataAddon an entity fights with. Console reads it from
//                   GoDuelData+96, a field PC's GoDuelData does not have; the host already resolves
//                   it for the per-difficulty weak states (WeakStateAddonFor), and the enemy charge
//                   decision reads the same five GoalDifficultySettings rows.
//
// Versioned by `size` + `abiVersion` so the two DLLs rebuild independently; a mismatch is refused
// rather than read past.
// =================================================================================================
#pragma once
#include <stdint.h>
#include <stdarg.h>

#define CHARGECLASH_ABI_VERSION 6

extern "C" {

struct ChargeClashHost {
    uint32_t size;              // sizeof(ChargeClashHost) as the HOST compiled it
    uint32_t abiVersion;        // CHARGECLASH_ABI_VERSION

    void     (*LogV)(const char* fmt, va_list ap);
    bool     (*GetDuellists)(uint32_t* princeEnt, uint32_t* enemyEnt);
    bool     (*TakeJumpPress)(void);        // consumes the edge; false if none pending
    bool     (*CfgHas)(const char* key);    // dlc_dll.cfg, shared
    bool     (*GetDlcActionBlock)(uint32_t duelPack, uint32_t* blockOut);
    bool     (*TakeAttackPress)(void);      // sword attack button edge
    uint32_t (*GetDuelDataAddon)(uint32_t entity);   // GoDuelDataAddon*, or 0 (non-DLC enemy)
    uint8_t*  fmDlcBytes;                  // ABI 6: X360 FM+2978..2985 (host-owned; [3] = StartWithClash)
};

// Exported by chargeclash.dll.
__declspec(dllexport) bool ChargeClashInit(const ChargeClashHost* host);
__declspec(dllexport) void ChargeClashTick(void);
__declspec(dllexport) void ChargeClashShutdown(void);

typedef bool (*ChargeClashInitFn)(const ChargeClashHost*);
typedef void (*ChargeClashTickFn)(void);
typedef void (*ChargeClashShutdownFn)(void);

}  // extern "C"
