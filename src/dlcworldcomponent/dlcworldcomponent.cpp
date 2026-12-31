// =================================================================================================
// dlcworldcomponent.dll -- the Xbox 360 DLCWorldComponent / DLCAddon driver, ported to PC retail.
//
// WHY THIS EXISTS
// The Epilogue's world (DLCWorld) carries one DLCWorldComponent whose DLCAddons array lists every
// change the DLC makes to the game: the mission root (DLCMissionAddon), extra graphs/variables
// (DLCGraphAddon), per-character duel data (DLCBehaviorAddon), localization packages, gameplay
// settings and the DLC gameplay mode (DLCGamePlayAddon). On X360 the engine drives them through
// WorldComponent virtuals:
//
//   World post-load    X360 sub_824C60B8 : comp+8 = world; comp->vt[12]()      APPLY
//   World start        X360 sub_82197920 : comp->vt[15]()                      ACTIVATE (+refresh)
//   World teardown     X360 sub_82483498 : comp->vt[14]()                      DEACTIVATE
//   World slot 8       X360 sub_824AFAC0 : comp->vt[13]()                      UNAPPLY
//
// PC retail has no DLC classes, so its compiler/authors dropped the two calls whose base
// implementations were empty: PC sub_952F20 (twin of sub_824C60B8, same field-for-field body) sets
// comp+8 but never calls vt[12], and PC sub_942F90 (World slot 8, twin of sub_824AFAC0) has no
// component loop at all. PC still calls vt[15] (sub_84D540) and vt[14] (sub_923AA0).
//
// WHAT THIS DLL DOES
//   1. restores the two missing engine calls (0x953091 and 0x942F90 patches)
//   2. installs DLCWorldComponent slots 12..19 exactly as X360 vtable 0x8200FAD0
//   3. gives every DLCAddon-family class the correct arity on slots 12..16 (12/13 take the world
//      reference field, 14/15/16 take nothing) and ports the addon bodies one class at a time.
//      Ported: DLCMissionAddon. Not yet ported bodies report themselves in the log with the X360
//      function they stand for -- dinput8 still imitates Graph/Behavior/LoadOnDemand by its ticks.
//
// Only DLCWorldComponent objects receive the restored vt[12]/vt[13] calls: PC base-game world
// components inherit WorldComponent's nullsub_3 there, but PC never exercised any override, so the
// calls are not extended to classes whose PC implementations were never run.
//
// cfg (dlc_dll.cfg): DLC_NO_DWC (host: do not load), DWC_NO_ENGINE_CALLS, DWC_NO_MISSION_ADDON, DWC_NO_SETTINGS_ADDON
// =================================================================================================
#include <windows.h>
#include <intrin.h>
#include <cstdio>
#include <cstring>
#include "host_api.h"
#include "../common/exe_addr.h"

static const DwcHost* g_host = nullptr;

static void HostLog(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    g_host->LogV(fmt, ap);
    va_end(ap);
}
static void Log(const char* fmt, ...) {
    if (!g_host || !g_host->LogV) return;
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    HostLog("[dwc] %s", buf);
}
static bool CfgHas(const char* k) { return g_host && g_host->CfgHas && g_host->CfgHas(k); }

// ---- engine addresses (PC retail, fixed base) ----------------------------------------------------
static const uintptr_t ADDR_POSTLOAD_LOOP_JNZ = EXE(0x00953091);   // sub_952F20: jnz loc_952FC0 (6 bytes)
static uintptr_t       g_postLoadLoopTop      = EXE(0x00952FC0);
static uintptr_t       g_postLoadAfter        = EXE(0x00953097);
static const uintptr_t ADDR_WORLD_SLOT8       = EXE(0x00942F90);   // World vtable 0x00D83C30 slot 8
static uintptr_t       g_worldSlot8Resume     = EXE(0x00942F96);
static const uintptr_t ADDR_SET_ROOT_MISSION  = EXE(0x00A88F30);   // X360 sub_8230ADE8
static const uintptr_t ADDR_MISSION_MGR_PTR   = EXE(0x00F0E86C);   // X360 dword_82E02FF8
static const uintptr_t ADDR_REF_MANAGER       = EXE(0x00E483B0);   // X360 dword_82DDD6D0
static const uintptr_t ADDR_RELEASE_REF       = EXE(0x005104A0);   // X360 sub_82A084E0

enum : uint32_t {
    WORLD_COMPONENTS = 88,              // World: DArray of component handles (+88 ptr, +92 packed)
    DWC_WORLDREF = 8, DWC_ADDONS = 12, DWC_ADDONS_PACKED = 16, DWC_ACTIVE = 20,
    MISSION_HOLDER = 40,                // MissionManager+40: the root holder SetRootMission runs on
    MISSION_CURROOT = 72,               // holder+32: the current root handle
    MA_BACKUP = 8, MA_MISSION = 12,     // DLCMissionAddon
    REF_FLAGS = 8, REF_UID = 12, REF_RESOLVED = 0x10000000,
};

typedef void (__thiscall* Vt0Fn)(void* self);
typedef void (__thiscall* Vt1Fn)(void* self, void* arg);
typedef void (__thiscall* SetRootFn)(void* holder, uint32_t** pHandle);
typedef void (__thiscall* ReleaseRefFn)(void* mgr, uint32_t* handle);

static inline void** VtOf(void* obj) { return *reinterpret_cast<void***>(obj); }

// The engine's reference resolve. Two shapes exist in the X360 code and both are kept per call site:
//   mode-aware  (`if (tls->mode == 2) obj = *h; else if (h[2] & RESOLVED) obj = *h;`)
//   flag-only   (`if (h[2] & RESOLVED) obj = *h;`)
// PC reads the mode as [[fs:2Ch][0] + 8], exactly as sub_952F20 does.
static uint32_t EngineThreadMode() {
    __try {
        uint32_t* tlsArray = reinterpret_cast<uint32_t*>(__readfsdword(0x2C));
        if (!tlsArray || !tlsArray[0]) return 0;
        return *reinterpret_cast<uint32_t*>(tlsArray[0] + 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static void* ResolveModeAware(uint32_t* h) {
    if (!h || IsBadReadPtr(h, 16)) return nullptr;
    if (EngineThreadMode() == 2) return reinterpret_cast<void*>(h[0]);
    return (h[REF_FLAGS / 4] & REF_RESOLVED) ? reinterpret_cast<void*>(h[0]) : nullptr;
}
static void* ResolveFlagOnly(uint32_t* h) {
    if (!h || IsBadReadPtr(h, 16)) return nullptr;
    return (h[REF_FLAGS / 4] & REF_RESOLVED) ? reinterpret_cast<void*>(h[0]) : nullptr;
}
static uint32_t UidOf(uint32_t* h) {
    return (h && !IsBadReadPtr(h, 16)) ? h[REF_UID / 4] : 0;
}

// ---- class rows ----------------------------------------------------------------------------------
struct ClassRow { uint32_t hash; const char* name; bool addon; void** vt; };
static ClassRow g_rows[] = {
    { 0xB98B6142u, "DLCWorldComponent",        false, nullptr },
    { 0x14F43DD7u, "DLCAddon",                 true,  nullptr },
    { 0x1C186AC7u, "DLCManagedObjectAddon",    true,  nullptr },
    { 0xFB98F9B8u, "DLCMissionAddon",          true,  nullptr },
    { 0x4252BF9Cu, "DLCGameplaySettingsAddon", true,  nullptr },
    { 0x68587BF5u, "DLCGraphAddon",            true,  nullptr },
    { 0x4CF9455Eu, "DLCLocalizationAddon",     true,  nullptr },
    { 0x5939F4B8u, "DLCGamePlayAddon",         true,  nullptr },
    { 0xBC5F0E3Fu, "DLCBehaviorAddon",         true,  nullptr },
    { 0xA7FE6E4Fu, "DLCCreditsAddon",          true,  nullptr },
    { 0xBD6D533Bu, "DLCLoadOnDemandAddon",     true,  nullptr },
    { 0xAFF019C1u, "DLCExtraOasisInfoAddon",   true,  nullptr },
};
static void** g_dwcVt = nullptr;

static const ClassRow* RowOfObject(void* obj) {
    if (!obj || IsBadReadPtr(obj, 4)) return nullptr;
    void** vt = VtOf(obj);
    for (auto& r : g_rows) if (r.vt && r.vt == vt) return &r;
    return nullptr;
}
static const char* NameOf(void* obj) {
    const ClassRow* r = RowOfObject(obj);
    return r ? r->name : "?";
}

// ---- addon bodies not ported yet: report, keep arity ---------------------------------------------
// X360 vtables (DLCAddon base slots 12..16 = nullsub 0x8258A758):
//   DLCMissionAddon          0x8200E278  12 sub_821BF9B8  13 sub_82189DB0              (PORTED)
//   DLCGameplaySettingsAddon 0x82051170  12 sub_82693698  13 sub_826936A8              (PORTED)
//   DLCGraphAddon            0x8200EB78  12 sub_821AFE98  13 sub_821CE7E0  14 sub_821B0000  15 sub_821969B0
//   DLCLocalizationAddon     0x8200EBC0  12 sub_821BF7C0  13 sub_821B0210
//   DLCGamePlayAddon         0x820503F8  14 sub_82693620  15 sub_82693628  (thunks 8268D9F8 / 8268DAC0)
//   DLCBehaviorAddon         0x820519F0  12 sub_821F2800  13 sub_821D7670  16 sub_821F2808
//                                        (12/13 thunk DLCManagedObjectAddon sub_821F2658 / sub_821D75E0)
struct UnportedSlot { uint32_t hash; int slot; const char* x360; const char* what; int reported; };
static UnportedSlot g_unported[] = {
    { 0x68587BF5u, 12, "sub_821AFE98", "append Variables into Graph+84 (dinput8 tick imitates)", 0 },
    { 0x68587BF5u, 14, "sub_821B0000", "register graph (sub_82444730) + re-add missing Variables (dinput8 tick imitates)", 0 },
    { 0x4CF9455Eu, 12, "sub_821BF7C0", "request the current language's LocalizationPackage on demand", 0 },
    { 0x4CF9455Eu, 13, "sub_821B0210", "release the LocalizationPackage", 0 },
    { 0x5939F4B8u, 14, "sub_8268D9F8", "DLC gameplay on: mgr+316=0x60AE004E, +356=4, enable 1..5", 0 },
    { 0x5939F4B8u, 15, "sub_8268DAC0", "DLC gameplay off: mgr+316=0, +356=1, disable 1..5", 0 },
    { 0xBC5F0E3Fu, 16, "sub_821F2808", "drop applied targets that no longer resolve", 0 },
    { 0x1C186AC7u, 12, "sub_821F2658", "apply to every resolved target", 0 },
    { 0x1C186AC7u, 13, "sub_821D75E0", "unapply every applied target", 0 },
};
static void ReportSlot(void* self, int slot) {
    const ClassRow* r = RowOfObject(self);
    if (!r) return;
    for (auto& u : g_unported) {
        if (u.hash != r->hash || u.slot != slot) continue;
        if (u.reported++ < 3)
            Log("  %s %p slot %d: X360 %s NOT PORTED YET (%s)", r->name, self, slot, u.x360, u.what);
        return;
    }
    // X360 base DLCAddon nullsub for this class/slot: nothing to do.
}
// DLCBehaviorAddon (X360 vtable 0x820519F0): slot 12 sub_821F2658 applies to every resolved target
// (per target sub_821EB550 -> vt[17] sub_826C0780: save the character's DuelPack in addon+72, assign
// the addon's), slot 13 sub_821D75E0 unapplies every applied target (vt[18]). The per-target work lives
// in dinput8 (it owns the pack capture and the PC behaviour-data layout), so these hand the event over.
// Slots 14/15 are nullsub on console; they are forwarded too because PC rebuilds the actor templates on
// an in-place world restart (New Game) -- see dinput8's DUEL PACK LIFECYCLE.
// DLCGraphAddon (X360 vtable 0x8200EB78) is forwarded the same way: dinput8 merges its Book's rules
// into the graph and appends its Variables, so it also has to take them out -- slot 15 sub_821969B0
// unregisters the book (sub_8244BDD8), slot 13 sub_821CE7E0 removes the Variables from Graph+84.
static void BehaviorEvent(void* self, int slot) {
    const ClassRow* r = RowOfObject(self);
    if (!r || (r->hash != 0xBC5F0E3Fu && r->hash != 0x68587BF5u) || !g_host || !g_host->BehaviorAddonEvent)
        return;
    g_host->BehaviorAddonEvent(self, slot);
}
extern "C" void __fastcall AddonSlot12(void* self, void*, void* worldRef) { (void)worldRef; ReportSlot(self, 12); BehaviorEvent(self, 12); }
extern "C" void __fastcall AddonSlot13(void* self, void*, void* worldRef) { (void)worldRef; ReportSlot(self, 13); BehaviorEvent(self, 13); }
extern "C" void __fastcall AddonSlot14(void* self, void*) { ReportSlot(self, 14); BehaviorEvent(self, 14); }
extern "C" void __fastcall AddonSlot15(void* self, void*) { ReportSlot(self, 15); BehaviorEvent(self, 15); }
extern "C" void __fastcall AddonSlot16(void* self, void*) { ReportSlot(self, 16); }

// ---- DLCMissionAddon (X360 vtable 0x8200E278) ------------------------------------------------------
// X360 sub_824EA9B8: reference assignment. ++new.+8, --old.+8 (release when the masked count hits 0),
// store. PC's own copy of this sequence is inline in SetRootMission (sub_A88F30 at 0xA88FB7).
static void AssignRef(uint32_t* slot, uint32_t* h) {
    InterlockedIncrement(reinterpret_cast<LONG*>(h + 2));
    uint32_t* old = reinterpret_cast<uint32_t*>(*slot);
    if (old && (InterlockedDecrement(reinterpret_cast<LONG*>(old + 2)) & 0xE0FFFFFF) == 0)
        reinterpret_cast<ReleaseRefFn>(ADDR_RELEASE_REF)(reinterpret_cast<void*>(ADDR_REF_MANAGER), old);
    *slot = reinterpret_cast<uint32_t>(h);
}

static bool g_noMissionAddon = false;

// slot 12, X360 sub_821BF9B8:
//     sub_824EA9B8(this+8, *(MissionManager+72));          // remember the current root
//     sub_8230ADE8(MissionManager+40, this+12);            // SetRootMission(DLC mission)
extern "C" void __fastcall MissionAddonApply(uint8_t* self, void*, void* worldRef) {
    (void)worldRef;
    uint32_t mgr = *reinterpret_cast<uint32_t*>(ADDR_MISSION_MGR_PTR);
    uint32_t* cur = mgr ? *reinterpret_cast<uint32_t**>(mgr + MISSION_CURROOT) : nullptr;
    uint32_t* mis = *reinterpret_cast<uint32_t**>(self + MA_MISSION);
    Log("  DLCMissionAddon %p APPLY: current root uid=%08x -> mission uid=%08x (mgr=%08x, thread %lu)%s",
        self, UidOf(cur), UidOf(mis), mgr, GetCurrentThreadId(),
        g_noMissionAddon ? "  [DWC_NO_MISSION_ADDON: skipped]" : "");
    if (g_noMissionAddon || !mgr || !cur || !mis) return;
    AssignRef(reinterpret_cast<uint32_t*>(self + MA_BACKUP), cur);
    reinterpret_cast<SetRootFn>(ADDR_SET_ROOT_MISSION)(reinterpret_cast<void*>(mgr + MISSION_HOLDER),
                                                      reinterpret_cast<uint32_t**>(self + MA_MISSION));
}

// slot 13, X360 sub_82189DB0:  sub_8230ADE8(MissionManager+40, this+8)   // restore the saved root
extern "C" void __fastcall MissionAddonUnapply(uint8_t* self, void*, void* worldRef) {
    (void)worldRef;
    uint32_t mgr = *reinterpret_cast<uint32_t*>(ADDR_MISSION_MGR_PTR);
    uint32_t* bak = *reinterpret_cast<uint32_t**>(self + MA_BACKUP);
    Log("  DLCMissionAddon %p UNAPPLY: restore root uid=%08x (mgr=%08x, thread %lu)%s",
        self, UidOf(bak), mgr, GetCurrentThreadId(),
        g_noMissionAddon ? "  [DWC_NO_MISSION_ADDON: skipped]" : "");
    if (g_noMissionAddon || !mgr || !bak) return;
    reinterpret_cast<SetRootFn>(ADDR_SET_ROOT_MISSION)(reinterpret_cast<void*>(mgr + MISSION_HOLDER),
                                                      reinterpret_cast<uint32_t**>(self + MA_BACKUP));
}

// ---- DLCGamePlayAddon (X360 vtable 0x820503F8) -----------------------------------------------------
// slot 14 X360 sub_82693620 -> sub_8268D9F8 (DLC gameplay ON), slot 15 sub_82693628 -> sub_8268DAC0 (OFF):
//     gm = PopGamePlayManager();            // X360 sub_82646918, world component 0xC3A56A2A
//     gm+316 = on ? 0x60AE004E : 0;          // PC reads/zeroes the same +316 (sub_756E70)
//     gm+356 = on ? 4 : 1;                   // PC compares the same +356 (sub_691340, sub_6AE950)
//     tm = TrapsManager(0);                  // X360 sub_827F1060, world component 0xA64AB59D
//     if (tm) sub_8280AFE0(tm, on);          // every trap entry on/off
//     pm = PowersManager(0);                 // X360 sub_826495D8
//     if (pm) for type 1..5: sub_826710C8(pm, type, on);   // plate types 1..5 -- never 6 (energize)
// PC twins, all measured:
//   PopGamePlayManager sub_6C83E0() cdecl       TrapsManager sub_7A1E10(0) cdecl
//   PowersManager      sub_6CAE20(0) cdecl
//   sub_8280AFE0: for i: entry+8 = v; if entry+10 -> notify(TM, entry+4, v)   = PC sub_7B0350(entry, v)
//                        then sub_82800C90(tm, i, v, 0, 0)                   = PC sub_7AC6B0(tm, i, v, 0, 0)
//   sub_826710C8: find type state in pm[4] (+4 == type) -> sub_825F1668(state, v) = PC sub_68E1B0,
//                 then the plate walk + refresh                             = PC sub_6E5E40(pm, type, v)
//                 (PC's own event handler sub_6EC1D0 runs the same pair)
static const uintptr_t ADDR_GAMEPLAY_MGR   = EXE(0x006C83E0);
static const uintptr_t ADDR_TRAPS_MGR      = EXE(0x007A1E10);
static const uintptr_t ADDR_POWERS_MGR     = EXE(0x006CAE20);
static const uintptr_t ADDR_TRAP_ENTRY_SET = EXE(0x007B0350);   // thiscall(entry, v), retn 4
static const uintptr_t ADDR_TRAP_NOTIFY    = EXE(0x007AC6B0);   // thiscall(mgr, id, char v, 0, 0), retn 10h
static const uintptr_t ADDR_PLATE_STATE    = EXE(0x0068E1B0);   // thiscall(typeState, v), retn 4
static const uintptr_t ADDR_PLATES_OF_TYPE = EXE(0x006E5E40);   // thiscall(pm, type, v), retn 8
typedef uint32_t (__cdecl*    GetMgr0Fn)();
typedef uint32_t (__cdecl*    GetMgr1Fn)(uint32_t);
typedef void     (__thiscall* ThisArg1Fn)(uint32_t self, uint32_t a);
typedef void     (__thiscall* TrapNotifyFn)(uint32_t mgr, uint32_t id, uint8_t v, uint32_t a4, uint32_t a5);
typedef void     (__thiscall* ThisArg2Fn)(uint32_t self, uint32_t a, uint32_t b);

static bool g_noGameplayAddon = false;

static void GamePlayAddonSet(void* self, bool on) {
    const uint32_t v = on ? 1u : 0u;
    Log("  DLCGamePlayAddon %p %s (X360 %s)%s", self, on ? "ACTIVATE" : "DEACTIVATE",
        on ? "sub_8268D9F8" : "sub_8268DAC0", g_noGameplayAddon ? "  [DWC_NO_GAMEPLAY_ADDON: skipped]" : "");
    if (g_noGameplayAddon) return;
    __try {
        const uint32_t gm = reinterpret_cast<GetMgr0Fn>(ADDR_GAMEPLAY_MGR)();
        if (!gm) { Log("    no PopGamePlayManager -- nothing done"); return; }
        *reinterpret_cast<uint32_t*>(gm + 316) = on ? 0x60AE004Eu : 0u;
        *reinterpret_cast<uint32_t*>(gm + 356) = on ? 4u : 1u;

        uint32_t traps = 0;
        const uint32_t tm = reinterpret_cast<GetMgr1Fn>(ADDR_TRAPS_MGR)(0);
        if (tm) {
            const uint32_t* arr = *reinterpret_cast<uint32_t**>(tm + 16);
            const uint32_t  n   = *reinterpret_cast<uint32_t*>(tm + 20) & 0x3FFF;
            for (uint32_t i = 0; arr && i < n; ++i) {
                reinterpret_cast<ThisArg1Fn>(ADDR_TRAP_ENTRY_SET)(arr[i], v);
                reinterpret_cast<TrapNotifyFn>(ADDR_TRAP_NOTIFY)(tm, i, static_cast<uint8_t>(v), 0, 0);
                ++traps;
            }
        }

        uint32_t types = 0;
        const uint32_t pm = reinterpret_cast<GetMgr1Fn>(ADDR_POWERS_MGR)(0);
        if (pm) {
            for (uint32_t type = 1; type <= 5; ++type) {
                const uint32_t* st = *reinterpret_cast<uint32_t**>(pm + 16);
                const uint32_t  sn = *reinterpret_cast<uint32_t*>(pm + 20) & 0x3FFF;
                for (uint32_t i = 0; st && i < sn; ++i) {
                    if (*reinterpret_cast<uint32_t*>(st[i] + 4) != type) continue;
                    reinterpret_cast<ThisArg1Fn>(ADDR_PLATE_STATE)(st[i], v);
                    break;
                }
                reinterpret_cast<ThisArg2Fn>(ADDR_PLATES_OF_TYPE)(pm, type, v);
                ++types;
            }
        }
        Log("    PopGamePlayManager %08x +316=%08x +356=%u; TrapsManager %08x: %u trap(s) -> %u; "
            "PowersManager %08x: plate types 1..%u -> %u", gm, on ? 0x60AE004Eu : 0u, on ? 4u : 1u,
            tm, traps, v, pm, types, v);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("    DLCGamePlayAddon %s FAULTED (code %08X)", on ? "activate" : "deactivate", GetExceptionCode());
    }
}

extern "C" void __fastcall GamePlayAddonActivate(void* self, void*)   { GamePlayAddonSet(self, true); }
extern "C" void __fastcall GamePlayAddonDeactivate(void* self, void*) { GamePlayAddonSet(self, false); }

// ---- DLCGameplaySettingsAddon (X360 vtable 0x82051170) ---------------------------------------------
// slot 12 X360 sub_82693698:  GameplaySettingsMgr(dword_82E09508)+916 = this
// slot 13 X360 sub_826936A8:  GameplaySettingsMgr+916 = 0
// Every X360 accessor of an overridable setting (sub_8263E238..sub_8263E410) is
//     ov = mgr+916;  ov ? ov->field : mgr->field        (setters write the same way)
// so while the Epilogue's addon is applied the game reads the ADDON's values:
//     addon +8  (u64)  <- mgr +0x08      addon +24 (f32) <- mgr +0x3C
//     addon +16 (u32)  <- mgr +0x20      addon +28 (f32) <- mgr +0x94   Elika join cooldown (sub_826CD7F0)
//     addon +20 (u32)  <- mgr +0x24      addon +40 (f32) <- mgr +0x4C   Elika knock-down duration (sub_8279DFA0)
//                                        addon +44 (f32) <- mgr +0x50   Elika down-wait (sub_8279DFA0)
//                                        addon +48 (u32) <- mgr +0x88
// PC's manager is dword_F37F64 with the same field offsets -- measured at every PC reader of the fields
// ported here: +0x4C/+0x50 sub_75D500 (= X360 sub_8279DFA0), +0x94 sub_82CF40 (= sub_826CD7F0),
// +0x3C sub_802A40 (= sub_827206F0), +0x88 sub_7DBC00 (= sub_826F1A08). PC has no +916 override and reads
// the fields directly, so apply copies the addon's values in (saving the manager's) and unapply restores
// them: the same values seen by every reader, and the manager's own values back afterwards, exactly as on
// console (where the manager is never written while the override is set).
// +0x08 (u64) / +0x20 / +0x24 are the mid-fight difficulty drop (TimePeriod / NumberGroundSurvival /
// NumberSaveMe ToReduceDifficulty). X360 reads them only in sub_826CE1B8 and its gate in sub_826F5520;
// the PC twins are sub_7CD080 and sub_7E7D90, the only PC readers. Epilogue sets all three to 0 (no drop).
// Epilogue values (DLCWorld resource dec10069): +8 0, +16 0, +20 0, +24 0.1, +28 0, +40 60, +44 3, +48 2.
static const uintptr_t ADDR_GAMEPLAY_SETTINGS_PTR = EXE(0x00F37F64);
struct GpsField { uint32_t addonOff, mgrOff; const char* what; };
static const GpsField kGpsFields[] = {
    {  8, 0x08, "+0x08 difficulty drop time (lo)" },
    { 12, 0x0C, "+0x0C difficulty drop time (hi)" },
    { 16, 0x20, "+0x20 difficulty drop ground survivals" },
    { 20, 0x24, "+0x24 difficulty drop save-mes" },
    { 24, 0x3C, "+0x3C (CA QTE, sub_802A40)" },
    { 28, 0x94, "+0x94 Elika join cooldown" },
    { 40, 0x4C, "+0x4C Elika knock-down duration" },
    { 44, 0x50, "+0x50 Elika down-wait" },
    { 48, 0x88, "+0x88 (sub_7DBC00)" },
};
// The per-difficulty GlobalDifficultySettings table (5 x 36 bytes) goes the same way: X360 sub_8263AAB8
//     ov = mgr+916;  ov ? ov + 56 + 36*difficulty : mgr + 588 + 36*difficulty
// PC sub_6C06F0 has only the mgr+588 branch. Its readers include the duel's attack-reaction roll
// (PC sub_7EF7E0 = X360 sub_826FE568: block / take the hit / switch state, e.g. raise the tentacle
// aura), so without this an Epilogue enemy reacted with the base game's odds.
static const uint32_t GPS_DIFF_ADDON = 56, GPS_DIFF_MGR = 588, GPS_DIFF_SIZE = 5 * 36;
static uint8_t  g_gpsSavedDiff[GPS_DIFF_SIZE];
static bool     g_noSettingsAddon = false;
static void*    g_gpsOwner = nullptr;                 // the addon currently applied
static uint32_t g_gpsMgr = 0;
static uint32_t g_gpsSaved[sizeof(kGpsFields) / sizeof(kGpsFields[0])];

extern "C" void __fastcall GameplaySettingsAddonApply(uint8_t* self, void*, void* worldRef) {
    (void)worldRef;
    const uint32_t mgr = *reinterpret_cast<uint32_t*>(ADDR_GAMEPLAY_SETTINGS_PTR);
    Log("  DLCGameplaySettingsAddon %p APPLY (X360 sub_82693698: GameplaySettingsMgr+916 = this) mgr=%08x%s",
        self, mgr, g_noSettingsAddon ? "  [DWC_NO_SETTINGS_ADDON: skipped]" : "");
    if (g_noSettingsAddon || !mgr || IsBadWritePtr(reinterpret_cast<void*>(mgr), 0x98) || IsBadReadPtr(self, 52)) return;
    __try {
        const bool fresh = !g_gpsOwner || g_gpsMgr != mgr;   // re-apply keeps the manager's saved values
        for (size_t i = 0; i < sizeof(kGpsFields) / sizeof(kGpsFields[0]); ++i) {
            uint32_t* m = reinterpret_cast<uint32_t*>(mgr + kGpsFields[i].mgrOff);
            const uint32_t v = *reinterpret_cast<uint32_t*>(self + kGpsFields[i].addonOff);
            if (fresh) g_gpsSaved[i] = *m;
            float fo, fn; memcpy(&fo, &g_gpsSaved[i], 4); memcpy(&fn, &v, 4);
            Log("    %-34s %08x (%g) -> %08x (%g)", kGpsFields[i].what, g_gpsSaved[i], fo, v, fn);
            *m = v;
        }
        if (!IsBadWritePtr(reinterpret_cast<void*>(mgr + GPS_DIFF_MGR), GPS_DIFF_SIZE) &&
            !IsBadReadPtr(self + GPS_DIFF_ADDON, GPS_DIFF_SIZE)) {
            if (fresh) memcpy(g_gpsSavedDiff, reinterpret_cast<void*>(mgr + GPS_DIFF_MGR), GPS_DIFF_SIZE);
            memcpy(reinterpret_cast<void*>(mgr + GPS_DIFF_MGR), self + GPS_DIFF_ADDON, GPS_DIFF_SIZE);
            for (int d = 0; d < 5; ++d) {
                const uint32_t* a = reinterpret_cast<const uint32_t*>(self + GPS_DIFF_ADDON + 36 * d);
                const uint32_t* b = reinterpret_cast<const uint32_t*>(g_gpsSavedDiff + 36 * d);
                Log("    difficulty %d settings (+%u): %u %u %u %u %u %u %u %u %u  (base %u %u %u %u %u %u %u %u %u)",
                    d, GPS_DIFF_MGR + 36 * d, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8],
                    b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8]);
            }
        }
        g_gpsOwner = self; g_gpsMgr = mgr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("    DLCGameplaySettingsAddon apply FAULTED (code %08X)", GetExceptionCode());
    }
}
extern "C" void __fastcall GameplaySettingsAddonUnapply(uint8_t* self, void*, void* worldRef) {
    (void)worldRef;
    Log("  DLCGameplaySettingsAddon %p UNAPPLY (X360 sub_826936A8: GameplaySettingsMgr+916 = 0) owner=%p", self, g_gpsOwner);
    if (g_noSettingsAddon || !g_gpsOwner || g_gpsOwner != self) return;
    const uint32_t mgr = *reinterpret_cast<uint32_t*>(ADDR_GAMEPLAY_SETTINGS_PTR);
    __try {
        if (mgr && mgr == g_gpsMgr && !IsBadWritePtr(reinterpret_cast<void*>(mgr), 0x98))
        {
            for (size_t i = 0; i < sizeof(kGpsFields) / sizeof(kGpsFields[0]); ++i)
                *reinterpret_cast<uint32_t*>(mgr + kGpsFields[i].mgrOff) = g_gpsSaved[i];
            if (!IsBadWritePtr(reinterpret_cast<void*>(mgr + GPS_DIFF_MGR), GPS_DIFF_SIZE))
                memcpy(reinterpret_cast<void*>(mgr + GPS_DIFF_MGR), g_gpsSavedDiff, GPS_DIFF_SIZE);
        }
        else
            Log("    manager changed (%08x -> %08x) -- nothing to restore", g_gpsMgr, mgr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("    DLCGameplaySettingsAddon unapply FAULTED (code %08X)", GetExceptionCode());
    }
    g_gpsOwner = nullptr; g_gpsMgr = 0;
}

// ---- DLCWorldComponent (X360 vtable 0x8200FAD0) ----------------------------------------------------
// Layout: +8 World reference, +12/+16 DLCAddons (handle DArray, PC packing), +20 active byte.
static bool AddonArray(uint8_t* self, uint32_t** arr, uint32_t* n) {
    if (IsBadReadPtr(self, 24)) return false;
    *arr = *reinterpret_cast<uint32_t**>(self + DWC_ADDONS);
    *n   = *reinterpret_cast<uint32_t*>(self + DWC_ADDONS_PACKED) & 0x3FFF;
    if (!*n) return false;
    return *arr && !IsBadReadPtr(*arr, *n * 4);
}

// slot 12, X360 sub_82196AF8: every addon (mode-aware resolve) -> vt[12](addon, this+8)
extern "C" void __fastcall DwcSlot12(uint8_t* self, void*) {
    uint32_t* arr; uint32_t n;
    if (!AddonArray(self, &arr, &n)) { Log("DLCWorldComponent %p slot 12 (apply): no addons", self); return; }
    Log("DLCWorldComponent %p slot 12 (apply): %u addon(s)", self, n);
    for (uint32_t i = 0; i < n; ++i) {
        void* a = ResolveModeAware(reinterpret_cast<uint32_t*>(arr[i]));
        if (!a) { Log("  addon[%u] uid=%08x unresolved", i, UidOf(reinterpret_cast<uint32_t*>(arr[i]))); continue; }
        reinterpret_cast<Vt1Fn>(VtOf(a)[12])(a, self + DWC_WORLDREF);
    }
}

// slot 13, X360 sub_82196B98: every addon (mode-aware resolve) -> vt[13](addon, this+8)
extern "C" void __fastcall DwcSlot13(uint8_t* self, void*) {
    uint32_t* arr; uint32_t n;
    if (!AddonArray(self, &arr, &n)) return;
    Log("DLCWorldComponent %p slot 13 (unapply): %u addon(s)", self, n);
    for (uint32_t i = 0; i < n; ++i) {
        void* a = ResolveModeAware(reinterpret_cast<uint32_t*>(arr[i]));
        if (a) reinterpret_cast<Vt1Fn>(VtOf(a)[13])(a, self + DWC_WORLDREF);
    }
}

// slot 14, X360 sub_82181040: if (+20 == 1) { vt[19](); +20 = 0; }
extern "C" void __fastcall DwcSlot14(uint8_t* self, void*) {
    if (self[DWC_ACTIVE] == 1) {
        Log("DLCWorldComponent %p slot 14 (world teardown): deactivating", self);
        reinterpret_cast<Vt0Fn>(VtOf(self)[19])(self);
        self[DWC_ACTIVE] = 0;
    }
}

// slot 15, X360 sub_82189DC8: if (!+20) { vt[18](); +20 = 1; }  then every addon (flag-only) vt[16]()
extern "C" void __fastcall DwcSlot15(uint8_t* self, void*) {
    if (!self[DWC_ACTIVE]) {
        Log("DLCWorldComponent %p slot 15 (world start): activating", self);
        reinterpret_cast<Vt0Fn>(VtOf(self)[18])(self);
        self[DWC_ACTIVE] = 1;
    }
    uint32_t* arr; uint32_t n;
    if (!AddonArray(self, &arr, &n)) return;
    for (uint32_t i = 0; i < n; ++i) {
        void* a = ResolveFlagOnly(reinterpret_cast<uint32_t*>(arr[i]));
        if (a) reinterpret_cast<Vt0Fn>(VtOf(a)[16])(a);
    }
}

// slot 16 / 17, X360 sub_82189F88 / sub_8218A000: every addon (flag-only) vt[12] / vt[13](addon, arg)
extern "C" void __fastcall DwcSlot16(uint8_t* self, void*, void* arg) {
    uint32_t* arr; uint32_t n;
    if (!AddonArray(self, &arr, &n)) return;
    Log("DLCWorldComponent %p slot 16 (apply to %p): %u addon(s)", self, arg, n);
    for (uint32_t i = 0; i < n; ++i) {
        void* a = ResolveFlagOnly(reinterpret_cast<uint32_t*>(arr[i]));
        if (a) reinterpret_cast<Vt1Fn>(VtOf(a)[12])(a, arg);
    }
}
extern "C" void __fastcall DwcSlot17(uint8_t* self, void*, void* arg) {
    uint32_t* arr; uint32_t n;
    if (!AddonArray(self, &arr, &n)) return;
    Log("DLCWorldComponent %p slot 17 (unapply from %p): %u addon(s)", self, arg, n);
    for (uint32_t i = 0; i < n; ++i) {
        void* a = ResolveFlagOnly(reinterpret_cast<uint32_t*>(arr[i]));
        if (a) reinterpret_cast<Vt1Fn>(VtOf(a)[13])(a, arg);
    }
}

// slot 18 / 19, X360 sub_82189E78 / sub_82189F00: every addon (flag-only) vt[14]() / vt[15]()
extern "C" void __fastcall DwcSlot18(uint8_t* self, void*) {
    uint32_t* arr; uint32_t n;
    if (!AddonArray(self, &arr, &n)) return;
    for (uint32_t i = 0; i < n; ++i) {
        void* a = ResolveFlagOnly(reinterpret_cast<uint32_t*>(arr[i]));
        if (a) reinterpret_cast<Vt0Fn>(VtOf(a)[14])(a);
    }
}
extern "C" void __fastcall DwcSlot19(uint8_t* self, void*) {
    uint32_t* arr; uint32_t n;
    if (!AddonArray(self, &arr, &n)) return;
    for (uint32_t i = 0; i < n; ++i) {
        void* a = ResolveFlagOnly(reinterpret_cast<uint32_t*>(arr[i]));
        if (a) reinterpret_cast<Vt0Fn>(VtOf(a)[15])(a);
    }
}

// ---- the two engine calls PC lost ------------------------------------------------------------------
// World post-load (PC sub_952F20 == X360 sub_824C60B8). X360 does `comp+8 = world; comp->vt[12]()`
// per component inside one loop; PC runs the assignment loop, and this runs vt[12] right after it,
// before sub_934E20 / sub_8822C0 -- the same point relative to everything that follows.
extern "C" void __cdecl WorldPostLoad(uint8_t* world) {
    __try {
        uint32_t* arr = *reinterpret_cast<uint32_t**>(world + WORLD_COMPONENTS);
        uint32_t  n   = *reinterpret_cast<uint32_t*>(world + WORLD_COMPONENTS + 4) & 0x3FFF;
        if (!arr || !n || IsBadReadPtr(arr, n * 4)) return;
        for (uint32_t i = 0; i < n; ++i) {
            void* c = ResolveModeAware(reinterpret_cast<uint32_t*>(arr[i]));
            if (!c || IsBadReadPtr(c, 4) || VtOf(c) != g_dwcVt) continue;
            Log("world %p post-load: DLCWorldComponent %p -> vt[12] (thread %lu)",
                world, c, GetCurrentThreadId());
            reinterpret_cast<Vt0Fn>(VtOf(c)[12])(c);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("world %p post-load: FAULT %08X", world, GetExceptionCode());
    }
}

// World slot 8 (PC sub_942F90 == X360 sub_824AFAC0): X360 first calls every component's vt[13]
// (flag-only resolve), then runs the teardown PC still has.
extern "C" void __cdecl WorldTeardown(uint8_t* world) {
    __try {
        if (IsBadReadPtr(world, 96)) return;
        uint32_t* arr = *reinterpret_cast<uint32_t**>(world + WORLD_COMPONENTS);
        uint32_t  n   = *reinterpret_cast<uint32_t*>(world + WORLD_COMPONENTS + 4) & 0x3FFF;
        if (!arr || !n || IsBadReadPtr(arr, n * 4)) return;
        for (uint32_t i = 0; i < n; ++i) {
            void* c = ResolveFlagOnly(reinterpret_cast<uint32_t*>(arr[i]));
            if (!c || IsBadReadPtr(c, 4) || VtOf(c) != g_dwcVt) continue;
            Log("world %p slot 8: DLCWorldComponent %p -> vt[13] (thread %lu)",
                world, c, GetCurrentThreadId());
            reinterpret_cast<Vt0Fn>(VtOf(c)[13])(c);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("world %p slot 8: FAULT %08X", world, GetExceptionCode());
    }
}

// 0x953091: `jnz loc_952FC0` closes the comp+8 loop; flags come from `cmp edi, edx` at 0x95308B.
__declspec(naked) void PostLoadStub() {
    __asm {
        jz   loop_done
        jmp  dword ptr [g_postLoadLoopTop]
    loop_done:
        pushad
        pushfd
        push ebx                        // ebx = the World (this)
        call WorldPostLoad
        add  esp, 4
        popfd
        popad
        jmp  dword ptr [g_postLoadAfter]
    }
}

// 0x942F90: `push esi / mov esi,ecx / mov ecx,[esi+30h]` -- 6 bytes of whole instructions.
__declspec(naked) void WorldSlot8Stub() {
    __asm {
        pushad
        pushfd
        push ecx
        call WorldTeardown
        add  esp, 4
        popfd
        popad
        push esi
        mov  esi, ecx
        mov  ecx, [esi+30h]
        jmp  dword ptr [g_worldSlot8Resume]
    }
}

static bool PatchJmp6(uintptr_t at, const uint8_t expect[6], void* to, const char* what) {
    uint8_t* p = reinterpret_cast<uint8_t*>(at);
    if (memcmp(p, expect, 6) != 0) {
        Log("%s patch: unexpected bytes at %08x (%02x %02x %02x %02x %02x %02x) -- not patching",
            what, at, p[0], p[1], p[2], p[3], p[4], p[5]);
        return false;
    }
    DWORD old;
    if (!VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old)) {
        Log("%s patch: VirtualProtect failed (%lu)", what, GetLastError());
        return false;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4); p[5] = 0x90;
    VirtualProtect(p, 6, old, &old);
    Log("%s patch: %08x -> %p", what, at, to);
    return true;
}

// ---- init ------------------------------------------------------------------------------------------
extern "C" __declspec(dllexport) bool DwcInit(const DwcHost* host) {
    if (!host || host->size < sizeof(DwcHost) || host->abiVersion != DWC_ABI_VERSION ||
        !host->LogV || !host->CfgHas || !host->ClassVtable)
        return false;
    g_host = host;
    g_noMissionAddon = CfgHas("DWC_NO_MISSION_ADDON");
    g_noGameplayAddon = CfgHas("DWC_NO_GAMEPLAY_ADDON");
    g_noSettingsAddon = CfgHas("DWC_NO_SETTINGS_ADDON");

    for (auto& r : g_rows) {
        r.vt = host->ClassVtable(r.hash);
        Log("class %-26s %08X vtable %p", r.name, r.hash, r.vt);
    }
    g_dwcVt = g_rows[0].vt;
    if (!g_dwcVt) { Log("DLCWorldComponent has no vtable row -- nothing installed"); return false; }

    g_dwcVt[12] = reinterpret_cast<void*>(&DwcSlot12);
    g_dwcVt[13] = reinterpret_cast<void*>(&DwcSlot13);
    g_dwcVt[14] = reinterpret_cast<void*>(&DwcSlot14);
    g_dwcVt[15] = reinterpret_cast<void*>(&DwcSlot15);
    g_dwcVt[16] = reinterpret_cast<void*>(&DwcSlot16);
    g_dwcVt[17] = reinterpret_cast<void*>(&DwcSlot17);
    g_dwcVt[18] = reinterpret_cast<void*>(&DwcSlot18);
    g_dwcVt[19] = reinterpret_cast<void*>(&DwcSlot19);

    for (auto& r : g_rows) {
        if (!r.addon || !r.vt) continue;
        r.vt[12] = reinterpret_cast<void*>(&AddonSlot12);
        r.vt[13] = reinterpret_cast<void*>(&AddonSlot13);
        r.vt[14] = reinterpret_cast<void*>(&AddonSlot14);
        r.vt[15] = reinterpret_cast<void*>(&AddonSlot15);
        r.vt[16] = reinterpret_cast<void*>(&AddonSlot16);
        if (r.hash == 0xFB98F9B8u) {
            r.vt[12] = reinterpret_cast<void*>(&MissionAddonApply);
            r.vt[13] = reinterpret_cast<void*>(&MissionAddonUnapply);
        }
        if (r.hash == 0x4252BF9Cu) {        // DLCGameplaySettingsAddon
            r.vt[12] = reinterpret_cast<void*>(&GameplaySettingsAddonApply);
            r.vt[13] = reinterpret_cast<void*>(&GameplaySettingsAddonUnapply);
        }
        if (r.hash == 0x5939F4B8u) {        // DLCGamePlayAddon
            r.vt[14] = reinterpret_cast<void*>(&GamePlayAddonActivate);
            r.vt[15] = reinterpret_cast<void*>(&GamePlayAddonDeactivate);
        }
    }
    Log("installed DLCWorldComponent slots 12..19 and DLCAddon slots 12..16 (mission addon %s, gameplay addon %s, settings addon %s)",
        g_noMissionAddon ? "DISABLED by DWC_NO_MISSION_ADDON" : "ported",
        g_noGameplayAddon ? "DISABLED by DWC_NO_GAMEPLAY_ADDON" : "ported",
        g_noSettingsAddon ? "DISABLED by DWC_NO_SETTINGS_ADDON" : "ported");

    if (CfgHas("DWC_NO_ENGINE_CALLS")) {
        Log("DWC_NO_ENGINE_CALLS: post-load vt[12] / World slot 8 vt[13] NOT restored");
    } else {
        static const uint8_t kPostLoad[6] = { 0x0F, 0x85, 0x29, 0xFF, 0xFF, 0xFF };
        static const uint8_t kSlot8[6]    = { 0x56, 0x8B, 0xF1, 0x8B, 0x4E, 0x30 };
        PatchJmp6(ADDR_POSTLOAD_LOOP_JNZ, kPostLoad, reinterpret_cast<void*>(&PostLoadStub),   "world post-load");
        PatchJmp6(ADDR_WORLD_SLOT8,       kSlot8,    reinterpret_cast<void*>(&WorldSlot8Stub), "World slot 8");
    }
    return true;
}

BOOL APIENTRY DllMain(HMODULE, DWORD, LPVOID) { return TRUE; }
