// energize.dll: the DLC Energize magic plate (MagicType_Energizer), ported from PS3/X360.
//
// The PC exe has no energize code. This DLL hooks the plate activation and collision paths, runs
// each EnergizeObject's three-stage wall cycle from dinput8's main-thread tick, pins the two
// energize FX resources, and exposes the Cheat Engine plate/wall toggles. See host_api.h for what
// it takes from dinput8.dll. DLC_NO_ENERGIZE in dlc_dll.cfg switches the plate behaviour off.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "host_api.h"
#include "../common/exe_addr.h"

static const EnergizeHost* g_host = nullptr;

static void Log(const char* fmt, ...) {
    if (!g_host || !g_host->LogV) return;
    va_list ap; va_start(ap, fmt); g_host->LogV(fmt, ap); va_end(ap);
}
static bool CfgHas(const char* key) { return g_host && g_host->CfgHas && g_host->CfgHas(key); }

static const uintptr_t ADDR_GAME_TIME_MS    = EXE(0x00F312E8);   // qword, ms, stops while paused
static const uintptr_t ADDR_PAUSE_REQUESTS  = EXE(0x00F3332C);   // -> +4, count = packed & 0x3FFF

static void* EnergizeObjectVtable() {
    return (g_host && g_host->energizeObjectVtable) ? *g_host->energizeObjectVtable : nullptr;
}

// Game clock in ms, low dword (wraps at 49.7 days; callers use wrap-safe differences). No
// GetTickCount fallback before the clock runs: different origin. Zero is safe; nothing arms before
// gameplay.
static uint32_t GameTimeMs() {
    __try { return *reinterpret_cast<uint32_t*>(ADDR_GAME_TIME_MS); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// Every elapsed in this file goes through here. The game clock steps once per frame (sub_4F4340),
// and the energize code samples it from the collision hook and from our main-loop tick, so `then`
// can be one step ahead of `now`. Signed: a slightly future timestamp reads as "just happened".
static int32_t MsSince(uint32_t now, uint32_t then) {
    return static_cast<int32_t>(now - then);
}

// diagnostic only: a frozen clock already freezes every elapsed
static bool GamePaused() {
    __try {
        const uint32_t list = *reinterpret_cast<uint32_t*>(ADDR_PAUSE_REQUESTS);
        if (!list || IsBadReadPtr(reinterpret_cast<void*>(list), 8)) return false;
        return (*reinterpret_cast<uint32_t*>(list + 4) & 0x3FFF) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static const uintptr_t ADDR_PLATE_ACTIVATE = EXE(0x006DEC90);
static bool     g_inOurPlateCall = false;
static bool     g_energizeArmed  = false;
static void*    g_lastActivatedPlate = nullptr;
static int      g_plateCallLog   = 0;
static uint8_t  g_plateOrig[8];
static uintptr_t g_plateResume   = 0;

// Cheat Engine toggles (exported for easy access):
extern "C" {
    __declspec(dllexport) uint32_t g_togglePlates         = 2;    // 2 = hands off (DLCGamePlayAddon owns plates), 1/0 = manual force on/off once
    __declspec(dllexport) uint32_t g_toggleWalls          = 0;    // 0 = Auto (Plate-triggered 7s), 1 = Force Active, 2 = Force Inactive
    __declspec(dllexport) uint32_t g_toggleArm            = 0;    // Write 1 to trigger Energize cycle immediately
    __declspec(dllexport) float    g_energizeRemainingSec = 0.0f; // Countdown timer in seconds (read-only)
}

extern "C" void __cdecl LogPlateActivate(void* pm, void* plate, int flag) {
    if (g_inOurPlateCall) return;                 // our own polling, not the player
    if (g_plateCallLog < 60) {
        ++g_plateCallLog;
        Log("[dlc] PLATE ACTIVATE (engine): pm=%p plate=%p flag=%d", pm, plate, flag);
    }
    // do not arm here: sub_6DEC90 also runs during level load and plate activation; OnPlateBounce arms
}

__declspec(naked) void PlateActivateProbe() {
    __asm {
        pushad
        pushfd
        // at entry: [esp+0] ret, [esp+4] plate, [esp+8] flag, ecx = powers manager; pushad + pushfd = 36
        // bytes, and each push below shifts it again
        mov  eax, [esp + 44]          // flag   (entry esp + 8, +36)
        push eax
        mov  eax, [esp + 44]          // plate  (entry esp + 4, +36 +4 for the push above)
        push eax
        push ecx                      // powers manager
        call LogPlateActivate
        add  esp, 12
        popfd
        popad
        jmp  dword ptr [g_plateResume]
    }
}

static bool PatchPlateActivateProbe() {
    DWORD op;
    uint8_t* q = reinterpret_cast<uint8_t*>(ADDR_PLATE_ACTIVATE);
    if (!VirtualProtect(q, 8, PAGE_EXECUTE_READWRITE, &op)) return false;
    memcpy(g_plateOrig, q, 8);
    uint8_t* tr = reinterpret_cast<uint8_t*>(VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE,
                                                          PAGE_EXECUTE_READWRITE));
    if (!tr) { VirtualProtect(q, 8, op, &op); return false; }
    // sub_6DEC90's prologue, 8 bytes, checked byte for byte:
    //     83 EC 08        sub  esp, 8
    //     53              push ebx
    //     8B 5C 24 10     mov  ebx, [esp+10h]
    // The probe restores esp exactly, so the relocated [esp+10h] still addresses the argument.
    static const uint8_t kPrologue[8] = { 0x83,0xEC,0x08, 0x53, 0x8B,0x5C,0x24,0x10 };
    const int keep = 8;
    if (memcmp(q, kPrologue, keep) != 0) {
        VirtualProtect(q, 8, op, &op);
        Log("[dlc] plate-activate probe: unexpected prologue %02X %02X %02X %02X %02X %02X %02X %02X,"
            " NOT patching", q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7]);
        return false;
    }
    memcpy(tr, q, keep);
    tr[keep] = 0xE9;
    *reinterpret_cast<int32_t*>(tr + keep + 1) =
        static_cast<int32_t>((ADDR_PLATE_ACTIVATE + keep) - reinterpret_cast<uintptr_t>(tr + keep + 5));
    g_plateResume = reinterpret_cast<uintptr_t>(tr);
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&PlateActivateProbe)
                                       - (ADDR_PLATE_ACTIVATE + 5));
    q[0] = 0xE9; memcpy(q + 1, &rel, 4);
    for (int i = 5; i < keep; ++i) q[i] = 0x90;
    VirtualProtect(q, 8, op, &op);
    Log("[dlc] plate-activate probe: installed at %#x (relocated %d bytes)",
        ADDR_PLATE_ACTIVATE, keep);
    return true;
}

static void EnergizeParamsTick(void* params, void* ctx);
static void* g_lastActivatedParams = nullptr;
static void TracePlateUse(uint32_t type, void* ctx, void* params);
static void TraceArm(void* params, void* ctx);

extern "C" void __cdecl OnPlateBounce(void* params, void* plate) {
    if (!params) return;
    __try {
        uint32_t type = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(params) + 4);
        Log("[dlc] PLATE BOUNCE: plate=%p params=%p type=%u", plate, params, type);
        if (type == 6) { // MagicType_Energizer
            static uint32_t s_lastBounceTime = 0;
            static void* s_lastBouncePlate = nullptr;
            uint32_t now = GameTimeMs();
            if (s_lastBouncePlate != plate || MsSince(now, s_lastBounceTime) > 3000) {
                s_lastBouncePlate = plate;
                s_lastBounceTime = now;
                Log("[dlc] ENERGIZE PLATE BOUNCED! Triggering energize cycle for plate=%p", plate);
                g_energizeArmed = true;
                g_lastActivatedPlate = plate;
                g_lastActivatedParams = params;
                EnergizeParamsTick(params, plate);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] OnPlateBounce: FAULTED");
    }
}

static const uintptr_t ADDR_SUB_5A86A0 = EXE(0x005A86A0);
static uintptr_t g_resume5A86A0 = EXE(0x005A86A5);

extern "C" void __cdecl OnPlateEventDispatch(void* thisPtr, void* a2, void* a3) {
    if (!a2) return;
    __try {
        uint8_t* p2 = reinterpret_cast<uint8_t*>(a2);
        void* candidateParams = nullptr;
        uint32_t plateType = 0;

        // a2 is params + 8 (OnUseEvent) or params + 16 (ActivationFXs)
        // candidate 1: a2 == params + 8
        uint32_t type1 = *reinterpret_cast<uint32_t*>(p2 - 4);
        bool onUseEvent = false;
        if (type1 >= 1 && type1 <= 7) {
            candidateParams = p2 - 8;
            plateType = type1;
            onUseEvent = true;
        } else {
            // candidate 2: a2 == params + 16
            uint32_t type2 = *reinterpret_cast<uint32_t*>(p2 - 12);
            if (type2 >= 1 && type2 <= 7) {
                candidateParams = p2 - 16;
                plateType = type2;
            }
        }

        static uint32_t s_lastLog = 0;
        uint32_t now = GameTimeMs();        // the re-trigger debounce below is gameplay timing
        if (candidateParams && plateType != 0) {
            if (MsSince(now, s_lastLog) > 1000) {
                s_lastLog = now;
                Log("[dlc] PLATE EVENT DISPATCH: params=%p type=%u ctx=%p this=%p a2=%p",
                    candidateParams, plateType, a3, thisPtr, a2);
            }
            if (plateType == 6) { // MagicType_Energizer
                static uint32_t s_lastDispatchTime = 0;
                static void* s_lastDispatchPlate = nullptr;
                if (s_lastDispatchPlate != a3 || MsSince(now, s_lastDispatchTime) > 3000) {
                    s_lastDispatchPlate = a3;
                    s_lastDispatchTime = now;
                    Log("[dlc] >>> ENERGIZER PLATE ACTIVATED (type 6)! params=%p ctx=%p <<<", candidateParams, a3);
                    TraceArm(candidateParams, a3);
                    g_energizeArmed = true;
                    g_lastActivatedPlate = a3;
                    g_lastActivatedParams = candidateParams;
                    EnergizeParamsTick(candidateParams, a3);
                }
            }
            if (onUseEvent) TracePlateUse(plateType, a3, candidateParams);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] OnPlateEventDispatch: FAULTED");
    }
}

__declspec(naked) void PlateEventHook() {
    __asm {
        push ecx           // save original ecx
        push [esp + 12]    // a3 (shifted by 4 due to push ecx)
        push [esp + 12]    // a2 (shifted by 4 + 4)
        push ecx           // this
        call OnPlateEventDispatch
        add  esp, 12       // pop this, a2, a3
        pop  ecx           // restore original ecx

        // displaced prologue of sub_5A86A0 (5 bytes):
        // 5A86A0: 51          push ecx
        // 5A86A1: 56          push esi
        // 5A86A2: 8B 71 48    mov  esi, [ecx+48h]
        push ecx
        push esi
        mov  esi, [ecx + 48h]
        jmp  [g_resume5A86A0]
    }
}

static bool PatchPlateEventHook() {
    DWORD oldProtect;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_5A86A0);
    static const uint8_t kExpected[5] = { 0x51, 0x56, 0x8B, 0x71, 0x48 };
    if (memcmp(p, kExpected, 5) != 0) {
        Log("[dlc] PatchPlateEventHook: unexpected prologue at 0x%p: %02X %02X %02X %02X %02X",
            p, p[0], p[1], p[2], p[3], p[4]);
        return false;
    }
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] PatchPlateEventHook: VirtualProtect failed %lu", GetLastError());
        return false;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&PlateEventHook) - (ADDR_SUB_5A86A0 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
    Log("[dlc] PatchPlateEventHook: hooked sub_5A86A0 plate event dispatcher at 0x%08X", ADDR_SUB_5A86A0);
    return true;
}

// Collision owner resolver sub_844DB0 resolves the surface sound/material of a hit. At 0x844DCC it
// calls (*(v3->vtable + 0xD8))(v3, hitRecord[0x42]) without checking v3, the owner entity, which
// is null on phantom or inert shapes such as an energize wall. Returning 0 lets sub_61BBF0 register
// the hit and stop the player, without the impact sound.
static const uintptr_t ADDR_SUB_844DB0 = EXE(0x00844DB0);
static void RecordWallContact(void* hitRecord);

extern "C" int __cdecl SafeSub844DB0(void* hitRecord) {
    if (!hitRecord) return 0;
    __try {
        uint8_t* b = reinterpret_cast<uint8_t*>(hitRecord);
        uint32_t* refObj = *reinterpret_cast<uint32_t**>(b + 0x3C);
        if (!refObj || IsBadReadPtr(refObj, 12)) return 0;
        if ((refObj[2] & 0x10000000) == 0) {
            RecordWallContact(hitRecord);
            return 0;
        }
        uint32_t v3 = refObj[0];
        if (!v3 || IsBadReadPtr(reinterpret_cast<void*>(v3), 4)) return 0;
        uint32_t vt = *reinterpret_cast<uint32_t*>(v3);
        if (!vt || IsBadReadPtr(reinterpret_cast<void*>(vt), 0xDC)) return 0;
        typedef int (__thiscall *Fn216)(uint32_t, uint32_t);
        int v4 = reinterpret_cast<Fn216>(*reinterpret_cast<uintptr_t*>(vt + 0xD8))(v3, b[0x42]);
        if (!v4 || IsBadReadPtr(reinterpret_cast<void*>(v4), 64)) return 0;
        uint32_t v4_vt = *reinterpret_cast<uint32_t*>(v4);
        if (!v4_vt || IsBadReadPtr(reinterpret_cast<void*>(v4_vt), 0x40)) return 0;
        typedef int (__thiscall *Fn60)(int, uint32_t);
        return reinterpret_cast<Fn60>(*reinterpret_cast<uintptr_t*>(v4_vt + 0x3C))(v4, *reinterpret_cast<uint16_t*>(b + 0x40));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

__declspec(naked) void Sub844DB0Hook() {
    __asm {
        push ecx
        call SafeSub844DB0
        add  esp, 4
        retn
    }
}

static bool PatchSub844DB0() {
    DWORD oldProtect;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_844DB0);
    static const uint8_t kExpected[5] = { 0x56, 0x8B, 0xF1, 0x8B, 0x46 };
    if (memcmp(p, kExpected, 5) != 0) {
        Log("[dlc] PatchSub844DB0: unexpected prologue at 0x%p: %02X %02X %02X %02X %02X",
            p, p[0], p[1], p[2], p[3], p[4]);
        return false;
    }
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] PatchSub844DB0: VirtualProtect failed %lu", GetLastError());
        return false;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Sub844DB0Hook) - (ADDR_SUB_844DB0 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
    Log("[dlc] PatchSub844DB0: hooked sub_844DB0 collision surface resolver at 0x%08X", ADDR_SUB_844DB0);
    return true;
}

static const uintptr_t kExe5A86A0 = EXE(0x005A86A0);
__declspec(naked) void PlateBounceFxHook() {
    __asm {
        // at entry: [esp+0] ret to sub_5D31B0 (0x5D32A4), [esp+4] a2 (params + 0x10), [esp+8] a3 (edi,
        // plate entity); ecx = this for sub_5A86A0, ebx = params, edi = plate entity

        // 1. duplicate the args for sub_5A86A0
        push dword ptr [esp + 8]   // push a3 (plate entity)
        push dword ptr [esp + 8]   // push a2 (params + 0x10)
        // ecx is still this
        mov  eax, kExe5A86A0
        call eax                   // sub_5A86A0(this=ecx, a2, a3) -> returns in eax, pops 8 bytes (the 2 copies we pushed)

        // [esp+0] ret to sub_5D31B0, [esp+4] a2, [esp+8] a3

        // 2. OnPlateBounce(params=ebx, plate=edi)
        push eax                   // save return value of sub_5A86A0
        push edi                   // arg2: plate
        push ebx                   // arg1: params
        call OnPlateBounce         // cdecl: OnPlateBounce(params, plate)
        add  esp, 8                // pop args (params, plate)
        pop  eax                   // restore return value of sub_5A86A0

        // 3. back to sub_5D31B0, popping a2 and a3
        ret  8
    }
}

static bool PatchPlateBounceHook() {
    DWORD oldProtect;
    uint8_t* p = reinterpret_cast<uint8_t*>(EXE(0x005D329F));
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] PatchPlateBounceHook: VirtualProtect failed %lu", GetLastError());
        return false;
    }
    if (p[0] != 0xE8) {
        VirtualProtect(p, 5, oldProtect, &oldProtect);
        Log("[dlc] PatchPlateBounceHook: unexpected opcode %02X at 0x005D329F", p[0]);
        return false;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&PlateBounceFxHook) - (EXE(0x005D329F) + 5));
    p[0] = 0xE8;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
    Log("[dlc] PatchPlateBounceHook: hooked sub_5D31B0 plate bounce at 0x005D329F");
    return true;
}

// DLC Energize magic plate: the wall behaviour, ported from PS3.
// PC has no energize code (plate family: Dash/Float/FlyOnBeam/Grapple/Rebound/Target). PS3 adds
// MagicType_Energizer (type 6) and EnergizeObject. MagicPlateEnergizeComponentParams inherits
// MagicPlateRebound's vtable, so without this an energize plate acts as a rebound plate.
//
// PS3:
//   MagicPlateEnergizeComponentParams slot 10 = sub_7FEB38: walks params+0x40
//     (EnergizeObjectList) and calls slot 10 on each element.
//   EnergizeObject slot 10 = sub_84E278: one-time init, then three timed stages; each fires an
//     ActionEvent array, A/B bring up the walls from +0x20 / +0x24, C releases them.
// PC's activation path sub_6DEC90 never dispatches to a params virtual, so the tick is driven from
// our main-loop hook instead of a vtable override.
//
// FX bindings (structural twins):
//   spawn   PC sub_7EE470(&outRef, fxTemplate, wallEntity)  ==  PS3 sub_596308 -> sub_BADEA8
//           manager = *(wallEntity + K) -> +0x30   (K: PC 116, PS3 100)
//   stop    PC sub_7EE500(&inRef, wallEntity)               ==  PS3 sub_5B2050
//           destroys only when the queried state != 2
static const uintptr_t ADDR_SPAWN_FX = EXE(0x007EE470);   // __cdecl (volatile signed __int32** outRef, void* fxTemplate, void* targetEntity)
static const uintptr_t ADDR_STOP_FX  = EXE(0x007EE500);   // __cdecl (void** inRef, void* targetEntity)
static const uint32_t  UID_FX_APPEAR = 0x8BD58000;   // FX_Energizer_Appearance
static const uint32_t  UID_FX_WARN   = 0x8385B98F;   // FX_Energizer_Warning
// Diagnostic helpers:
//   sub_534F20(uid) -> the live object registered under uid, or null (the handle manager
//                    sub_513920 asks the same). __thiscall: ecx = *0xF0E864, as at retail's
//                    call site sub_5137B0+0x26 (`mov ecx, dword_F0E864 ; push uid ; call`).
//   byte_E46324     registry-enabled gate tested first by sub_534F20 and sub_534F70
static const uintptr_t ADDR_FIND_BY_UID        = EXE(0x00534F20);
static const uintptr_t ADDR_UID_REGISTRY       = EXE(0x00F0E864);   // holds the registry pointer
static const uintptr_t ADDR_UID_REGISTRY_FLAG  = EXE(0x00E46324);
static const uint32_t  UID_FX_GRAPPLE_ENTER    = 0x4D6F4066;   // FX_PWR_Grapple_Enter, control from the same bundle
static const uint32_t  UID_WALL_ENTITY_01      = 0x8D80926C;   // DLC_BBL09_LDM_ENERGIZEWALL, known to resolve
static int g_fxProbeLog = 0;
static const uintptr_t ADDR_STAGE_GLOBAL_A = EXE(0x0040C9D0);   // returns off_E2DFA4
static const uintptr_t ADDR_STAGE_GLOBAL_B = EXE(0x0068E220);   // returns off_E5A348
static const uintptr_t ADDR_GET_POWERS_MGR = EXE(0x006CAE20);

typedef void* (__cdecl *SpawnFxFn)(void** outRef, void* fxTemplate, void* targetEntity);
typedef int (__cdecl *StopFxFn)(void** inRef, void* targetEntity);
typedef void* (__cdecl *StageGlobalFn  )();
typedef void* (__cdecl *GetPowersMgrFn2)(int);

static bool g_energizeEnabled = false;
static int  g_energizeLogged  = 0;
static int  g_energizeScanLog = 0;
static int  g_energizeTypeLog = 0;

// a reference slot points to a ref object whose target is valid only with bit 0x10000000 in
// word[2] (sub_6DEC90's idiom)
static void* DerefRefSlot(void* slotValue) {
    uint32_t* r = reinterpret_cast<uint32_t*>(slotValue);
    if (!r) return nullptr;
    if ((r[2] & 0x10000000) == 0) return nullptr;
    return reinterpret_cast<void*>(r[0]);
}

// DArray: base at +0, packed count at +4
static inline void** ArrayBase(void* obj, uint32_t off) {
    return *reinterpret_cast<void***>(reinterpret_cast<uint8_t*>(obj) + off);
}
static inline uint32_t ArrayCount(void* obj, uint32_t off) {
    // count = low 14 bits, capacity bits 14..27 (the engine reads `word & 0x3FFF`, e.g. sub_6E5E40)
    return *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(obj) + off + 4) & 0x3FFF;
}

// PS3 sub_7F70C8: fire every ActionEvent whose game-stage window lies inside the current one. PC's
// sub_6DEC90 tests two globals (sub_40C9D0, then sub_68E220) and fails only outside both; mirrored.
// Slots: PS3 N = PC N-1 (Deserialize PS3 3 / PC 2; stage-range getter PS3 +0x18 / PC +0x14), so
// PS3 +0x18 -> PC vt[5], PS3 +0x28 -> PC vt[9].
static bool StageWindowAllows(void* obj) {
    __try {
        void** vt = *reinterpret_cast<void***>(obj);
        typedef void* (__thiscall *GetRangeFn)(void*);
        void* range = reinterpret_cast<GetRangeFn>(vt[5])(obj);
        if (!range) return true;
        uint8_t* rp = reinterpret_cast<uint8_t*>(range);
        uint16_t lo = *reinterpret_cast<uint16_t*>(rp + 100);
        uint16_t hi = *reinterpret_cast<uint16_t*>(rp + 102);
        const uintptr_t globals[2] = { ADDR_STAGE_GLOBAL_A, ADDR_STAGE_GLOBAL_B };
        for (int g = 0; g < 2; ++g) {
            void* st = reinterpret_cast<StageGlobalFn>(globals[g])();
            if (!st) continue;
            uint8_t* sp = reinterpret_cast<uint8_t*>(st);
            uint16_t slo = *reinterpret_cast<uint16_t*>(sp + 100);
            uint16_t shi = *reinterpret_cast<uint16_t*>(sp + 102);
            if (lo >= slo && hi <= shi) return true;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void FireActionEventArray(void* owner, uint32_t off, const char* what) {
    __try {
        void**   base = ArrayBase(owner, off);
        uint32_t n    = ArrayCount(owner, off);
        if (!base || n == 0 || n > 256) return;
        for (uint32_t i = 0; i < n; ++i) {
            void* ev = DerefRefSlot(base[i]);
            if (!ev) continue;
            if (!StageWindowAllows(ev)) continue;
            void** vt = *reinterpret_cast<void***>(ev);
            typedef void (__thiscall *FireFn)(void*);
            reinterpret_cast<FireFn>(vt[9])(ev);
            // Diagnostic (voice lines go silent after the plates): which event classes fire
            static int s_fireLog = 0;
            if (s_fireLog < 200) {
                ++s_fireLog;
                const char* cls = "?";
                __try {
                    typedef uint32_t (__thiscall* DescFn)(void*);
                    const uint32_t desc = reinterpret_cast<DescFn>(vt[5])(ev);
                    if (desc && !IsBadReadPtr(reinterpret_cast<void*>(desc + 0x20), 4)) {
                        const char* c = *reinterpret_cast<const char**>(desc + 0x20);
                        if (c && !IsBadStringPtrA(c, 64)) cls = c;
                    }
                } __except (EXCEPTION_EXECUTE_HANDLER) { }
                const uint32_t* w = reinterpret_cast<const uint32_t*>(ev);
                Log("[dlc] energize: fired %s[%u] %s obj=%p vt=%p  +4..+20: %08X %08X %08X %08X %08X",
                    what, i, cls, ev, vt, w[1], w[2], w[3], w[4], w[5]);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] energize: FAULT firing %s", what);
    }
}

// the wall Entity handle: PS3 +4, PC +0x3C (see g_fields_cf2d0f0a); read only through this
static const uint32_t EO_WALL = 0x3C;

// The wall's volume block sits at the X360 offset on a PC Entity:
//     +164  min (3 floats)
//     +176  max (3 floats)
//     +188  shape type (0 = box)
//     +192  pointer to the transform (the entity's own matrix at +16)
// sub_82255C70's box branch reads the translation at +48 of that transform, so the position is
// entity + 16 + 48 = 64: translation is the 4th row of the matrix, not the 4th column.
static const uint32_t ENT_MATRIX = 16;    // 4x4 row-major; rows 0..2 are the basis, row 3 = pos
static const uint32_t ENT_VOLUME = 164;   // A(3) at +0, B(3) at +12, type at +24, transform at +28

// X360 passes the margin to sub_82255C70: 4.0 from the wall-run states (10/11/14), 0.5
// (flt_82D666DC) from state 8; the actor is a sphere of that radius
static float    g_energizeMargin  = 4.0f;    // cfg DLC_ENERGIZE_MARGIN (X360: 4.0, or 0.5 in state 8)
static uint32_t g_energizeCrossMs = 10000;   // cfg DLC_ENERGIZE_CROSS_MS; 0 disables the rule

static bool ReadVec3(void* base, uint32_t off, float* out) {
    __try {
        uint8_t* b = reinterpret_cast<uint8_t*>(base);
        out[0] = *reinterpret_cast<float*>(b + off);
        out[1] = *reinterpret_cast<float*>(b + off + 4);
        out[2] = *reinterpret_cast<float*>(b + off + 8);
        return (out[0] == out[0]) && (out[1] == out[1]) && (out[2] == out[2]);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Console's box test on PC data: move the point into the wall's frame (subtract the translation,
// project onto each basis row) and compare against the box grown by the margin. `above` reports
// standing on the top face.
static bool PointInWallVolume(void* wall, const float* p, float margin, float* outSlack, bool* above) {
    *outSlack = 1e9f; *above = false;
    if (!wall || IsBadReadPtr(wall, ENT_VOLUME + 32)) return false;
    uint32_t type = 0;
    __try { type = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(wall) + ENT_VOLUME + 24); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }

    float lo[3], hi[3], t[3], r0[3], r1[3], r2[3];
    if (!ReadVec3(wall, ENT_VOLUME,      lo) || !ReadVec3(wall, ENT_VOLUME + 12, hi)) return false;
    if (!ReadVec3(wall, ENT_MATRIX + 48, t)) return false;
    if (!ReadVec3(wall, ENT_MATRIX,      r0) || !ReadVec3(wall, ENT_MATRIX + 16, r1) ||
        !ReadVec3(wall, ENT_MATRIX + 32, r2)) return false;

    const float d[3] = { p[0] - t[0], p[1] - t[1], p[2] - t[2] };
    const float l[3] = { d[0]*r0[0] + d[1]*r0[1] + d[2]*r0[2],
                         d[0]*r1[0] + d[1]*r1[1] + d[2]*r1[2],
                         d[0]*r2[0] + d[1]*r2[1] + d[2]*r2[2] };

    if (type == 1) {                       // sphere: B[0] is the radius
        const float dist = sqrtf(l[0]*l[0] + l[1]*l[1] + l[2]*l[2]);
        *outSlack = dist - (hi[0] + margin);
        return *outSlack <= 0.0f;
    }
    // worst axis overshoot; <= 0 = inside the grown box
    float worst = -1e9f;
    for (int i = 0; i < 3; ++i) {
        const float over = (l[i] < lo[i]) ? (lo[i] - l[i] - margin)
                         : (l[i] > hi[i]) ? (l[i] - hi[i] - margin) : -margin;
        if (over > worst) worst = over;
    }
    *outSlack = worst;

    // Top face: the up axis is the local axis whose world direction is most vertical (row_i[2] is
    // axis i's world Z; its sign says which end is up), and the test uses the ungrown box, because the
    // actor's origin is at his feet and the margin would swallow standing on top.
    int   up = 2;
    float best = -1.0f;
    const float* rows[3] = { r0, r1, r2 };
    for (int i = 0; i < 3; ++i) {
        const float a = (rows[i][2] < 0.0f) ? -rows[i][2] : rows[i][2];
        if (a > best) { best = a; up = i; }
    }
    const float eps = 0.25f;
    *above = (rows[up][2] >= 0.0f) ? (l[up] >= hi[up] - eps) : (l[up] <= lo[up] + eps);
    return worst <= 0.0f;
}

// Actor poll, X360 sub_8262A7B0's stage-C gate. Every update:
//
//     prince = resolve(dword_82E09520 + 16)          // PC: dword_F37F34
//     state  = sub_822103F8(<his action slot>, 1)
//     if (state == 10 || state == 11 || state == 14)
//         if (sub_82255C70(wallVolume, actorPos)) this[55] = 1      // the Prince was on it
//     else if (state == 8)
//         ... same test against a different volume ...
//     ... and again for dword_82E09524 (PC: dword_F37F38) -> this[56]
//
//     stage C fires only when:  deadline && (!this[55] || this[56] == 1) && !touchingRightNow
//
// this[55]/this[56] are sticky for the cycle: once the Prince has been on the wall it waits until
// Elika has been on it too. Singletons: X360 sub_826408A8 / PC sub_6C4080 store 0x62282978
// (BhvPrince) and park in dword_82E09520 / dword_F37F34; sub_82640918 / sub_6C40C0 with 0x63033FAA
// -> dword_F37F38. Each holds the live entity in a reference slot at +16.
static const uintptr_t ADDR_ACTOR_PRINCE = EXE(0x00F37F34);   // X360 dword_82E09520, BhvPrince 62282978
static const uintptr_t ADDR_ACTOR_ELIKA  = EXE(0x00F37F38);   // X360 dword_82E09524,          63033FAA
static const uint32_t  ACTOR_ENTITY_SLOT = 16;           // ref slot -> the live entity

static int   g_energizeVolDump   = 0;

// the entity a tracker points at, or null
static void* EnergizeActor(uintptr_t holderGlobal) {
    __try {
        const uint32_t holder = *reinterpret_cast<uint32_t*>(holderGlobal);
        if (!holder || IsBadReadPtr(reinterpret_cast<void*>(holder), ACTOR_ENTITY_SLOT + 4)) return nullptr;
        void* slot = *reinterpret_cast<void**>(holder + ACTOR_ENTITY_SLOT);
        return DerefRefSlot(slot);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

// translation from the entity's transform (row 3)
static bool EntityPos(void* e, float* out) {
    if (!e || IsBadReadPtr(e, ENT_MATRIX + 64)) return false;
    return ReadVec3(e, ENT_MATRIX + 48, out);
}

// Diagnostic: one-shot dump of the wall's volume block, three walls
static void DumpWallVolume(void* wall) {
    if (g_energizeVolDump >= 3 || !wall || IsBadReadPtr(wall, 200)) return;
    ++g_energizeVolDump;
    __try {
        uint8_t* b = reinterpret_cast<uint8_t*>(wall);
        Log("[dlc] energize: wall %p volume probe (X360 keeps 6 floats + type@+24 + flag@+28 "
            "at entity+164):", wall);
        for (uint32_t off = 152; off <= 200; off += 16) {
            Log("[dlc]   +%3u  %10.3f %10.3f %10.3f %10.3f   | %08x %08x %08x %08x", off,
                *reinterpret_cast<float*>(b + off),      *reinterpret_cast<float*>(b + off + 4),
                *reinterpret_cast<float*>(b + off + 8),  *reinterpret_cast<float*>(b + off + 12),
                *reinterpret_cast<uint32_t*>(b + off),   *reinterpret_cast<uint32_t*>(b + off + 4),
                *reinterpret_cast<uint32_t*>(b + off + 8), *reinterpret_cast<uint32_t*>(b + off + 12));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
}

// console's presence test for one actor; standing on the top face (`onTop`) does not hold the wall
static bool ActorOnWall(void* actor, void* wall, float* outSlack, bool* onTop) {
    float p[3];
    *outSlack = 1e9f; *onTop = false;
    if (!EntityPos(actor, p)) return false;
    const bool in = PointInWallVolume(wall, p, g_energizeMargin, outSlack, onTop);
    return in && !*onTop;
}

// Per-EnergizeObject runtime state, in a side table: PS3 keeps the two spawned refs at +160/+164
// and a one-shot flag at +168, but our synthesized objects only have their declared fields written.
// The cycle state lives inside each EnergizeObject, as on console. X360 EnergizeObject vtable 0x82047BD0:
// slot 9 sub_8262A7B0 (update) keeps everything in the object -- initialised byte +168 (first update
// sets it and runs the initial disable sub_82626C10), stage timers +64 / +96 / +128, FX refs +160 / +164,
// "Prince / Elika was on it" +55 / +56 -- and slot 10 sub_825F18F8 clears +168 (reset). The plate params
// (vtable 0x82047BA4) only walk their EnergizeObjectList: slot 9 sub_826016F0 calls each object's
// update, slot 10 sub_82601760 each object's reset. No table, no limit. Ours is allocated at the same
// 176 bytes, zeroed (GenericConstructBySize), and our fields end at +0x3F (the wall ref at +0x3C), so
// the state goes at +0x40.
struct EnergizeState {
    uint32_t magic;        // kEnergizeStateMagic once set up
    uint32_t epoch;        // g_energizeEpoch it belongs to; any other value is a previous world's state
    void*    obj;          // the EnergizeObject this sits in
    void*    ctx;
    int      stage;        // 0 = not started, 1..3 = stage reached
    uint32_t stageAt;      // GameTimeMs() when the current stage began
    void*    spawnedA;
    void*    spawnedB;
    void*    disabledWall; // the wall entity the initial deactivation reached (redone for a new entity)
    uint32_t armOffAt;     // GameTimeMs() of the arm; its turn-off runs on a later frame (0 = none pending)
    uint32_t lastContact;  // GameTimeMs() of last vertical wall contact (wall run / jump)
    uint32_t lastNear;     // GameTimeMs() an actor was last polled inside the wall (console's !v37)
    EnergizeState* nextActive;  // chain of running cycles, for the collision hook
    bool     initialized;  // the initial deactivation has run
    bool     princeWasOn;  // X360 this[55] -- sticky for the whole cycle
    bool     elikaWasOn;   // X360 this[56] -- sticky; the wall waits for BOTH to cross
    bool     linked;       // in the running-cycles chain
};
static const uint32_t EO_STATE            = 0x40;
static const uint32_t EO_SIZE             = 176;    // dlc_classes_data.cpp, PS3 size
static const uint32_t kEnergizeStateMagic = 0x47524E45;   // "ENRG"
static_assert(EO_STATE + sizeof(EnergizeState) <= EO_SIZE, "EnergizeState must fit in the EnergizeObject");

// A save load rebuilds the world while the EnergizeObjects (from the DLCWorld bundle) survive at the same
// addresses; a stale state would skip the initial "hidden and non-solid" pass and claim a finished
// stage, leaving the wall up forever. Console resets each object through params slot 10; we bump an
// epoch instead, which makes every object's state stale at once, and the next tick sets each up again.
static uint32_t       g_energizeEpoch  = 1;
// running cycles (stage != 0), linked through the objects. Only for RecordWallContact, our collision-
// contact second opinion; console has no such hook and decides from its per-object poll alone.
static EnergizeState* g_energizeActive = nullptr;

// collision-hook counters, cleared by the world reset below
static uint32_t g_wcCalls = 0, g_wcTopReject = 0, g_wcRecorded = 0, g_wcNoMatch = 0;

static void ResetEnergizeWorldState() {
    Log("[dlc] energize: world rebuilt -- every wall's cycle state is dropped; the walls re-arm from scratch");
    ++g_energizeEpoch;
    g_energizeActive      = nullptr;
    g_energizeArmed       = false;
    g_lastActivatedPlate  = nullptr;
    g_lastActivatedParams = nullptr;
    g_wcCalls = g_wcTopReject = g_wcRecorded = g_wcNoMatch = 0;
    g_energizeVolDump = 0;
}

static EnergizeState* EnergizeStateFor(void* obj) {
    EnergizeState* s = reinterpret_cast<EnergizeState*>(reinterpret_cast<uint8_t*>(obj) + EO_STATE);
    if (s->magic != kEnergizeStateMagic || s->epoch != g_energizeEpoch) {
        memset(s, 0, sizeof(*s));
        s->magic = kEnergizeStateMagic;
        s->epoch = g_energizeEpoch;
        s->obj   = obj;
    }
    return s;
}

// keeps a running cycle in the chain the collision hook walks; idle ones drop out as the hook passes
static void EnergizeTrackActive(EnergizeState* st) {
    if (st->stage != 0 && !st->linked) {
        st->linked     = true;
        st->nextActive = g_energizeActive;
        g_energizeActive = st;
    }
}

static void RecordWallContact(void* hitRecord) {
    if (!hitRecord) return;
    ++g_wcCalls;
    if (!GameTimeMs()) return;      // clock not live yet: a 0 here becomes "never touched"

    uint8_t* b = reinterpret_cast<uint8_t*>(hitRecord);
    // Diagnostic: the unresolved owner reference itself. sub_844DB0 (the hit's surface material:
    // owner -> vt[54](component index +0x42) -> vt[15](material index +0x40)) has no null check, so on
    // console these hits carry a live owner; here the reference's "target valid" bit is clear.
    {
        static int s_refLog = 0;
        if (s_refLog < 12) {
            ++s_refLog;
            __try {
                const uint32_t* r = *reinterpret_cast<uint32_t**>(b + 0x3C);
                Log("[dlc] energize: unresolved hit owner ref=%p {obj=%08X rc=%08X flags=%08X uid=%08X} "
                    "component=%u material=%u point (%.2f, %.2f, %.2f) normal (%.2f, %.2f, %.2f)",
                    r, r ? r[0] : 0, r ? r[1] : 0, r ? r[2] : 0, r ? r[3] : 0, b[0x42],
                    *reinterpret_cast<uint16_t*>(b + 0x40),
                    *reinterpret_cast<float*>(b + 0), *reinterpret_cast<float*>(b + 4),
                    *reinterpret_cast<float*>(b + 8), *reinterpret_cast<float*>(b + 0x10),
                    *reinterpret_cast<float*>(b + 0x14), *reinterpret_cast<float*>(b + 0x18));
            } __except (EXCEPTION_EXECUTE_HANDLER) { }
        }
    }
    // Collision contact only counts on the wall's faces (grinding, jumping between), not standing on
    // top. Hit normal at b+0x10/+0x14/+0x18; a vertical face has |normal.Z| < 0.5.
    float normZ = *reinterpret_cast<float*>(b + 0x18);
    float absNormZ = (normZ < 0.0f) ? -normZ : normZ;
    if (absNormZ >= 0.5f) {
        // standing on top: no guard
        ++g_wcTopReject;
        return;
    }

    uint32_t now = GameTimeMs();
    uint32_t* refObj = *reinterpret_cast<uint32_t**>(b + 0x3C);
    void* hitEntity = (refObj && !IsBadReadPtr(refObj, 12)) ? reinterpret_cast<void*>(refObj[0]) : nullptr;

    float hx = *reinterpret_cast<float*>(b + 0);
    float hy = *reinterpret_cast<float*>(b + 4);
    float hz = *reinterpret_cast<float*>(b + 8);

    EnergizeState* bestSt = nullptr;
    float bestDistSq = 1e18f;

    // walk the running cycles, unlinking the ones that went idle (or belong to a previous world)
    for (EnergizeState** pp = &g_energizeActive; *pp; ) {
        EnergizeState* st = *pp;
        if (st->epoch != g_energizeEpoch || st->stage == 0) {
            st->linked = false;
            *pp = st->nextActive;
            continue;
        }
        pp = &st->nextActive;
        if (st->stage < 2) continue; // Only active walls
        void** slot = reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(st->obj) + EO_WALL);
        void* wall = DerefRefSlot(*slot);
        if (!wall) continue;

        if (hitEntity && hitEntity == wall) {
            bestSt = st;
            break;
        }

        float wpos[3] = {0, 0, 0};
        if (!ReadVec3(wall, ENT_MATRIX + 48, wpos)) continue;   // 4th ROW, not the 4th column
        float wx = wpos[0], wy = wpos[1], wz = wpos[2];
        float dx = hx - wx;
        float dy = hy - wy;
        float dz = hz - wz;
        float distSq = dx*dx + dy*dy + dz*dz;
        if (distSq < bestDistSq) {
            bestDistSq = distSq;
            bestSt = st;
        }
    }

    static uint32_t s_lastContactLog = 0;
    if (bestSt) {
        bestSt->lastContact = now;
        ++g_wcRecorded;
        if (MsSince(now, s_lastContactLog) > 1000) {
            s_lastContactLog = now;
            Log("[dlc] energize: vertical wall contact (grind/run) on eo=%p! Guard active.", bestSt->obj);
        }
    } else {
        ++g_wcNoMatch;
        for (EnergizeState* st = g_energizeActive; st; st = st->nextActive)
            if (st->stage >= 2) st->lastContact = now;
        if (MsSince(now, s_lastContactLog) > 1000) {
            s_lastContactLog = now;
            Log("[dlc] energize: vertical wall contact (grind/run)! Guard active on active walls.");
        }
    }
}

// EnergizeObject fields (PS3 == PC, see g_fields_cf2d0f0a):
//   +0x08 / +0x10 / +0x18   three ActionEvent arrays (stages A / B / C)
//   +0x20 / +0x24           the two template refs, the walls
//   +0x28 / +0x2C / +0x30   three floats (stage durations, seconds)
static const uint32_t EO_ARRAYS[3]   = { 0x08, 0x10, 0x18 };
static const uint32_t EO_TEMPLATE[2] = { 0x20, 0x24 };
static const uint32_t EO_DELAY[3]    = { 0x28, 0x2C, 0x30 };

static float EoDelay(void* obj, int i) {
    if (!obj) return (i == 0) ? 0.0f : ((i == 1) ? 2.0f : 5.0f);
    float f = *reinterpret_cast<float*>(reinterpret_cast<uint8_t*>(obj) + EO_DELAY[i]);
    if (i == 0) {
        // AppearanceTime: 0.0 s is valid
        if (f < 0.0f || f > 120.0f || !(f == f)) f = 0.0f;
    } else if (i == 1) {
        // WarningTime: default 2.0 s
        if (f <= 0.0f || f > 120.0f || !(f == f)) f = 2.0f;
    } else {
        // DisappearanceTime: default 5.0 s
        if (f <= 0.0f || f > 120.0f || !(f == f)) f = 5.0f;
    }
    return f;
}

// The EnergizeObject's template refs override the plate params' defaults, as PS3's sub_84E278 does:
// `if (valid(eo+32)) spawn from eo+32 else if (valid(params+32)) spawn from params+32` (and +36).
// Shipped EnergizeObjects leave both at the null ref, so the params supply them.
//
// The walls are not spawned: DLC_BBL09_LDM_ENERGIZEWALL already exists in the world and the plate
// enables it. PC's sub_A41AB0 posts a component-enable event:
//
//   target = deref(*a2)                      the wall entity (EnergizeObject+0x3C on PC)
//   owner  = *(u32*)(target + 116)           PS3 target+0x64
//   sub_A419E0(target, &list)                enumerate sub-targets
//   for each: ev = sub_A0CCD0();             24-byte event, vtable 0xD8EA54
//             ev[4] = this[28];              flag
//             ev[5] = this[29];              component typehash
//             ev[1] = ev[2] = sub_513AD0(list[i]);
//             sub_8839D0(sub_91DAF0(owner) + 60);      post
//
// sub_A0CCD0 already appends the event to dword_F38510, so sub_8839D0 is a flush. `this` needs
// +112 (flag) and +116 (typehash).
static const uintptr_t ADDR_ENABLE_COMPONENT_EVENT = EXE(0x00A41AB0);   // __thiscall(this, ref** slot)
static const uint32_t  ENERGIZE_COMPONENT_TYPEHASH = 0xCB0F23F4;   // == MagicPlateComponent's parent
typedef void* (__thiscall *EnableComponentFn)(void* self, void** refSlot);

static uint32_t g_energizeScratch[64];   // synthesized `this`; only [28] and [29] are read
static bool     g_energizeBypassGate = false;
static bool     g_energizeHold       = false;
static bool     g_energizeCollision  = false;   // opt in: activates wall colliders (crashes today)
void*           g_wallWatch[16];                // walls we drive, so the probe stays quiet
int             g_wallWatchCount = 0;
// Event posting is off (DLC_ENERGIZE_POST): sub_A41AB0 does nothing here, and the PS3-style post
// crashes during dispatch. Walls are enabled by component activation instead.
static uint32_t g_energizeEventMode  = 2;      // PC native default; PS3 would say 1
static int      g_energizeWallLog = 0;

// PS3 sets the event field to `flag ^ 1` with flag 0, so ev[4] = 1 (PC constructors default to 2)
static void DumpEntityBytes(const char* what, void* e);              // defined below
static void ActivateEntityComponents(void* entity, const char* tag, bool doActivate);  // defined below
extern bool g_energizeActivateFwd;

// returns false when the wall was not reached (no component list, not in the scene yet, fault)
static bool SetWallActive(void* wall, bool active, void* ctx = nullptr) {
    if (!wall) return false;
    __try {
        uint8_t* b = reinterpret_cast<uint8_t*>(wall);
        uint32_t compBase = *reinterpret_cast<uint32_t*>(b + 0x80);
        uint32_t compCnt  = *reinterpret_cast<uint32_t*>(b + 0x84) & 0x3FFF;
        if (!compBase || compCnt == 0 || compCnt > 64) {
            Log("[dlc] SetWallActive: wall=%p invalid comp list (base=%08X cnt=%u)", wall, compBase, compCnt);
            return false;
        }

        uint32_t wallVt = *reinterpret_cast<uint32_t*>(wall);
        uint32_t wallId = *reinterpret_cast<uint32_t*>(b + 116);
        uint32_t* pWallD4 = reinterpret_cast<uint32_t*>(b + 212);

        static int s_wallLog = 0;
        bool doLog = (s_wallLog < 36);
        if (doLog) {
            ++s_wallLog;
            {   // watch the PLATE as well. No collision AND no visual means the wall is simply
                // Diagnostic: log every Entity::vtable[19] call the engine makes on the plate, with the caller
                bool pk = false;
                for (int i = 0; i < g_wallWatchCount; ++i) if (g_wallWatch[i] == ctx) pk = true;
                if (!pk && ctx && g_wallWatchCount < 16) g_wallWatch[g_wallWatchCount++] = ctx;
            }
            {   // register this wall with the deactivation probe
                bool known = false;
                for (int i = 0; i < g_wallWatchCount; ++i) if (g_wallWatch[i] == wall) known = true;
                if (!known && g_wallWatchCount < 16) g_wallWatch[g_wallWatchCount++] = wall;
            }
            Log("[dlc] SetWallActive: wall=%p vt=%08X id=%08X d4(scene)=%08X compCnt=%u active=%d",
                wall, wallVt, wallId, *pWallD4, compCnt, active ? 1 : 0);
        }

        // No scene node: an invisible blocker (CorruptionComponent + InertComponent [+ PopGuidanceSystem],
        // no Visual) that the energize data pairs with the visible walls. Nothing draws it, but its
        // InertComponent puts a body in the physics world, so it must be switched like the wall:
        // Inert's slot 42 (sub_95B050) adds/removes the body through the owner's world (+116) and needs
        // no node; Corruption's and Guidance's are empty; sub_86AB80 touches the render proxy only when
        // +212 is set. Never build a node by hand: that faulted inside sub_4683C0 / sub_464650 and left the
        // scene graph half-done (voice lines went silent after a few). Visual work is skipped below.
        const bool placed = (*pWallD4 != 0);
        if (!placed && doLog) Log("[dlc] SetWallActive: wall=%p has no scene node -- components only", wall);

        // 1. every component on the wall entity
        for (uint32_t k = 0; k < compCnt; ++k) {
            void* comp = *reinterpret_cast<void**>(compBase + 4 * k);
            if (!comp) continue;
            uint8_t* cb = reinterpret_cast<uint8_t*>(comp);
            uint32_t vt = 0;
            __try { vt = *reinterpret_cast<uint32_t*>(comp); } __except (1) { continue; }

            // owner entity backpointer
            *reinterpret_cast<void**>(cb + 8) = wall;

            // scene node pointer: a Visual's +0x2C only. On other components +0x2C is something else --
            // the InertComponent's is the owner reference its physics body hands to every hit (sub_8AF5B0
            // copies it into hit+0x3C through sub_8680E0), and the surface lookup sub_844DB0 resolves the
            // material through it. Writing the node there gave every energize-wall hit a garbage owner:
            // the lookup crashed (hence the SafeSub844DB0 guard) or returned no material, and the wall run
            // that starts on contact found no surface and dropped the Prince into the wall.
            const bool isVisual = (vt == EXE(0x00D313C8) || vt == EXE(0x00D318E8));
            if (*pWallD4 && isVisual) {
                *reinterpret_cast<uint32_t*>(cb + 44) = *pWallD4;
            }

            uint32_t h4  = *reinterpret_cast<uint32_t*>(cb + 4);
            uint32_t m24 = *reinterpret_cast<uint32_t*>(cb + 24);
            uint32_t r32 = *reinterpret_cast<uint32_t*>(cb + 32);

            if (doLog) {
                uint32_t m_w0 = 0, m_w2 = 0;
                if (m24 >= 0x10000) {
                    __try {
                        m_w0 = *reinterpret_cast<uint32_t*>(m24);
                        m_w2 = *reinterpret_cast<uint32_t*>(m24 + 8);
                    } __except (1) { m_w0 = m_w2 = 0xDEAD; }
                }
                uint32_t r_vt = 0;
                if (r32 >= 0x10000) {
                    __try { r_vt = *reinterpret_cast<uint32_t*>(r32); } __except (1) { r_vt = 0xDEAD; }
                }
                Log("[dlc]   wall comp[%u] @%p vt=%08X h4=%08X a12=%02X a13=%02X f40=%02X m24=%08X[w0=%08X w2=%08X] r32=%08X[vt=%08X]",
                    k, comp, vt, h4, cb[12], cb[13], cb[40], m24, m_w0, m_w2, r32, r_vt);
            }

            // Visual component (or subclass)? Only on a placed entity (see above)
            if (vt == EXE(0x00D313C8) || vt == EXE(0x00D318E8)) {
                if (!placed) continue;
                // create the renderInstance when activating
                if (!r32 && active) {
                    typedef int* (__thiscall *CreateRenderInstFn)(void* self, int a2, int a3);
                    reinterpret_cast<CreateRenderInstFn>(EXE(0x00430210))(comp, 0, 0);
                    r32 = *reinterpret_cast<uint32_t*>(cb + 32);
                    Log("[dlc]   wall=%p Visual comp=%p created renderInstance=%08X", wall, comp, r32);
                }

                // register an existing renderInstance with the pipeline when activating
                if (r32 && active) {
                    uint32_t r76 = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(r32) + 76);
                    if (r76 == 0) {
                        typedef void (__thiscall *RegRenderInstFn)(void* self, void* owner);
                        reinterpret_cast<RegRenderInstFn>(EXE(0x00465650))(reinterpret_cast<void*>(r32), wall);
                        Log("[dlc]   wall=%p Visual comp=%p registered r32 to pipeline", wall, comp);
                    }

                    if (r32 >= 0x10000 && !IsBadReadPtr(reinterpret_cast<void*>(r32), 0x60)) {
                        uint8_t* rb = reinterpret_cast<uint8_t*>(r32);
                        uint32_t mesh = *reinterpret_cast<uint32_t*>(rb + 0x14);
                        uint32_t f4C  = *reinterpret_cast<uint32_t*>(rb + 0x4C);
                        uint32_t parts = 0;
                        if (mesh >= 0x10000 && !IsBadReadPtr(reinterpret_cast<void*>(mesh), 0x28))
                            parts = *reinterpret_cast<uint32_t*>(mesh + 36) & 0x3FFF;
                        Log("[dlc]   wall=%p comp=%p r32=%08X mesh(+14)=%08X parts=%u bind(+4C)=%08X %s",
                            wall, comp, r32, mesh, parts, f4C,
                            mesh ? "" : "  <=== NO MESH: sub_465490 binds nothing, so nothing can draw");
                    }
                }

                // ActiveSlots: 0xFF all active, 0xFE deactivated
                cb[12] = active ? 0xFF : 0xFE;
                // visual flags at +40: bit 0 is visibility
                cb[40] = (cb[40] & 0x87) | (active ? 0x21 : 0x20);

                // Visual::vtable[42] (sub_442390)
                void** cvt = *reinterpret_cast<void***>(comp);
                typedef void (__thiscall *Slot42Fn)(void* self, int visible);
                reinterpret_cast<Slot42Fn>(cvt[42])(comp, active ? 1 : 0);

                // activating: Visual::vtable[19] (sub_40CA20) commits instance data
                if (active) {
                    typedef int (__thiscall *Slot19Fn)(void* self);
                    reinterpret_cast<Slot19Fn>(cvt[19])(comp);
                }

                // renderInstance->vtable[24](active)
                if (r32 >= 0x10000) {
                    void** rvt = *reinterpret_cast<void***>(r32);
                    typedef void (__thiscall *RSlot24Fn)(void* self, int visible);
                    __try {
                        reinterpret_cast<RSlot24Fn>(rvt[24])(reinterpret_cast<void*>(r32), active ? 1 : 0);
                    } __except (1) { }
                }
            } else {
                // non-visual component (Collision / Physic); owner-less hits are handled by SafeSub844DB0
                cb[12] = active ? 0xFF : 0xFE;
                void** cvt = *reinterpret_cast<void***>(comp);
                typedef void (__thiscall *Slot42Fn)(void* self, int a);
                __try {
                    reinterpret_cast<Slot42Fn>(cvt[42])(comp, active ? 1 : 0);
                } __except (1) { }
            }
        }

        // 2. activate / deactivate through Entity::vtable[19] (sub_86AB80)
        typedef unsigned int (__thiscall *EntitySlot19Fn)(void* self, int mode, int typehash, int bit);
        void** wvt = *reinterpret_cast<void***>(wall);
        int mode = active ? 0 : 1; // 0 = enable, 1 = disable
        __try {
            // sub_86AB80(this, mode, typehash, bit) first does sub_505E10(typehash) and returns on an
            // unregistered type, so only CRC32("Component") works. The base Component ctor (sub_886260) sets
            // ActiveSlots to 0xFF; the wall ships with a bit cleared (0xFE). sub_86AB80 restores it with the
            // bookkeeping and fires slot 42 on the 0xFE -> 0xFF transition.
            uint32_t r19 = reinterpret_cast<EntitySlot19Fn>(wvt[19])(wall, mode, 0xCB0F23F4, 0);
            Log("[dlc]   wall=%p Entity slot19(mode=%d, Component, bit 0) -> %u", wall, mode, r19);
        } __except (1) { }

        // 3. mark the render proxy dirty and update the transform
        if (*pWallD4) {
            typedef void* (__cdecl *GetRenderProxyFn)(void* self);
            void* proxy = reinterpret_cast<GetRenderProxyFn>(EXE(0x00434A80))(wall);
            if (proxy) {
                uint8_t* pb = reinterpret_cast<uint8_t*>(proxy);
                *reinterpret_cast<uint32_t*>(pb + 108) |= 0x4000u;
                pb[104] |= 3u; // dirty transform and bounding volume
                memcpy(pb, b + 16, 64); // copy 4x4 matrix from wall entity to render proxy
                typedef void (__cdecl *Sub864FA0Fn)(void*);
                reinterpret_cast<Sub864FA0Fn>(EXE(0x00864FA0))(wall);
            }
        }

        // after-state: does ActiveSlots stay at 0xFF?
        __try {
            uint32_t abase = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(wall) + 0x80);
            uint32_t acnt  = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(wall) + 0x84) & 0x3FFF;
            for (uint32_t q = 0; q < acnt && q < 8; ++q) {
                uint32_t cp = *reinterpret_cast<uint32_t*>(abase + 4 * q);
                if (cp < 0x10000 || IsBadReadPtr(reinterpret_cast<void*>(cp), 0x30)) continue;
                uint8_t* qb = reinterpret_cast<uint8_t*>(cp);
                Log("[dlc]   AFTER wall=%p comp[%u] vt=%08X ActiveSlots=%02X +4=%08X rinst=%08X",
                    wall, q, *reinterpret_cast<uint32_t*>(qb), qb[12],
                    *reinterpret_cast<uint32_t*>(qb + 4), *reinterpret_cast<uint32_t*>(qb + 32));
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { }
        // Diagnostic: the entity's scene node (entity+212), the Visual's copy (comp+0x2C) and the render
        // proxy flags sub_442390 sets must agree; on the plate node+212 and comp+0x2C are the same pointer.
        __try {
            uint32_t entNode = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(wall) + 212);
            uint32_t nbase = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(wall) + 0x80);
            uint32_t ncnt  = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(wall) + 0x84) & 0x3FFF;
            for (uint32_t q = 0; q < ncnt && q < 8; ++q) {
                uint32_t cp = *reinterpret_cast<uint32_t*>(nbase + 4 * q);
                if (cp < 0x10000 || IsBadReadPtr(reinterpret_cast<void*>(cp), 0x40)) continue;
                uint32_t c2c = *reinterpret_cast<uint32_t*>(cp + 0x2C);
                Log("[dlc]   NODE wall=%p comp[%u] vt=%08X comp+2C=%08X entity+212=%08X %s",
                    wall, q, *reinterpret_cast<uint32_t*>(cp), c2c, entNode,
                    (c2c == entNode) ? "match" : "*** MISMATCH ***");
            }
            // Diagnostic: the scene node is what gets an entity drawn (sub_434A80's proxy is per-frame
            // scratch). sub_4683C0 takes a parent, read back as *(node + 128): dump it for the wall and a plate.
            {
                uint32_t wn = entNode;
                uint32_t wp = (wn >= 0x10000 && !IsBadReadPtr(reinterpret_cast<void*>(wn), 0x90))
                            ? *reinterpret_cast<uint32_t*>(wn + 128) : 0xDEADDEAD;
                uint32_t pn = 0, pp = 0;
                if (ctx && !IsBadReadPtr(ctx, 0xD8)) {
                    pn = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(ctx) + 212);
                    if (pn >= 0x10000 && !IsBadReadPtr(reinterpret_cast<void*>(pn), 0x90))
                        pp = *reinterpret_cast<uint32_t*>(pn + 128);
                }
                // entity+224 is the world's "already in the scene" marker. The world's add pass sub_468FE0 (driven by
                // sub_4CE8D0) attaches a node only when it reads -1:
                //     if (*(entity+224) == -1 && !*(container+100)) {
                //         node = sub_4683C0(entity, *(container+12), transform);
                //         sub_87BAF0(entity, node);
                //     }
                // Not forced: rendering plates carry real cell indices there too.
                uint32_t w224 = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(wall) + 224);
                uint32_t p224 = (ctx && !IsBadReadPtr(ctx, 0xE4))
                              ? *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(ctx) + 224) : 0xDEADDEAD;
                Log("[dlc]   GRAPH wall node=%08X parent=%08X +224=%08X | plate node=%08X parent=%08X +224=%08X  %s",
                    wn, wp, w224, pn, pp, p224,
                    (wp == 0) ? "*** WALL NODE HAS NO PARENT -- not in the scene graph ***" : "");
            }
            typedef void* (__cdecl *ProxyFn)(void*);
            void* px = reinterpret_cast<ProxyFn>(EXE(0x00434A80))(wall);
            if (px && !IsBadReadPtr(px, 0x70)) {
                uint8_t* pb2 = reinterpret_cast<uint8_t*>(px);
                Log("[dlc]   PROXY wall=%p proxy=%p +104=%02X +108=%08X (0x4000 = visible bit)",
                    wall, px, pb2[104], *reinterpret_cast<uint32_t*>(pb2 + 108));
            } else {
                Log("[dlc]   PROXY wall=%p unavailable", wall);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { }
        Log("[dlc] SetWallActive: wall=%p active=%d complete", wall, active ? 1 : 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] SetWallActive: FAULTED for wall=%p (code %08X)", wall, GetExceptionCode());
    }
    return false;
}

static bool EnergizeWall(void* eo, uint32_t flagValue, void* ctx, const char* tag) {
    void** slot = reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(eo) + EO_WALL);
    void*  wall = DerefRefSlot(*slot);
    if (!wall) {
        if (g_energizeWallLog < 8) {
            ++g_energizeWallLog;
            uint32_t w0 = 0, w2 = 0;
            __try {
                if (*slot) { w0 = reinterpret_cast<uint32_t*>(*slot)[0]; w2 = reinterpret_cast<uint32_t*>(*slot)[2]; }
            } __except (EXCEPTION_EXECUTE_HANDLER) { w0 = w2 = 0xDEADDEAD; }
            Log("[dlc] energize: %s NO WALL at +0x3C (slot=%p word0=%08X word2=%08X)", tag, *slot, w0, w2);
        }
        return false;
    }
    bool active = (flagValue != 0);
    Log("[dlc] energize: %s -> SetWallActive(wall=%p, active=%d, ctx=%p)", tag, wall, active ? 1 : 0, ctx);
    return SetWallActive(wall, active, ctx);
}

// Diagnostic, read-only (wall run through energize walls): the Ballroom energize plates rebound the
// Prince onto a Target plate placed on the wall (MagicPlateRebound.TargetEntity, e.g.
// DLC11_PWR_Energize_005_Target, type 3). Landing there chains into that plate's use (sub_5D4F30), and
// its launch (sub_620890, mode 4) raycasts at the target for the wall surface it will run on. This logs
// every plate use for 8 s after an energize use, with the walls' collision state at that moment, and the
// Prince's position each frame for the first 3.5 s.
static const uint32_t VT_INERT_COMPONENT = EXE(0x00D893D8);
static const uint32_t INERT_IN_WORLD     = 237;    // sub_95AF30 sets it once the body is in the world
static uint32_t g_traceArmAt     = 0;
static void*    g_traceParams    = nullptr;
static uint32_t g_traceLastFrame = 0;

static void TraceWallState(const char* tag) {
    const uint32_t now = GameTimeMs();
    float p[3] = { 0, 0, 0 };
    EntityPos(EnergizeActor(ADDR_ACTOR_PRINCE), p);
    Log("[dlc] energize trace: %s at +%dms, prince (%.2f, %.2f, %.2f)", tag, MsSince(now, g_traceArmAt),
        p[0], p[1], p[2]);
    void**   base = nullptr;
    uint32_t n    = 0;
    __try {
        if (g_traceParams) { base = ArrayBase(g_traceParams, 0x40); n = ArrayCount(g_traceParams, 0x40); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!base || n > 16) return;
    for (uint32_t i = 0; i < n; ++i) {
        __try {
            void* eo = base[i];
            if (!eo) continue;
            void* wall = DerefRefSlot(*reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(eo) + EO_WALL));
            if (!wall) continue;
            uint8_t* b = reinterpret_cast<uint8_t*>(wall);
            uint32_t cb  = *reinterpret_cast<uint32_t*>(b + 0x80);
            uint32_t cnt = *reinterpret_cast<uint32_t*>(b + 0x84) & 0x3FFF;
            int inertActive = -1, inertInWorld = -1, otherActive = 0;
            for (uint32_t k = 0; cb && k < cnt && k < 64; ++k) {
                uint8_t* c = *reinterpret_cast<uint8_t**>(cb + 4 * k);
                if (!c) continue;
                if (*reinterpret_cast<uint32_t*>(c) == VT_INERT_COMPONENT) {
                    inertActive  = c[12];
                    inertInWorld = c[INERT_IN_WORLD];
                } else if (c[12] == 0xFF) {
                    ++otherActive;
                }
            }
            float slack = 0.0f; bool top = false;
            ActorOnWall(EnergizeActor(ADDR_ACTOR_PRINCE), wall, &slack, &top);
            Log("[dlc] energize trace:   eo=%p wall=%p inert active=%02X inWorld=%d, other active comps=%d, "
                "prince slack=%.2f%s", eo, wall, inertActive & 0xFF, inertInWorld, otherActive, slack,
                top ? " (on top)" : "");
        } __except (EXCEPTION_EXECUTE_HANDLER) { }
    }
}

static void* g_traceCtx = nullptr;

static void TraceArm(void* params, void* ctx) {
    g_traceArmAt     = GameTimeMs();
    g_traceParams    = params;
    g_traceCtx       = ctx;
    g_traceLastFrame = 0;
}

// ActiveSlots of an entity's MagicPlateComponent (vtable 0xD54350), or -1. The landing action
// sub_5D4F30 chains into the rebound target only while the used plate's component reads 0xFF and the
// target's does too.
static int TracePlateActive(void* entity) {
    __try {
        if (!entity) return -1;
        uint8_t* b = reinterpret_cast<uint8_t*>(entity);
        uint32_t cb  = *reinterpret_cast<uint32_t*>(b + 0x80);
        uint32_t cnt = *reinterpret_cast<uint32_t*>(b + 0x84) & 0x3FFF;
        for (uint32_t k = 0; cb && k < cnt && k < 64; ++k) {
            uint8_t* c = *reinterpret_cast<uint8_t**>(cb + 4 * k);
            if (c && *reinterpret_cast<uint32_t*>(c) == EXE(0x00D54350)) return c[12];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
    return -1;
}

// a plate use seen by the dispatch hook (any plate type)
static void TracePlateUse(uint32_t type, void* ctx, void* params) {
    if (!g_traceArmAt || MsSince(GameTimeMs(), g_traceArmAt) > 8000) return;
    char tag[96];
    _snprintf_s(tag, sizeof(tag), _TRUNCATE, "plate use type=%u ctx=%p params=%p", type, ctx, params);
    TraceWallState(tag);
}

// per frame, first 3.5 s after an energize use
static void TraceFrame() {
    if (!g_traceArmAt) return;
    const uint32_t now = GameTimeMs();
    const int32_t  t   = MsSince(now, g_traceArmAt);
    if (t < 0 || t > 3500 || now == g_traceLastFrame) return;
    g_traceLastFrame = now;
    float p[3];
    if (!EntityPos(EnergizeActor(ADDR_ACTOR_PRINCE), p)) return;
    // MagicPlateReboundComponentParams.TargetEntity: ref slot at params+28
    void* target = nullptr;
    __try {
        if (g_traceParams) target = DerefRefSlot(*reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(g_traceParams) + 28));
    } __except (EXCEPTION_EXECUTE_HANDLER) { target = nullptr; }
    Log("[dlc] energize trace: frame +%dms prince (%.2f, %.2f, %.2f) plate active=%02X target=%p active=%02X",
        t, p[0], p[1], p[2], TracePlateActive(g_traceCtx) & 0xFF, target, TracePlateActive(target) & 0xFF);
}

static void SafeReleaseFxRef(void** refPtr) {
    if (!refPtr || !*refPtr) return;
    __try {
        uint32_t* r = reinterpret_cast<uint32_t*>(*refPtr);
        *refPtr = nullptr;
        if (r >= reinterpret_cast<uint32_t*>(0x10000) && !IsBadReadPtr(r, 16)) {
            if (InterlockedDecrement(reinterpret_cast<volatile LONG*>(r + 1)) == 0) {
                if ((r[2] & 0xE0FFFFFF) == 0) {
                    typedef void (__thiscall *FreeRefFn)(void* mgr, void* ref);
                    reinterpret_cast<FreeRefFn>(EXE(0x0050E2B0))(reinterpret_cast<void*>(EXE(0x00E483B0)), r);
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] SafeReleaseFxRef FAULTED");
    }
}

static void* ResolveFxTemplate(void* obj, void* params, int which, uint32_t expectedUid, const char* tag) {
    void* tmpl = nullptr;

    // 1. the object's template slot (+0x20 or +0x24)
    __try {
        if (obj) {
            void* slot = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(obj) + EO_TEMPLATE[which]);
            tmpl = DerefRefSlot(slot);
            if (tmpl) {
                Log("[dlc] energize: %s FX template %08X from obj+%#x -> %p", tag, expectedUid, EO_TEMPLATE[which], tmpl);
                return tmpl;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] energize: %s ResolveFxTemplate obj+%#x FAULTED", tag, EO_TEMPLATE[which]);
    }

    // 2. the params' template slot (+0x20 or +0x24)
    __try {
        if (params) {
            void* pslot = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(params) + EO_TEMPLATE[which]);
            tmpl = DerefRefSlot(pslot);
            if (tmpl) {
                Log("[dlc] energize: %s FX template %08X from params+%#x -> %p", tag, expectedUid, EO_TEMPLATE[which], tmpl);
                return tmpl;
            }
            if (pslot && !IsBadReadPtr(pslot, 16)) {
                uint32_t* r = reinterpret_cast<uint32_t*>(pslot);
                Log("[dlc] energize: %s params+%#x ref slot=%p [w0=%08X w1=%08X w2=%08X w3=%08X]",
                    tag, EO_TEMPLATE[which], pslot, r[0], r[1], r[2], r[3]);
                if (r[0] >= 0x10000 && !IsBadReadPtr(reinterpret_cast<void*>(r[0]), 16)) {
                    Log("[dlc] energize: %s FX template %08X from params ref word0 -> %p", tag, expectedUid, (void*)r[0]);
                    return reinterpret_cast<void*>(r[0]);
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] energize: %s ResolveFxTemplate params+%#x FAULTED", tag, EO_TEMPLATE[which]);
    }

    // 3. Diagnosis only, never instantiate a stand-in. sub_536A90 is the plain object factory:
    //     sub_536A90(typehash, uid, 0)
    //       -> sub_505E10(typehash)              class descriptor
    //       -> sub_534F70(desc, uid, 0)          existing object (sub_6EAB00) or desc[104] = ctor
    // The bundle loader then calls Deserialize (sub_515B50 from sub_519EA0); the factory alone gives a
    // blank FX that registers under the uid and takes over the shared handle for good.
    if (g_fxProbeLog < 2) {
        ++g_fxProbeLog;
        typedef void* (__thiscall *FindByUidFn)(void* registry, uint32_t uid);
        FindByUidFn find = reinterpret_cast<FindByUidFn>(ADDR_FIND_BY_UID);
        void* reg = *reinterpret_cast<void**>(ADDR_UID_REGISTRY);
        __try {
            void* a = find(reg, UID_FX_APPEAR);
            void* w = find(reg, UID_FX_WARN);
            void* g = find(reg, UID_FX_GRAPPLE_ENTER);
            void* e = find(reg, UID_WALL_ENTITY_01);
            Log("[dlc] energize: %s uid probe: registry=%p gate=%u | FX_appear(%08X)=%p "
                "FX_warn(%08X)=%p FX_grappleEnter(%08X)=%p wallEntity(%08X)=%p",
                tag, reg,
                static_cast<unsigned>(*reinterpret_cast<uint8_t*>(ADDR_UID_REGISTRY_FLAG)),
                UID_FX_APPEAR, a, UID_FX_WARN, w, UID_FX_GRAPPLE_ENTER, g,
                UID_WALL_ENTITY_01, e);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc] energize: %s uid probe FAULTED (code %08X)", tag, GetExceptionCode());
        }
    }

    Log("[dlc] energize: %s FX template %08X FAILED to resolve", tag, expectedUid);
    return nullptr;
}

static void SpawnFx(void* obj, void* params, void* ctx, int which, uint32_t uid, void** outRef, const char* tag) {
    if (!obj || !outRef) return;
    void* tmpl = ResolveFxTemplate(obj, params, which, uid, tag);
    if (!tmpl) return;

    void* wall = DerefRefSlot(*reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(obj) + EO_WALL));
    if (!wall) {
        Log("[dlc] energize: %s SpawnFx: no wall entity at obj+0x3C", tag);
        return;
    }

    // the wall entity needs its container/world pointer at +116
    void* world = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(wall) + 116);
    if (!world && ctx && !IsBadReadPtr(ctx, 120)) {
        world = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(ctx) + 116);
        *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(wall) + 116) = world;
        Log("[dlc] energize: %s propagated world container %p to wall %p", tag, world, wall);
    }

    void* fxMgr = nullptr;
    if (world && !IsBadReadPtr(world, 60)) {
        fxMgr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(world) + 48);
    }
    Log("[dlc] energize: %s wall=%p world=%p fxMgr=%p tmpl=%p", tag, wall, world, fxMgr, tmpl);
    // print the FX head: a blank template (zero arrays, MaxInstanceCount 0) vs a real one (Loop=1,
    // MaxInstanceCount=20, populated FXElements)
    if (!IsBadReadPtr(tmpl, 64)) {
        uint32_t* t = reinterpret_cast<uint32_t*>(tmpl);
        Log("[dlc] energize: %s tmpl head: %08X %08X %08X %08X %08X %08X %08X %08X "
            "%08X %08X %08X %08X %08X %08X %08X %08X",
            tag, t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7],
            t[8], t[9], t[10], t[11], t[12], t[13], t[14], t[15]);
    }

    if (!fxMgr) {
        Log("[dlc] energize: %s SpawnFx: fxMgr is null! Trying ctx world...", tag);
        if (ctx && !IsBadReadPtr(ctx, 120)) {
            void* ctxWorld = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(ctx) + 116);
            if (ctxWorld && !IsBadReadPtr(ctxWorld, 60)) {
                *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(wall) + 116) = ctxWorld;
                world = ctxWorld;
                fxMgr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(world) + 48);
                Log("[dlc] energize: %s recovered fxMgr=%p from ctxWorld=%p", tag, fxMgr, world);
            }
        }
    }

    __try {
        reinterpret_cast<SpawnFxFn>(ADDR_SPAWN_FX)(outRef, tmpl, wall);
        Log("[dlc] energize: %s SpawnFx(tmpl=%p, wall=%p) -> ref=%p", tag, tmpl, wall, *outRef);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] energize: %s SpawnFx FAULTED (code %08X)", tag, GetExceptionCode());
    }
}

static void StopFx(void** refPtr, void* wall, const char* tag) {
    if (!refPtr || !*refPtr || !wall) return;
    __try {
        uint32_t* r = reinterpret_cast<uint32_t*>(*refPtr);
        if (r >= reinterpret_cast<uint32_t*>(0x10000) && !IsBadReadPtr(r, 16)) {
            if ((r[2] & 0x10000000) != 0 && r[0] != 0) {
                int res = reinterpret_cast<StopFxFn>(ADDR_STOP_FX)(refPtr, wall);
                Log("[dlc] energize: %s StopFx(ref=%p, wall=%p) -> %d", tag, r, wall, res);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] energize: %s StopFx FAULTED (code %08X)", tag, GetExceptionCode());
    }
    SafeReleaseFxRef(refPtr);
}

// eo+0x34/0x35/0x36 gate the params-side arrays (+0x28/0x30/0x38); the object's own arrays
// (+0x08/0x10/0x18) always fire. sub_84E278:
//   if (byte[eo+52]) sub_7F70C8(this, params+40);   sub_7F70C8(this, eo+8);
static const uint32_t EO_FLAG[3]      = { 0x34, 0x35, 0x36 };
static const uint32_t PARAM_ARRAYS[3] = { 0x28, 0x30, 0x38 };

static void FireStage(void* obj, void* params, int stage, const char* tag) {
    if (params) {
        uint8_t gate = *(reinterpret_cast<uint8_t*>(obj) + EO_FLAG[stage]);
        if (gate) FireActionEventArray(params, PARAM_ARRAYS[stage], tag);
    }
    FireActionEventArray(obj, EO_ARRAYS[stage], tag);
}

static void EnergizeObjectTick(void* obj, void* params, void* ctx, bool armThisPass = false) {
    EnergizeState* st = EnergizeStateFor(obj);
    st->ctx = ctx;
    EnergizeTrackActive(st);
    uint32_t now = GameTimeMs();
    // the clock reads 0 before the first frame; arming then would fire every stage at once
    if (!now) return;

    // Cheat Engine: g_toggleArm arms the cycle at once
    if (g_toggleArm) {
        g_toggleArm = 0;
        armThisPass = true;
        g_lastActivatedPlate = ctx;
        g_lastActivatedParams = params;
        Log("[dlc] CE TRIGGER: Energize cycle armed via Cheat Engine!");
    }

    // Cheat Engine wall override
    if (g_toggleWalls == 1) { // 1 = Force walls always active
        if (st->stage != 2) {
            st->stage = 2;
            st->stageAt = now;
            EnergizeWall(obj, 1, ctx, "force-active");
        }
        g_energizeRemainingSec = 999.0f;
        return;
    } else if (g_toggleWalls == 2) { // 2 = Force walls always inactive
        if (st->stage != 0) {
            void* wall = DerefRefSlot(*reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(obj) + EO_WALL));
            if (st->spawnedA) StopFx(&st->spawnedA, wall, "force-inactive (A)");
            if (st->spawnedB) StopFx(&st->spawnedB, wall, "force-inactive (B)");
            st->stage = 0;
            EnergizeWall(obj, 0, ctx, "force-inactive");
        }
        g_energizeRemainingSec = 0.0f;
        return;
    }

    // initial deactivation (X360 sub_8262A7B0: byte +168 -> sub_82626C10(eo, 0)): the wall starts
    // invisible and non-solid. Once per wall ENTITY: a wall whose section streams in later (or out and
    // back in, Hammam) is a new entity and gets it then. Console never re-disables an idle wall because a
    // component reads active again -- the plate's own TriggerComponent turns wall 1's InertComponent on
    // when the Prince steps onto the plate (ActivateEvent TurnOn 0x0E5A400A on the first EnergizeObject's
    // TargetEntity), so the launch raycast of the Target-plate flight (sub_620890 mode 4, X360
    // sub_825B9DB0) finds the wall surface it lands the wall run on. Turning that collision back off made
    // the raycast miss and the Prince sank into the wall.
    if (st->stage == 0) {
        void* wall = DerefRefSlot(*reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(obj) + EO_WALL));
        if (!st->initialized || (wall && wall != st->disabledWall)) {
            st->initialized  = true;
            st->disabledWall = wall;
            Log("[dlc] energize: initial deactivation for plate ctx=%p eo=%p wall=%p", ctx, obj, wall);
            if (wall) EnergizeWall(obj, 0, ctx, "initial-disable");
        }
    }

    // the arm's turn-off (X360 sub_8262A610 -> sub_82626C10(eo, 0)) is an ActivateEvent posted to the
    // event queue, delivered after the use action's frame -- after the launch raycast has seen the wall
    if (st->armOffAt && st->stage == 1 && now != st->armOffAt) {
        st->armOffAt = 0;
        EnergizeWall(obj, 0, ctx, "arm turn-off");
    }

    float appearT = EoDelay(obj, 0);
    float warnT   = EoDelay(obj, 1);
    float disT    = EoDelay(obj, 2);

    uint32_t endA = (uint32_t)(appearT * 1000.0f);
    uint32_t endB = (uint32_t)((appearT + disT - warnT) * 1000.0f);
    uint32_t endC = (uint32_t)((appearT + disT) * 1000.0f);
    if (endB < endA) endB = endA;
    if (endC < endB) endC = endB;

    bool shouldArm = g_energizeHold || armThisPass;

    // Idle (0) -> Armed (1)
    if (st->stage == 0) {
        if (!shouldArm) {
            g_energizeRemainingSec = 0.0f;
            return;
        }
        st->stage = 1; // Armed, waiting for AppearanceTime
        st->stageAt = now;
        st->armOffAt = now;
        st->lastContact = 0;
        st->lastNear = 0;
        st->princeWasOn = false;
        st->elikaWasOn  = false;
        Log("[dlc] energize: ARMED plate ctx=%p eo=%p -> delays: appear=%.2fs (endA=%ums), warn=%.2fs (endB=%ums), dis=%.2fs (endC=%ums)",
            ctx, obj, appearT, endA, warnT, endB, disT, endC);
    } else if (armThisPass && (g_lastActivatedPlate == ctx || g_lastActivatedParams == params) &&
               MsSince(now, st->stageAt) > 300) {
        // re-bounced while the cycle runs: restart the timer
        st->stageAt = now;
        Log("[dlc] energize: RE-TRIGGERED by plate ctx=%p eo=%p (was in stage %d), refreshed cycle start", ctx, obj, st->stage);
        if (st->stage >= 2) {
            if (st->stage == 3 && st->spawnedB) {
                void* wall = DerefRefSlot(*reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(obj) + EO_WALL));
                StopFx(&st->spawnedB, wall, "re-trigger stop warning");
            }
            st->stage = 2;
            EnergizeWall(obj, 1, ctx, "re-trigger keep-active");
        }
    }

    // clamped at 0 (see MsSince)
    const int32_t  span    = MsSince(now, st->stageAt);
    const uint32_t elapsed = (span > 0) ? static_cast<uint32_t>(span) : 0u;

    if (g_energizeHold) {
        if (st->stage == 1) {
            st->stage = 2;
            EnergizeWall(obj, 1, ctx, "hold-active");
            FireStage(obj, params, 0, "stageA");
            SpawnFx(obj, params, ctx, 0, UID_FX_APPEAR, &st->spawnedA, "stage A");
        }
        g_energizeRemainingSec = 999.0f;
        return;
    }

    // poll both actors every update in any active stage; the "was on it" bytes are sticky
    if (st->stage >= 2) {
        void* wall = DerefRefSlot(*reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(obj) + EO_WALL));
        if (wall) {
            DumpWallVolume(wall);
            float dP = 1e9f, dE = 1e9f;
            bool topP = false, topE = false;
            const bool pOn = ActorOnWall(EnergizeActor(ADDR_ACTOR_PRINCE), wall, &dP, &topP);
            const bool eOn = ActorOnWall(EnergizeActor(ADDR_ACTOR_ELIKA),  wall, &dE, &topE);
            if (pOn) { st->princeWasOn = true; st->lastNear = now; }
            if (eOn) { st->elikaWasOn  = true; st->lastNear = now; }
            static uint32_t s_pollLog = 0;
            if (MsSince(now, s_pollLog) > 1000) {
                s_pollLog = now;
                Log("[dlc] energize: poll eo=%p  prince slack=%.2f%s%s  elika slack=%.2f%s%s  "
                    "(margin %.1f) sticky P=%d E=%d", obj,
                    dP, topP ? " TOP" : "", pOn ? " ON" : "",
                    dE, topE ? " TOP" : "", eOn ? " ON" : "",
                    g_energizeMargin, st->princeWasOn ? 1 : 0, st->elikaWasOn ? 1 : 0);
            }
        }
    }

    // remaining active time (CE / diagnostics)
    if (st->stage >= 2 && elapsed < endC) {
        g_energizeRemainingSec = static_cast<float>(endC - elapsed) / 1000.0f;
    } else {
        g_energizeRemainingSec = 0.0f;
    }

    // stage 1: armed, waiting for AppearanceTime (A)
    if (st->stage == 1 && elapsed >= endA) {
        st->stage = 2; // Active!
        Log("[dlc] energize: STAGE A (APPEAR) for eo=%p after %ums (target %ums)", obj, elapsed, endA);
        EnergizeWall(obj, 1, ctx, "stage A");
        FireStage(obj, params, 0, "stageA");
        SpawnFx(obj, params, ctx, 0, UID_FX_APPEAR, &st->spawnedA, "stage A");
        if (params == g_traceParams) TraceWallState("stage A done");
        return;
    }

    // stage 2: active, waiting for WarningTime (B)
    if (st->stage == 2 && elapsed >= endB) {
        st->stage = 3; // Warning!
        Log("[dlc] energize: STAGE B (WARN) for eo=%p at %ums (target %ums)", obj, elapsed, endB);
        FireStage(obj, params, 1, "stageB");
        SpawnFx(obj, params, ctx, 1, UID_FX_WARN, &st->spawnedB, "stage B");
        return;
    }

    // stage 3: warning, waiting for DisappearanceTime (C)
    if (st->stage == 3 && elapsed >= endC) {
        // X360: `v41 >= v42 && (!this[55] || this[56] == 1) && !v37`
        //   !v37                     nobody is on the wall now (the poll above)
        //   (!this[55] || this[56])  if the Prince has been on it, Elika must have been too
        // The collision signal is a second opinion (a grind whose origin is outside the radius).
        const bool nearNow    = (st->lastNear    != 0 && MsSince(now, st->lastNear)    < 400);
        const bool contactNow = (st->lastContact != 0 && MsSince(now, st->lastContact) < 800);
        // Console waits without limit because its presence test cannot miss Elika; ours is approximate,
        // so the hold is capped. DLC_ENERGIZE_CROSS_MS=0 disables the rule.
        const bool crossHoldLive = (g_energizeCrossMs > 0) &&
                                   (MsSince(now, st->stageAt) < static_cast<int32_t>(endC + g_energizeCrossMs));
        const bool bothCrossed = (!st->princeWasOn || st->elikaWasOn) || !crossHoldLive;
        if (nearNow || contactNow || !bothCrossed) {
            if (g_energizeWallLog < 200) {
                ++g_energizeWallLog;
                Log("[dlc] energize: HOLD eo=%p at %ums (target %ums) -- %s%s%s", obj, elapsed, endC,
                    nearNow    ? "actor on the wall " : "",
                    contactNow ? "collision contact " : "",
                    !bothCrossed ? "waiting for Elika to cross" : "");
            }
            return;
        }

        Log("[dlc] energize: STAGE C (DISAPPEAR) for eo=%p at %ums (target %ums) - cycle complete "
            "[near %dms ago, contact %dms ago, sticky P=%d E=%d | hook calls=%u recorded=%u "
            "topReject=%u noMatch=%u]",
            obj, elapsed, endC,
            st->lastNear    ? MsSince(now, st->lastNear)    : -1,
            st->lastContact ? MsSince(now, st->lastContact) : -1,
            st->princeWasOn ? 1 : 0, st->elikaWasOn ? 1 : 0,
            g_wcCalls, g_wcRecorded, g_wcTopReject, g_wcNoMatch);
        EnergizeWall(obj, 0, ctx, "stage C");
        FireStage(obj, params, 2, "stageC");
        void* wall = DerefRefSlot(*reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(obj) + EO_WALL));
        if (st->spawnedA) StopFx(&st->spawnedA, wall, "stage C (A)");
        if (st->spawnedB) StopFx(&st->spawnedB, wall, "stage C (B)");
        st->stage = 0; // Reset back to idle
        g_energizeRemainingSec = 0.0f;
        if (g_lastActivatedPlate == ctx || g_lastActivatedParams == params) {
            g_lastActivatedPlate = nullptr;
            g_lastActivatedParams = nullptr;
        }
    }
}

// PS3 sub_7FEB38: tick each EnergizeObject in params+0x40
static int g_energizeElemLog = 0;

static void EnergizeParamsTick(void* params, void* ctx) {
    void**   base = ArrayBase(params, 0x40);
    uint32_t n    = ArrayCount(params, 0x40);
    if (!base || n == 0 || n > 256) return;
    bool shouldArmThisPass = g_energizeArmed && (!g_lastActivatedParams || g_lastActivatedParams == params || !g_lastActivatedPlate || g_lastActivatedPlate == ctx);
    for (uint32_t i = 0; i < n; ++i) {
        // Elements are direct EnergizeObject pointers, not refs (PS3 sub_7FEB38 dispatches straight off
        // them; word0 is a shared vtable, word1 the per-object ref slot at +4).
        void* eo  = base[i];
        void* raw = eo;
        bool  isEo = (eo && EnergizeObjectVtable() &&
                      *reinterpret_cast<void**>(eo) == EnergizeObjectVtable());
        const char* how = isEo ? "EnergizeObject" : "vtable-MISMATCH";
        if (!isEo) eo = nullptr;          // never tick something we cannot identify
        if (g_energizeElemLog < 24) {
            ++g_energizeElemLog;
            uint32_t w[4] = {0,0,0,0}; uint32_t vt = 0, t20 = 0, t24 = 0;
            __try {
                if (raw) for (int k = 0; k < 4; ++k) w[k] = reinterpret_cast<uint32_t*>(raw)[k];
                if (eo) {
                    vt  = reinterpret_cast<uint32_t*>(eo)[0];
                    t20 = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(eo) + 0x20);
                    t24 = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(eo) + 0x24);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) { vt = 0xDEADDEAD; }
            uint32_t s20w0 = 0, s20w2 = 0;
            __try {
                if (t20 >= 0x00010000u) {
                    s20w0 = reinterpret_cast<uint32_t*>(t20)[0];
                    s20w2 = reinterpret_cast<uint32_t*>(t20)[2];
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) { s20w0 = s20w2 = 0xDEADDEAD; }
            Log("[dlc] energize:     elem[%u] obj=%p w=[%08X %08X %08X %08X] %s (ourVt=%p) "
                "slot20=%08X [w0=%08X w2=%08X] slot24=%08X",
                i, raw, w[0], w[1], w[2], w[3], how, EnergizeObjectVtable(),
                t20, s20w0, s20w2, t24);
        }
        if (eo) EnergizeObjectTick(eo, params, ctx, shouldArmThisPass);
    }
    if (shouldArmThisPass) {
        g_energizeArmed = false;
    }
}

// Wall enable = component activation. The wall's Visual (vt 0xD313C8, as on the plate) has a zero
// registration handle at component+4. Component slot 17 (sub_84AA00 on MagicPlateComponent):
//     if (!a2 || a2 == 2) vtable[40](ActiveSlots & 1)
// __thiscall with two stack args; slot 19 (sub_84AA30 -> vtable[42](ActiveSlots == 0xFF)) is the
// companion.
bool g_energizeActivateFwd = false;
static int  g_actLog = 0;

static void ActivateEntityComponents(void* entity, const char* tag, bool doActivate) {
    __try {
        uint8_t* b = reinterpret_cast<uint8_t*>(entity);
        uint32_t base = *reinterpret_cast<uint32_t*>(b + 0x80);
        uint32_t cnt  = *reinterpret_cast<uint32_t*>(b + 0x84) & 0x3FFF;
        if (!base || cnt == 0 || cnt > 64) { Log("[dlc] ACTIVATE %s: no component list", tag); return; }
        for (uint32_t k = 0; k < cnt; ++k) {
            uint32_t slot = *reinterpret_cast<uint32_t*>(base + 4 * k);
            void* c = DerefRefSlot(reinterpret_cast<void*>(slot));
            if (!c) c = reinterpret_cast<void*>(slot);
            if (!c) continue;
            uint8_t*  cb     = reinterpret_cast<uint8_t*>(c);
            // real component vtables live in .rdata (0xD0xxxx-0xE0xxxx); skip anything else
            uint32_t vtv = 0;
            __try { vtv = *reinterpret_cast<uint32_t*>(cb); } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
            if (vtv < 0x00D00000u || vtv >= 0x00E80000u) {
                if (g_actLog < 40) { ++g_actLog; Log("[dlc] ACTIVATE %s comp[%u] slot=%08X vt=%08X not a component, skipped", tag, k, slot, vtv); }
                continue;
            }
            uint32_t  before = *reinterpret_cast<uint32_t*>(cb + 4);
            void**    cvt    = *reinterpret_cast<void***>(cb);
            typedef int (__thiscall *ActivateFn)(void* self, int a2, int a3);
            __try {
                // never while inspecting: with ActiveSlots 0xFE, slot 17 (0,0) deactivates
                if (doActivate) reinterpret_cast<ActivateFn>(cvt[17])(c, 0, 0);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("[dlc] ACTIVATE %s comp[%u] vt=%08X slot17 FAULTED (%08X)",
                    tag, k, *reinterpret_cast<uint32_t*>(cb), GetExceptionCode());
                continue;
            }
            // Diagnostic: dump the Visual component (registered vs unregistered instance of vt 0xD313C8)
            if (*reinterpret_cast<uint32_t*>(cb) == EXE(0x00D313C8) && g_actLog < 40) {
                char l1[100], l2[100]; l1[0]=l2[0]=0;
                for (int i = 0; i < 16; ++i) { char t[4]; sprintf(t,"%02X ",cb[i]);      strcat(l1,t); }
                for (int i = 16; i < 32; ++i){ char t[4]; sprintf(t,"%02X ",cb[i]);      strcat(l2,t); }
                Log("[dlc] VISUAL %s comp[%u] +00 %s", tag, k, l1);
                Log("[dlc] VISUAL %s comp[%u] +10 %s", tag, k, l2);
            }
            uint32_t after = *reinterpret_cast<uint32_t*>(cb + 4);
            if (g_actLog < 40) {
                ++g_actLog;
                Log("[dlc] ACTIVATE %s comp[%u] vt=%08X handle +4: %08X -> %08X%s",
                    tag, k, *reinterpret_cast<uint32_t*>(cb), before, after,
                    (before == 0 && after != 0) ? "   <== REGISTERED" : "");
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] ACTIVATE %s: FAULTED", tag);
    }
}

// Diagnostic: dump a visible plate entity and an invisible wall (both type 0984415E) with their
// component lists

static void DumpEntityBytes(const char* what, void* e) {
    if (!e) { Log("[dlc] ENTDUMP %s: null", what); return; }
    __try {
        uint8_t* b = reinterpret_cast<uint8_t*>(e);
        Log("[dlc] ENTDUMP %s @%p vtable=%08X", what, e, *reinterpret_cast<uint32_t*>(b));
        for (int row = 0; row < 8; ++row) {
            char line[128]; line[0] = 0;
            for (int i = 0; i < 16; ++i) { char t[4]; sprintf(t, "%02X ", b[row * 16 + i]); strcat(line, t); }
            Log("[dlc] ENTDUMP %s   +%02X  %s", what, row * 16, line);
        }
        // component list: entity+0x80 DArray (base +0, count low 14 bits of +4)
        for (uint32_t off = 0x60; off <= 0xA0; off += 8) {
            uint32_t base = *reinterpret_cast<uint32_t*>(b + off);
            uint32_t cnt  = *reinterpret_cast<uint32_t*>(b + off + 4) & 0x3FFF;
            if (base >= 0x00010000u && base < 0x80000000u && cnt > 0 && cnt < 64) {
                Log("[dlc] ENTDUMP %s   DArray at +%#04x: base=%08X count=%u", what, off, base, cnt);
                if (off == 0x80) {
                    // each component, for a side-by-side compare
                    for (uint32_t k = 0; k < cnt && k < 24; ++k) {
                        uint32_t slot = *reinterpret_cast<uint32_t*>(base + 4 * k);
                        void* c = DerefRefSlot(reinterpret_cast<void*>(slot));
                        if (!c) c = reinterpret_cast<void*>(slot);
                        if (!c) { Log("[dlc] ENTDUMP %s     comp[%u] null", what, k); continue; }
                        uint8_t* cb = reinterpret_cast<uint8_t*>(c);
                        Log("[dlc] ENTDUMP %s     comp[%u] @%p vt=%08X  %02X %02X %02X %02X %02X %02X %02X %02X",
                            what, k, c, *reinterpret_cast<uint32_t*>(cb),
                            cb[4],cb[5],cb[6],cb[7],cb[8],cb[9],cb[10],cb[11]);
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] ENTDUMP %s: FAULTED", what);
    }
}

// Port of PS3 sub_84AA40 (off by default, see g_energizePortPath):
//   sub_84AA40(eo, flag):
//       wall = deref(eo+4);              if (!valid) return
//       id   = *(u32*)(wall + 0x64)                      // PC: wall + 116
//       ev   = sub_81FC10()                              // PC: sub_A0CCD0()
//       ev[4] = flag ^ 1                                 // flag 0 enables
//       ev[5] = 0xCB0F23F4                               // CRC32("Component")
//       ev[1] = ev[2] = sub_140848(refmgr, wall)         // PC: sub_513AD0(0xE483B0, wall)
//       sub_A75FC0(ev, sub_D41C18(id) + 72)              // PC: sub_8839D0(sub_91DAF0(id) + 60)
// PC's sub_A0CCD0 already appends to dword_F38510 (lock unk_F38520), so sub_8839D0 only notifies.
// Each step is guarded separately.
static void* const     PCF_REF_MGR       = reinterpret_cast<void*>(EXE(0x00E483B0));

#define PORT_STEP(name, expr)                                                        \
    __try { expr; }                                                                  \
    __except (EXCEPTION_EXECUTE_HANDLER) {                                           \
        Log("[dlc] PORT84AA40: FAULT at %s (code %08X)", name, GetExceptionCode());  \
        return false;                                                                \
    }

// Diagnostic (DLC_ENERGIZE_CONTROL): post the disable event to the visible plate entity, to test the
// event path itself, and log the plate's stage window beside the wall's. sub_A41AB0 routes through
// sub_A419E0, which drops entities whose stage window is not inside the current one.
static bool g_energizeControl = false;
static bool g_controlFired    = false;

static void EnergizeControl(void* plateEntity) {
    static bool s_platedumped = false;
    if (plateEntity && !s_platedumped) {
        s_platedumped = true;
        DumpEntityBytes("PLATE(visible)", plateEntity);
        // the plate's Visuals too (registered instances of the wall's class)
        if (g_energizeActivateFwd) ActivateEntityComponents(plateEntity, "PLATE", false);  // inspect only -- calling slot 17 here blacked out the plate
    }
    if (!g_energizeControl || g_controlFired || !plateEntity) return;
    g_controlFired = true;
    __try {
        // the plate's stage window, read as sub_A419E0 does (slot 5)
        uint16_t plo = 0, phi = 0; bool got = false;
        void** vt = *reinterpret_cast<void***>(plateEntity);
        typedef void* (__thiscall *GetRangeFn3)(void*);
        void* range = reinterpret_cast<GetRangeFn3>(vt[5])(plateEntity);
        if (range) {
            plo = *reinterpret_cast<uint16_t*>(reinterpret_cast<uint8_t*>(range) + 100);
            phi = *reinterpret_cast<uint16_t*>(reinterpret_cast<uint8_t*>(range) + 102);
            got = true;
        }
        uint16_t glo = 0, ghi = 0;
        void* st = reinterpret_cast<StageGlobalFn>(EXE(0x00840AB0))();
        if (st) {
            glo = *reinterpret_cast<uint16_t*>(reinterpret_cast<uint8_t*>(st) + 100);
            ghi = *reinterpret_cast<uint16_t*>(reinterpret_cast<uint8_t*>(st) + 102);
        }
        bool passes = got && plo >= glo && phi <= ghi;
        Log("[dlc] CONTROL: plate=%p plateRange=[%u,%u]%s gate=[%u,%u] -> %s",
            plateEntity, plo, phi, got ? "" : "(UNREADABLE)", glo, ghi,
            passes ? "PASSES the gate" : "EXCLUDED by the gate");

        typedef void* (__thiscall *MakeRefFn2)(void* self, void* entity);
        void* const REF_MGR = reinterpret_cast<void*>(EXE(0x00E483B0));
        void* r = reinterpret_cast<MakeRefFn2>(EXE(0x00513AD0))(REF_MGR, plateEntity);
        if (!r) { Log("[dlc] CONTROL: could not make a ref to the plate"); return; }
        _InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(
            reinterpret_cast<uint8_t*>(r) + 4), 1);      // hold it; deliberately never released
        memset(g_energizeScratch, 0, sizeof(g_energizeScratch));
        g_energizeScratch[28] = 0;                        // 0 == disable
        g_energizeScratch[29] = ENERGIZE_COMPONENT_TYPEHASH;
        void* slot = r;
        Log("[dlc] CONTROL: posting DISABLE to the plate entity (ref=%p)", r);
        reinterpret_cast<EnableComponentFn>(ADDR_ENABLE_COMPONENT_EVENT)(g_energizeScratch, &slot);
        Log("[dlc] CONTROL: posted -- if the plate visibly disappears, the event path is CORRECT");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] CONTROL: FAULTED (code %08X)", GetExceptionCode());
    }
}

// Diagnostic: snapshot each type-6 plate's component (28 bytes) and params (72 bytes) and log changed
// bytes. PS3's use handler sub_7650B0 fires params+8 (OnUseEvent) and params+16 (ActivationFXs).
struct PlateWatch { void* comp; uint8_t c[28]; uint8_t p[72]; bool init; };
static PlateWatch g_plateWatch[32];
static int        g_plateWatchN = 0;
static int        g_watchLog    = 0;

static void WatchPlateState(void* comp, void* params, uint32_t idx) {
    PlateWatch* w = nullptr;
    for (int i = 0; i < g_plateWatchN; ++i) if (g_plateWatch[i].comp == comp) { w = &g_plateWatch[i]; break; }
    if (!w) {
        if (g_plateWatchN >= 32) return;
        w = &g_plateWatch[g_plateWatchN++];
        memset(w, 0, sizeof(*w));
        w->comp = comp;
    }
    __try {
        uint8_t cur_c[28], cur_p[72];
        memcpy(cur_c, comp, 28);
        memcpy(cur_p, params, 72);
        if (!w->init) { memcpy(w->c, cur_c, 28); memcpy(w->p, cur_p, 72); w->init = true; return; }
        for (int b = 0; b < 28; ++b) {
            if (cur_c[b] != w->c[b] && g_watchLog < 80) {
                ++g_watchLog;
                Log("[dlc] PLATE STATE plate[%u] component+%#04x: %02X -> %02X", idx, b, w->c[b], cur_c[b]);
            }
        }
        for (int b = 0; b < 72; ++b) {
            if (cur_p[b] != w->p[b] && g_watchLog < 80) {
                ++g_watchLog;
                Log("[dlc] PLATE STATE plate[%u] params+%#04x: %02X -> %02X", idx, b, w->p[b], cur_p[b]);
            }
        }
        memcpy(w->c, cur_c, 28);
        memcpy(w->p, cur_p, 72);
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
}

// Enumerate plates as sub_6E5E40 does: the powers manager's list at this+48 (8-byte entries),
// params at obj+24, plate/context at obj+8; params type (params+4) 6 = MagicType_Energizer.
static void EnergizeTickImpl() {
    if (!g_energizeEnabled) return;
    // log the clock stopping; the state machine needs no pause test of its own
    {
        static int s_wasPaused = -1;
        const bool paused = GamePaused();
        if (static_cast<int>(paused) != s_wasPaused) {
            s_wasPaused = paused;
            Log("[dlc] energize: game %s (game clock %u ms, wall %lu ms)",
                paused ? "PAUSED -- wall timers held" : "running", GameTimeMs(), GetTickCount());
        }
    }
    __try {
        void* pm = reinterpret_cast<GetPowersMgrFn2>(ADDR_GET_POWERS_MGR)(0);
        if (!pm) return;
        uint32_t* p    = reinterpret_cast<uint32_t*>(pm);
        uint32_t  base = p[12];
        uint32_t  n    = p[13] & 0x3FFF;
        if (!base || n > 4096) return;
        if (g_energizeScanLog < 3) {
            ++g_energizeScanLog;
            Log("[dlc] energize: scan pm=%p list base=%08X n=%u", pm, base, n);
        }
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t* ent = reinterpret_cast<uint32_t*>(base + 8 * i);
            // 8-byte entries { u32 key, ref* object } (iterator sub_6E0E80)
            void* obj = DerefRefSlot(reinterpret_cast<void*>(ent[1]));
            if (!obj) continue;
            uint32_t params = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(obj) + 24);
            if (!params) continue;
            uint32_t type = *reinterpret_cast<uint32_t*>(params + 4);
            if (g_energizeScanLog < 3 || (g_energizeTypeLog < 24 && ++g_energizeTypeLog)) {
                Log("[dlc] energize:   plate[%u] obj=%p params=%08X type=%u%s",
                    i, obj, params, type, type == 6 ? "  <== ENERGIZER" : "");
            }
            if (type != 6) continue;                    // MagicType_Energizer
            // Diagnostic: watch the plate state for the byte its use writes
            WatchPlateState(obj, reinterpret_cast<void*>(params), i);
            void* ctx = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(obj) + 8);
            EnergizeControl(ctx);          // fires once, on the first type-6 plate seen
            uint32_t eon = ArrayCount(reinterpret_cast<void*>(params), 0x40);
            static uint32_t s_lastPlateLog = 0;
            uint32_t now = GetTickCount();
            if (now - s_lastPlateLog > 3000) {
                s_lastPlateLog = now;
                Log("[dlc] energize:   type-6 plate ctx=%p EnergizeObjectList n=%u%s", ctx, eon,
                    eon == 0 ? "  (EMPTY -- nothing to energize)" : "");
            }
            EnergizeParamsTick(reinterpret_cast<void*>(params), ctx);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] energize: tick FAULTED (code %08X) after scanLog=%d typeLog=%d, disabling",
            GetExceptionCode(), g_energizeScanLog, g_energizeTypeLog);
        g_energizeEnabled = false;
    }
}

// Diagnostic: registry watch for the FX (when they exist and when they stop), polled through
// sub_534F20 from the 50 ms tick. Controls: DLC-only FX from the same Tomb bundle.
//
// Pin the two energize FX. sub_519EA0 takes one use-count per created resource
// (`*v12 = handle; _InterlockedExchangeAdd(handle+2, 1)`) and drops them when the load list is
// released; sub_5104A0 then frees anything unclaimed (`if ((handle[2] & 0xE0FFFFFF) == 0)`).
// A ref field does not own its target (sub_4464B0 is net zero); resources are claimed by their
// owner's Init in the ::Data::Init passes. MagicPlateEnergizeComponentParams inherits
// MagicPlateRebound's Init, which does not know +0x20/+0x24, so the two FX were freed 63 ms after
// creation. We take the claim for the session, before the load: the loader's skip test reads
// *handle, not the count, so the create still runs and the release goes 2 -> 1.
static const uintptr_t ADDR_REF_MANAGER = EXE(0x00E483B0);   // confirmed: sub_513B60's `this + 120h`
                                                        // is the shared null ref at 0xE484D0
static const uintptr_t ADDR_GET_HANDLE  = EXE(0x00513B60);   // __thiscall(refMgr, uid, obj) -> handle
                                                        // (retn 8; bumps handle+4 for the caller)
static bool g_fxPinned = false;

static void EnergizePinFxResources() {
    if (g_fxPinned) return;
    typedef void* (__thiscall *GetHandleFn)(void* mgr, uint32_t uid, void* obj);
    GetHandleFn getHandle = reinterpret_cast<GetHandleFn>(ADDR_GET_HANDLE);
    const uint32_t uids[2] = { UID_FX_APPEAR, UID_FX_WARN };
    __try {
        for (int i = 0; i < 2; ++i) {
            void* h = getHandle(reinterpret_cast<void*>(ADDR_REF_MANAGER), uids[i], nullptr);
            if (!h || IsBadReadPtr(h, 16)) {
                Log("[dlc] energize: PIN %08X -- no handle (%p)", uids[i], h);
                continue;
            }
            volatile LONG* users = reinterpret_cast<volatile LONG*>(
                                       reinterpret_cast<uint8_t*>(h) + 8);
            LONG before = *users;
            InterlockedExchangeAdd(const_cast<LONG*>(users), 1);
            uint32_t* r = reinterpret_cast<uint32_t*>(h);
            Log("[dlc] energize: PIN %08X handle=%p obj=%p users %08X -> %08X (w1=%08X uid=%08X)",
                uids[i], h, reinterpret_cast<void*>(r[0]), before, *users, r[1], r[3]);
        }
        g_fxPinned = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] energize: PIN FAULTED (code %08X)", GetExceptionCode());
        g_fxPinned = true;   // do not retry a faulting path every 50 ms
    }
}

struct FxWatchEntry { uint32_t uid; const char* name; void* last; bool seen; };
static FxWatchEntry g_fxWatch[] = {
    // the two pinned FX, kept as regression checks
    { 0x8BD58000u, "FX_Energizer_Appearance",              nullptr, false },
    { 0x8385B98Fu, "FX_Energizer_Warning",                 nullptr, false },
    // lighting: the DLC's skylights and post-effects (the converted data matches the PS3 source)
    { 0x66484631u, "DLC_Skylight_Corrupted [world default]", nullptr, false },
    { 0xBAB7A694u, "DLC_Skylight_Tomb_Corrupted",          nullptr, false },
    { 0xBAB7B643u, "DLC_Skylight_BallRoom_Corrupted",      nullptr, false },
    { 0xBAB78E27u, "DLC_Skylight_Hammam_Corrupted",        nullptr, false },
    { 0x66484642u, "PostEffects_DLCWorld_DLC_Corrupted",   nullptr, false },
    // controls: a DLC-only FX from the Tomb bundle, and a resource known to resolve
    { 0xE5E3D555u, "FX_DLC_Fresque_Glow [DLC-only ctrl]",  nullptr, false },
    { 0x8D80926Cu, "ENERGIZEWALL entity [known-good]",     nullptr, false },
};
static int g_fxWatchLines = 0;

static void EnergizeFxRegistryWatch() {
    if (g_fxWatchLines >= 80) return;
    void* reg = nullptr;
    __try {
        reg = *reinterpret_cast<void**>(ADDR_UID_REGISTRY);
        if (!reg || IsBadReadPtr(reg, 4)) return;
        if (*reinterpret_cast<uint8_t*>(ADDR_UID_REGISTRY_FLAG) == 0) return;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    EnergizePinFxResources();

    typedef void* (__thiscall *FindByUidFn)(void* registry, uint32_t uid);
    FindByUidFn find = reinterpret_cast<FindByUidFn>(ADDR_FIND_BY_UID);
    for (int i = 0; i < static_cast<int>(sizeof(g_fxWatch) / sizeof(g_fxWatch[0])); ++i) {
        FxWatchEntry* w = &g_fxWatch[i];
        void* cur = nullptr;
        __try {
            cur = find(reg, w->uid);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
        if (w->seen && cur == w->last) continue;
        // report the first observation too: "null since boot" vs "never looked at"
        Log("[dlc] fxwatch t=%ums %-40s %p -> %p%s", GetTickCount(), w->name, w->last, cur,
            (w->seen && w->last && !cur) ? "   <<< DESTROYED" : (cur && !w->last ? "   (created)" : ""));
        w->last = cur;
        w->seen = true;
        ++g_fxWatchLines;
    }
}

// Diagnostic: who clears the wall Visual's ActiveSlots bits. sub_86AB80 (Entity vtable[19]) is the
// only API that does (mode 0 set, 1 clear, 2 toggle; v9[12] &= ~(1 << bit)), called only virtually,
// so the hook logs its return address.
//
//   sub_86AB80:  83 EC 0C            sub esp, 0Ch
//                8B 44 24 14         mov eax, [esp+14h]
//                57                  push edi            = 8 bytes, whole instructions
static const uintptr_t ADDR_SUB_86AB80 = EXE(0x0086AB80);
static uintptr_t g_ret86AB88 = EXE(0x0086AB88);

extern "C" void __cdecl EntityActivateProbe(void* ent, int mode, uint32_t th, int bit, void* ret) {
    if (!g_energizeEnabled) return;
    __try {
        // only entities we drive
        for (int i = 0; i < g_wallWatchCount; ++i) {
            if (g_wallWatch[i] != ent) continue;
            Log("[dlc] ACT: entity=%p [%s] mode=%d(%s) typehash=%08X bit=%d  caller=%08X",
                ent, (i == 0) ? "watch0" : "watchN", mode,
                mode == 0 ? "SET" : mode == 1 ? "CLEAR" : "TOGGLE", th, bit,
                reinterpret_cast<uint32_t>(ret));
            break;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
}

__declspec(naked) void Sub86AB80Entry() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+36]          // return address: pushad(32) + pushfd(4) puts it at +36.
        push eax
        mov eax, [esp+52]          // bit   (arg3: retaddr+12)
        push eax
        mov eax, [esp+52]          // typehash (arg2)
        push eax
        mov eax, [esp+52]          // mode (arg1)
        push eax
        push ecx                   // this
        call EntityActivateProbe
        add esp, 20
        popfd
        popad
        sub esp, 0Ch
        mov eax, [esp+14h]
        push edi
        jmp [g_ret86AB88]
    }
}

static void PatchEntityActivateProbe() {
    uint8_t* at = reinterpret_cast<uint8_t*>(ADDR_SUB_86AB80);
    static const uint8_t expect[8] = { 0x83, 0xEC, 0x0C, 0x8B, 0x44, 0x24, 0x14, 0x57 };
    if (memcmp(at, expect, 8) != 0) { Log("[dlc] DEACT: prologue mismatch -- not patching"); return; }
    DWORD old = 0;
    if (!VirtualProtect(at, 8, PAGE_EXECUTE_READWRITE, &old)) { Log("[dlc] DEACT: VP failed"); return; }
    at[0] = 0xE9;
    *reinterpret_cast<int32_t*>(at + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Sub86AB80Entry) - (ADDR_SUB_86AB80 + 5));
    at[5] = 0x90; at[6] = 0x90; at[7] = 0x90;
    VirtualProtect(at, 8, old, &old);
    Log("[dlc] DEACT: Entity activate hook installed -> %p", &Sub86AB80Entry);
}


// ---- plates: Cheat Engine override ---------------------------------------------------------------
// g_togglePlates 2 (default) leaves plates to DLCGamePlayAddon (dlcworldcomponent.dll); writing 0 or
// 1 forces plate types 1 and 6 off/on once, through the engine's own sub_6E5E40.
static void PlateToggleTick() {
    static int s_currentPlateState = -1;
    typedef void* (__cdecl* GetPowersMgrFn)(int);
    typedef void (__thiscall* ActPlatesFn)(void*, int, int);
    void* pm = reinterpret_cast<GetPowersMgrFn>(EXE(0x006CAE20))(0);
    if (!pm) { s_currentPlateState = -1; return; }      // leaving the world / loading
    if (g_togglePlates > 1 || static_cast<int>(g_togglePlates) == s_currentPlateState) return;
    s_currentPlateState = static_cast<int>(g_togglePlates);
    __try {
        g_inOurPlateCall = true;
        reinterpret_cast<ActPlatesFn>(EXE(0x006E5E40))(pm, 1, s_currentPlateState ? 1 : 0);
        reinterpret_cast<ActPlatesFn>(EXE(0x006E5E40))(pm, 6, s_currentPlateState ? 1 : 0);
        g_inOurPlateCall = false;
        Log("[dlc] TOGGLE PLATES: type 1 and 6 set to %d (Cheat Engine)", s_currentPlateState);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_inOurPlateCall = false;
    }
}

// ---- exports -------------------------------------------------------------------------------------
extern "C" __declspec(dllexport) bool EnergizeInit(const EnergizeHost* host) {
    if (!host || host->size < sizeof(EnergizeHost) || host->abiVersion != ENERGIZE_ABI_VERSION) return false;
    g_host = host;
    if (host->CfgFloat) {
        g_energizeMargin  = host->CfgFloat("DLC_ENERGIZE_MARGIN", g_energizeMargin);
        g_energizeCrossMs = (uint32_t)host->CfgFloat("DLC_ENERGIZE_CROSS_MS", (float)g_energizeCrossMs);
    }
    Log("[dlc] energize tuning: margin=%.2f crossMs=%u", g_energizeMargin, g_energizeCrossMs);
    g_energizeEnabled     = !CfgHas("DLC_NO_ENERGIZE");      // on unless switched off
    g_energizeBypassGate  = CfgHas("DLC_ENERGIZE_BYPASS_GATE");
    g_energizeHold        = CfgHas("DLC_ENERGIZE_HOLD");
    g_energizeCollision   = CfgHas("DLC_ENERGIZE_COLLISION");
    g_energizeControl     = CfgHas("DLC_ENERGIZE_CONTROL");
    g_energizeActivateFwd = CfgHas("DLC_ENERGIZE_ACTIVATE");
    if (CfgHas("DLC_ENERGIZE_MODE0")) g_energizeEventMode = 0;
    if (CfgHas("DLC_ENERGIZE_MODE1")) g_energizeEventMode = 1;
    if (CfgHas("DLC_ENERGIZE_MODE2")) g_energizeEventMode = 2;
    Log("[dlc] energize event mode = %u", g_energizeEventMode);
    if (g_energizeCollision)   Log("[dlc] DLC_ENERGIZE_COLLISION set: wall colliders WILL be activated (expect the 0x844DCC fault)");
    if (g_energizeActivateFwd) Log("[dlc] DLC_ENERGIZE_ACTIVATE set: activating wall components directly");
    if (g_energizeControl)     Log("[dlc] DLC_ENERGIZE_CONTROL set: will post one DISABLE to the plate entity");
    if (g_energizeHold)        Log("[dlc] DLC_ENERGIZE_HOLD set: stopping after stage A so walls stay enabled");
    if (g_energizeBypassGate)  Log("[dlc] DLC_ENERGIZE_BYPASS_GATE set: posting enable events directly");
    if (g_energizeEnabled) {
        PatchEntityActivateProbe();
        PatchSub844DB0();
        PatchPlateActivateProbe();
        PatchPlateBounceHook();
        PatchPlateEventHook();
        Log("[dlc] energize plate behaviour ACTIVE (DLC_NO_ENERGIZE switches it off)");
    }
    return true;
}

// The wall cycle runs every frame, as on console: the plate's update walker calls each EnergizeObject's
// update (X360 sub_8262A7B0) once per game update. Its deadlines are tuned to the frame -- a wall the
// plate's launch must see is due right at the end of the bounce (1.0 s on the Ballroom plates) -- and
// the 50 ms tick reached stage A 16-60 ms late, after the flight had been set up, so the Prince flew
// through a wall that appeared a moment later. The host calls EnergizeFrameTick from its per-frame
// PeekMessageA hook, at the top of the game loop and so before the Prince's update in that frame.
static bool g_frameTickSeen = false;

extern "C" __declspec(dllexport) void EnergizeFrameTick(void) {
    g_frameTickSeen = true;
    EnergizeTickImpl();
    TraceFrame();
}

// 50 ms housekeeping: Cheat Engine toggles and the FX registry watch. Also runs the wall cycle for a
// host that never calls EnergizeFrameTick.
extern "C" __declspec(dllexport) void EnergizeTick(void) {
    __try { PlateToggleTick(); } __except (EXCEPTION_EXECUTE_HANDLER) { }
    EnergizeFxRegistryWatch();
    if (!g_frameTickSeen) EnergizeTickImpl();
}

extern "C" __declspec(dllexport) void EnergizeWorldReset(void) {
    g_traceArmAt  = 0;
    g_traceParams = nullptr;
    g_traceCtx    = nullptr;
    ResetEnergizeWorldState();
}

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
