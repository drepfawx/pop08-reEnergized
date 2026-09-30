// =================================================================================================
// shapeshift.dll  <->  dinput8.dll  interface
//
// Same shape as chargeclash's: shapeshift reads the fight manager, the records, the entities and
// every engine function straight out of the exe (fixed base, no ASLR). What crosses the boundary:
//
//   LogV               one log file, one timeline
//   CfgHas             dlc_dll.cfg, shared
//   GetDlcActionBlock  the DLC ActionBlock of a DuelPackAddon (same callback chargeclash uses)
//   fmDlcBytes         X360 fightMgr +2978..+2985 -- eight bytes the DLC build added to the fight
//                      manager and PC's has no room for. dinput8 owns them: its EnemySpawnEvent port
//                      writes +2979..+2984 and its sub_816450 hook clears all eight, exactly where
//                      X360's sub_82730790 does. Index 0 = +2978.
//   DlcWorldLoaded     X360 sub_82730F88: FindByTypeHash(world, 0xB98B6142 "DLCWorldComponent")
// =================================================================================================
#pragma once
#include <stdint.h>
#include <stdarg.h>

#define SHAPESHIFT_ABI_VERSION 2

extern "C" {

struct ShapeShiftHost {
    uint32_t size;              // sizeof(ShapeShiftHost) as the HOST compiled it
    uint32_t abiVersion;        // SHAPESHIFT_ABI_VERSION

    void     (*LogV)(const char* fmt, va_list ap);
    bool     (*CfgHas)(const char* key);
    bool     (*GetDlcActionBlock)(uint32_t duelPack, uint32_t* blockOut);
    uint8_t*   fmDlcBytes;
    bool     (*DlcWorldLoaded)(void);
    // ABI 2: the GoDuelDataAddon (X360 GoDuelData+96, a field PC lacks) of a fighting entity, or null.
    // dinput8 resolves it by the entity's DuelPack uid (see [[pop2008-dueldata-addon-map]]).
    uint8_t* (*DuelAddonFor)(uint32_t entity);
};

__declspec(dllexport) bool ShapeShiftInit(const ShapeShiftHost* host);
__declspec(dllexport) void ShapeShiftTick(void);
__declspec(dllexport) void ShapeShiftShutdown(void);

typedef bool (*ShapeShiftInitFn)(const ShapeShiftHost*);
typedef void (*ShapeShiftTickFn)(void);
typedef void (*ShapeShiftShutdownFn)(void);

}  // extern "C"
