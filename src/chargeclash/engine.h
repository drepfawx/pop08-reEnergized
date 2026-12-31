// =================================================================================================
// The PC engine, as this port needs it.
//
// RULE FOR THIS FILE: every entry is a PC address matched to a specific X360 function, with the
// X360 name written beside it. A line with no X360 counterpart does not belong here.
//
// PrinceOfPersia_Launchera.exe has no ASLR; base 0x400000 is fixed.
// =================================================================================================
#pragma once
#include <windows.h>
#include <stdint.h>
#include "../common/exe_addr.h"

namespace eng {

// ---- safe primitives ---------------------------------------------------------------------------
inline bool RdU32(uint32_t a, uint32_t* out) {
    if (!a || IsBadReadPtr(reinterpret_cast<void*>(a), 4)) return false;
    __try { *out = *reinterpret_cast<uint32_t*>(a); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}
inline bool RdF32(uint32_t a, float* out) {
    uint32_t v; if (!RdU32(a, &v)) return false; *out = *reinterpret_cast<float*>(&v); return true;
}
inline bool RdU8(uint32_t a, uint8_t* out) {
    if (!a || IsBadReadPtr(reinterpret_cast<void*>(a), 1)) return false;
    __try { *out = *reinterpret_cast<uint8_t*>(a); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}
inline bool RdU16(uint32_t a, uint16_t* out) {
    if (!a || IsBadReadPtr(reinterpret_cast<void*>(a), 2)) return false;
    __try { *out = *reinterpret_cast<uint16_t*>(a); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}
inline bool WrU8(uint32_t a, uint8_t v) {
    if (!a || IsBadWritePtr(reinterpret_cast<void*>(a), 1)) return false;
    __try { *reinterpret_cast<uint8_t*>(a) = v; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}
inline bool WrU32(uint32_t a, uint32_t v) {
    if (!a || IsBadWritePtr(reinterpret_cast<void*>(a), 4)) return false;
    __try { *reinterpret_cast<uint32_t*>(a) = v; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}

// ---- globals -----------------------------------------------------------------------------------
inline uint32_t FightManager() { uint32_t v = 0; RdU32(EXE(0x00F38130), &v); return v; }   // dword_82E09510
static const uint32_t ADDR_TIMESCALE_MGR = EXE(0x00F38218);
static const uint32_t ADDR_PLAY_CONTEXT  = EXE(0x00D8E898);   // the ctx ActionComponent::Play wants

// ---- fight manager -----------------------------------------------------------------------------
typedef uint32_t (__thiscall* GetRecordFn)(uint32_t mgr, uint32_t entity, char flag);   // sub_826CDC00
static const GetRecordFn GetRecord = reinterpret_cast<GetRecordFn>(EXE(0x007CCC80));

typedef int (__thiscall* Broadcast1Fn)(uint32_t list, int a);        // the 1-arg sibling
typedef int (__thiscall* Broadcast2Fn)(uint32_t list, int a, int b); // sub_824D7898
static const Broadcast1Fn Broadcast1 = reinterpret_cast<Broadcast1Fn>(EXE(0x004F27A0));
static const Broadcast2Fn Broadcast2 = reinterpret_cast<Broadcast2Fn>(EXE(0x0065A770));
enum : uint32_t { FM_LISTENERS = 12, FM_CAMERA = 32 };

// FM_PAIRDISTSQ -- the fight manager's own cached distance SQUARED between the two duellists.
//
// Every distance test in the charge reads this one field; console never computes positions:
//     sub_827FCE98  lfs f11, 0xA9C(fightMgr)   vs TriggerClashDistance^2
//     sub_827FD370  lfs f11, 0xA9C(fightMgr)   vs (Trigger + MinSprintDistance)^2
//     sub_827FD638  lfs f13, 0xA9C(fightMgr)   vs TriggerClashDistance^2  (camera + clash gate)
//
// It was written off as X360-only and replaced with our own position subtraction, which reported a
// flat dist=321 for an entire sprint while the Prince was visibly closing on the King -- so the
// camera and the clash could never fire, and the sprint only ever ended on the watchdog.
//
// The offset comes from the sub_82739E20 <-> sub_81E7C0 twin pair (the same pair that pinned several
// controller slots), where the identical comparison appears on both sides:
//     X360  *(float *)(dword_82E09510 + 2716) > v5       // v5  = v4 * v4
//     PC    *(float *)(dword_F38130   + 1900) > v19*v19
// i.e. X360 +0xA9C (2716) -> PC +0x76C (1900).
enum : uint32_t { FM_PAIRDISTSQ = 1900 };   // X360 +2716 (0xA9C)

// ---- the duellist record -----------------------------------------------------------------------
// Proven by aligning PC sub_7CBE60 against X360 sub_826CCB38.
enum : uint32_t {
    REC_POSITIONING = 0x30,    // X360 +0x30
    REC_ACTIONCOMP  = 0x240,   // X360 +0x340
    REC_CONTROLLER  = 0x244,   // X360 +0x344
    REC_PACK        = 0x248,   // X360 +0x34C  <- the DuelPackAddon. See the correction below.
    REC_FIELD24C    = 0x24C,   // X360 +0x350
    REC_SELECTOR    = 0x250,   // X360 +0x354
    REC_POS_VALID   = 0x25A,   // X360 +0x35F -- gates REC_POSITIONING
    REC_CLASH_FLAG  = 0x25F,   // X360 +0x364
};
// CORRECTION, 2026-09-12, from a live record dump:
//
//     prince rec=054e0070 | +240=2c58a340 +244=21070f78 +248=12927a60 +24C=054e0530 +250=74bb03cc
//     enemy  rec=054e02d0 | +240=2b295080 +244=33580f78 +248=10d2cae0 +24C=00000000 +250=74b30cd8
//
// +248 holds 0x1292xxxx for the Prince and 0x10d2xxxx for the NPC -- the exact address ranges the
// host's own DuelPackAddon apply log reports for those two behaviours. So **PC keeps the pack on
// the record at +0x248**, and PC's `sub_7CCEA0(fightMgr, entity)` (which returns record[146],
// i.e. record + 0x248) is the pack accessor.
//
// The earlier claim that "PC has no pack field on the record" was wrong, and so was the reasoning
// behind it. X360 resets seven dwords in this block and skips 0x34C; PC resets six. I assumed the
// field PC lacks is the one X360 does not reset. It is not: PC has the pack AND resets it, and the
// dropped field is X360's **0x348**. That makes the whole block line up consistently --
//     X360 0x340 -> PC 0x240 (ActionComponent, measured by pointer identity)
//     X360 0x344 -> PC 0x244 (controller)
//     X360 0x348 -> dropped on PC
//     X360 0x34C -> PC 0x248 (the pack)
//     X360 0x350 -> PC 0x24C
//     X360 0x354 -> PC 0x250 (attack selector, measured independently from sub_8028C0)
// -- with BOTH independently known offsets landing where the alignment predicts, which the old
// reading only managed for one of them.
//
// sub_7CCEA0 is NOT a duel accessor. Its result reports +108 = 0x4000c003, a packed DArray count
// (& 0x3FFF == 3), because that is inside the DuelPack's own array block. The "+124 is read off it,
// same as Duel::EnterSlapping reads this+124" argument was circumstantial and wrong.
// ---- the controller vtable ---------------------------------------------------------------------
//
// record + REC_CONTROLLER holds GetComponent(26). The console's ComplexCharge code calls four
// methods on it, by byte offset into its vtable: +404, +444, +520 and a couple of low ones. Those
// numbers are X360's. Carrying them over unchanged is what produced the very first bind crash --
// "jump press -> asking sub_827E86B8's gates" immediately followed by ChargeClashTick FAULTED
// C0000005 -- because this vtable does NOT line up between the two builds.
//
// The correspondence below is MEASURED, not assumed. Method: find functions that dispatch on this
// same object in both binaries, pair them as twins (same field offsets, same constants, same
// callees), and read off the offset each build uses for the same call. The object is reachable
// through four different fields depending on which class holds it -- record+0x344/+0x244,
// +0x3B4, +0x8FC, +0x120 (the last three are the same on both builds) -- which gives plenty of
// twin pairs to work from.
//
//   twin pair                            X360 offset (slot)      PC offset (slot)      delta
//   sub_82719B48  <-> sub_806230         0x80, 0x84 (32,33)      0x80, 0x84            0
//   sub_82719F20  <-> sub_806520         0xa0, 0xa4 (40,41)      0xa0, 0xa4            0
//   sub_82739E20  <-> sub_81E7C0         0xbc (47)               0xbc                  0
//   sub_826CEBF8  <-> sub_7CD810         0xfc (63)               0xf8                 -4
//   sub_82739E20  <-> sub_81E7C0         0x100 (64)              0xfc                 -4
//   sub_826CB448  <-> sub_7CB5E0         0x154, 0x158 (85,86)    0x14c, 0x150         -8
//   sub_8279DFA0  <-> sub_75D500         0x174 (93)              0x16c                -8
//   sub_826F1850  <-> sub_7E39B0         0x198, 0x19c (102,103)  0x190, 0x194         -8
//   sub_8279DFA0  <-> sub_75D500         0x1a8, 0x1ac (106,107)  0x198, 0x19c        -16
//   sub_8279DFA0  <-> sub_75D500         0x1b0 (108)             0x1a0               -16
//   sub_827C03F0  <-> sub_77EFE0         0x1c8, 0x1cc (114,115)  0x1a4, 0x1a8        -36
//   sub_826CEBF8  <-> sub_7CD810         0x1d4 (117)             0x1b0               -36
//   sub_82747740  <-> sub_82D7xx         0x1d8 (118)             0x1b4               -36
//   sub_826FE710  <-> sub_7EFA90         0x1dc (119)             0x1b8               -36
//   sub_82744BB8  <-> sub_82A950         0x1f0 (124)             0x1cc               -36
//   sub_8263EBE0  <-> sub_6C2F00         0x1fc (127)             0x1d8               -36
//   sub_8275ADC8  <-> sub_728C30         0x208 (130)             0x1e4               -36
//   sub_82744BB8  <-> sub_82A950         0x220 (136)             0x1fc               -36
//   sub_827C03F0  <-> sub_77EFE0         0x224 (137)             0x200               -36
//
// The delta is STAGED, not a uniform shift: 0 -> -4 -> -8 -> -16 -> -36. PC's controller class is
// missing nine virtuals, in three groups, and the groups sit at:
//
//     one slot between 47 and 63
//     one slot between 64 and 85
//     slots 104-105   -- their only X360 caller, sub_826CB508, has no PC twin
//     slots 109-113   -- their only X360 callers are blocks PC's twins do not contain
//
// 1 + 1 + 2 + 5 = 9, which is exactly the -36 bytes the top of the table shows. Every bracket is
// closed by a measured pair on both sides, and the total is self-consistent, so this is not an
// extrapolation.
//
// The consequence that matters:
//
//   *** X360 slot 111 (+444), the isLocalPlayer predicate sub_827E86B8 uses to decide which
//   *** duellist is the attacker, IS ONE OF THE FIVE MISSING SLOTS. It has no PC counterpart.
//
// PC slot 111 (+444) is a different method entirely (it is X360's slot 120), which is why calling
// it blew up. There is no "correct offset" to substitute -- see deviation [D3] in chargeclash.cpp
// for what is done instead. CTRL_IS_LOCAL is therefore deliberately absent from this enum: there
// is nothing to put in it.
//
//   weak        X360 +404 (slot 101) -> PC +396 (slot 99)    DIRECTLY anchored, see below
//   direction   X360 +520 (slot 130) -> PC +484 (slot 121)   bracketed by slots 119 and 137, -36
//
// +404 is no longer just bracketed -- it has its own twin pair, found while checking whether the
// constant `weak=1` the charge keeps reporting was a misread. It is not:
//
//   X360 sub_826CFE68  =  `return record->controller->vt[404]()`, a bare accessor
//   X360 sub_826CFEF8  =  the function immediately after it: uses vt[404], else vt[400](1)
//   PC   sub_7CE480    =  the same bare accessor, reading vt + 0x18c (396)
//   PC   sub_7CE4C0    =  immediately after it, reading vt + 0x18c (396) AND vt + 0x188 (392)
//
// Same adjacency, same shapes, and the pair pins TWO slots at once: 404 -> 396 and 400 -> 392, both
// -8. So CTRL_IS_WEAK is right and `weak=1` is the engine's genuine answer for this fight -- the
// "_Weak" intro/RTW variants are the correct ones to be selecting. Do not go looking for a bug there.
enum : uint32_t { CTRL_IS_WEAK = 396, CTRL_DIRECTION = 484 };

// ---- the two duellists -------------------------------------------------------------------------
// sub_827E86B8 opens by fetching both duellist ENTITIES from the fight manager and turning each
// into a record. Both getters have exact PC twins -- byte-for-byte the same function, down to the
// `!= 1` test, the global's +372 field, and the weak-handle unpack:
//
//     X360 sub_826CE038  ->  PC sub_7CCEC0    entity handle at fightMgr + 64
//     X360 sub_826CE078  ->  PC sub_7CCEF0    entity handle at fightMgr + 672  (X360: + 944)
//
// The +944 -> +672 shift is the same one already recorded for "record B" in the fight manager, so
// these corroborate that independently. Using them means the bind takes its two actors from the
// engine exactly where the console takes them, rather than from anything we maintain ourselves.
typedef uint32_t (__thiscall* GetDuellistFn)(uint32_t mgr);
static const GetDuellistFn GetDuellistA = reinterpret_cast<GetDuellistFn>(EXE(0x007CCEC0));  // sub_826CE038
static const GetDuellistFn GetDuellistB = reinterpret_cast<GetDuellistFn>(EXE(0x007CCEF0));  // sub_826CE078

inline uint32_t DuellistA() {
    const uint32_t mgr = FightManager();
    if (!mgr) return 0;
    __try { return GetDuellistA(mgr); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
inline uint32_t DuellistB() {
    const uint32_t mgr = FightManager();
    if (!mgr) return 0;
    __try { return GetDuellistB(mgr); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// RecEntity -- console reads it as **(record); the record's first dword is a weak handle and the
// entity is handle[0], gated on handle[2] & 0x10000000. Verified IDENTICAL on both builds from the
// record-init function: X360 sub_82744BB8 `(*a2)[2] >> 28 & 1 ? **a2 : 0`, PC sub_82A950
// `(*(record[0] + 8) & 0x10000000) ? *record[0] : 0`. Same three reads, same bit.
inline uint32_t RecEntity(uint32_t rec) {
    uint32_t handle = 0, flags = 0, ent = 0;
    if (!RdU32(rec, &handle) || !handle) return 0;
    if (!RdU32(handle + 8, &flags)) return 0;
    if (!(flags & 0x10000000)) return 0;
    if (!RdU32(handle, &ent)) return 0;
    return ent;
}

// THE PACK.  Console reads it from record + 0x34C; PC's is at record + 0x248 and PC has its own
// accessor for it -- sub_7CCEA0(fightMgr, entity) returns record[146]. Same field, same gate, PC's
// own function, no offset arithmetic of ours.
typedef uint32_t (__thiscall* GetPackFn)(uint32_t mgr, uint32_t entity);
static const GetPackFn GetPackRaw = reinterpret_cast<GetPackFn>(EXE(0x007CCEA0));

inline uint32_t GetPack(uint32_t entity) {
    const uint32_t mgr = FightManager();
    if (!mgr || !entity) return 0;
    __try { return GetPackRaw(mgr, entity); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

typedef int (__thiscall* RefreshPositioningFn)(uint32_t posBlock, uint32_t entity);   // sub_8273F570
static const RefreshPositioningFn RefreshPositioning =
    reinterpret_cast<RefreshPositioningFn>(EXE(0x00825E20));

// sub_8028C0 position snap and orientation
typedef int (__thiscall* SetEntityPosFn)(uint32_t ent, const float* pos);
static const SetEntityPosFn SetEntityPos =
    reinterpret_cast<SetEntityPosFn>(EXE(0x00591590));

typedef int (__thiscall* SetEntityOrientationFn)(uint32_t ent, const float* facing, const float* up);
static const SetEntityOrientationFn SetEntityOrientation =
    reinterpret_cast<SetEntityOrientationFn>(EXE(0x00A382F0));

inline bool GetEntityPos(uint32_t ent, float* out) {
    if (!ent || !out) return false;
    uint32_t node = 0;
    RdU32(ent + 80, &node);
    if (node) {
        typedef uint32_t (*GetSpatialFn)(uint32_t);
        const GetSpatialFn GetSpatial = reinterpret_cast<GetSpatialFn>(EXE(0x0097A110));
        __try {
            uint32_t posPtr = GetSpatial(node);
            if (posPtr) {
                out[0] = *reinterpret_cast<float*>(posPtr + 16);
                out[1] = *reinterpret_cast<float*>(posPtr + 20);
                out[2] = *reinterpret_cast<float*>(posPtr + 24);
                return true;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    out[0] = *reinterpret_cast<float*>(ent + 16);
    out[1] = *reinterpret_cast<float*>(ent + 20);
    out[2] = *reinterpret_cast<float*>(ent + 24);
    return true;
}

// ---- character component (identical class on both builds: CRC e0883735, size 0x690) ------------
typedef uint32_t (__thiscall* GetCharCompFn)(uint32_t entity);      // sub_821D94D8
typedef int      (__thiscall* PushModeFn)(uint32_t modeObj, int m); // sub_821CC1A8
typedef int      (__thiscall* PopModeFn)(uint32_t modeObj);         // sub_821A2DA0
static const GetCharCompFn GetCharComp = reinterpret_cast<GetCharCompFn>(EXE(0x0087B9E0));
static const PushModeFn    PushMode    = reinterpret_cast<PushModeFn>(EXE(0x00871DC0));
static const PopModeFn     PopMode     = reinterpret_cast<PopModeFn>(EXE(0x008537E0));
enum : uint32_t { CC_MOTIONMODE = 116, CC_VELOCITY = 1424, CC_FLAG1488 = 1488, CC_CHARGE_MODE = 20 };

// ---- actions -----------------------------------------------------------------------------------
static const uint32_t VT_ACTIONCOMPONENT = EXE(0x00D940C8);
typedef void  (__thiscall* PlayActionFn)(uint32_t comp, uint32_t id, int loop, int a3, void* ctx);
// sub_822BAE68 / PC sub_A576F0 -- (component, index, alsoAcceptNearlyDone). Console: (comp, 0, 1).
typedef char  (__thiscall* ComponentFreeFn)(uint32_t comp, int a2, int a3);
typedef float (__thiscall* ActionProgressFn)(uint32_t comp, int slot);  // sub_822BB920
// sub_822BB368 / PC sub_A57A80 -- the CURRENT action's ELAPSED TIME (seconds), as opposed to
// ActionProgress's 0..1 fraction. The two functions are the same code except for the vtable slot
// they end on: X360 sub_822BB920 -> slot 76, sub_822BB368 -> slot 48, and PC sub_A57EC0 / sub_A57A80
// end on exactly those same two slots with the same body (the `& 0x3FFF` vs `>> 18` DArray tell
// confirms the pairing). sub_827EDCB8 needs the elapsed time, not the fraction.
typedef float (__thiscall* ActionElapsedFn)(uint32_t comp, int slot);   // sub_822BB368
static const PlayActionFn     PlayActionRaw  = reinterpret_cast<PlayActionFn>(EXE(0x00A57150));
// CORRECTED, 2026-09-12: this was 0x00A580D0, which is NOT sub_822BAE68's twin -- it is a
// different function with the OPPOSITE polarity, and that is what froze the charge forever.
//
//   X360 sub_822BAE68(a1,a2,a3): v = sub_822BA920(a1,a2); if (v) return sub_8223A1F8(v,a3); return 1;
//   PC   sub_A580D0  (this,a2):  v = sub_A57320(this,a2);  if (v) return sub_9FAC10(v);      return 0;
//                                                                                           ^^^^^^^^
// X360 returns 1 -- FREE -- when the component has no current action. sub_A580D0 returns 0. So
// "is this actor's action finished" answered "no" precisely when the actor was idle, RtWDone() could
// never become true, the machine sat in ReturnToWait forever, mode 20 was never popped and the graph
// state was never restored. That is the "pressing space broke the AI of both, Prince frozen, Mourning
// King strafing" report: the charge never ended.
//
// The real twin is sub_A576F0, which has X360's exact shape and inner function:
//
//   PC sub_A576F0(this, a2, a3): if (sub_A57320(this,a2)) return sub_9F02F0(a3); return 1;
//
// and PC sub_9F02F0 matches X360 sub_8223A1F8 line for line -- same *(u16*)(this[1]+32) index, the
// same `+25 == 4` test, the same `(+532) ? : (+500)` pick, the same result field +80, the same
// `vt[76]() < *(float*)(+500+48)` comparison, and the DArray packing tell (PC & 0x3FFF vs X360 >>18).
// PC sub_9F0380 is the near-miss sibling: it reads the LAST array element instead of the current
// index and returns field +40, so it is a different question. Console's call is (comp, 0, 1) and PC's
// own call sites push the same (0, 1).
static const ComponentFreeFn  ComponentFreeRaw = reinterpret_cast<ComponentFreeFn>(EXE(0x00A576F0));
static const ActionProgressFn ActionProgressRaw = reinterpret_cast<ActionProgressFn>(EXE(0x00A57EC0));
static const ActionElapsedFn  ActionElapsedRaw  = reinterpret_cast<ActionElapsedFn>(EXE(0x00A57A80));

// RETIRED, 2026-09-12 -- do not use. This found the ActionComponent by walking the entity's
// component array and matching VT_ACTIONCOMPONENT, a constant that was never verified. When the
// match failed it returned 0 and PlayOn went silently nowhere, which is why a whole test round
// produced a charge with no animations on either actor. Console reads the component off the
// duellist record instead -- use RecActionComp() / PlayOnRec() / ComponentFreeRec().
inline uint32_t ActionComponent_RETIRED_DoNotUse(uint32_t ent) {
    if (!ent || IsBadReadPtr(reinterpret_cast<void*>(ent), 136)) return 0;
    uint32_t arr = 0, packed = 0;
    if (!RdU32(ent + 128, &arr) || !RdU32(ent + 132, &packed)) return 0;
    uint32_t n = packed & 0x3FFF;                       // PC packing; X360 is >> 18
    if (!arr || !n || n > 256) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t c = 0, vt = 0;
        if (!RdU32(arr + 4 * i, &c) || !c) continue;
        if (RdU32(c, &vt) && vt == VT_ACTIONCOMPONENT) return c;
    }
    return 0;
}

// ---- duel events -------------------------------------------------------------------------------
typedef void (__stdcall* FireDuelEventFn)(int type, uint32_t target, int f, int payload); // sub_827046A8
static const FireDuelEventFn FireDuelEvent = reinterpret_cast<FireDuelEventFn>(EXE(0x007E8290));
enum : int {
    DE_COMPLEX_ATTACK_SUCCESS   = 8,
    DE_COMPLEX_ATTACK_FAILED    = 9,
    DE_CLASH_WEAPON             = 19,
    DE_CLASH_JUMP_ATTACK        = 28,
    DE_WAIT_FOR_DUELNODE_START  = 36,
    DE_COMPLEX_ATTACK_START     = 59,
    DE_COMPLEX_ATTACK_EXIT      = 61,
};
// 71 WonClash / 72 RequestClash are CONSOLE-ONLY; PC's table stops at 70.

// ---- character graph ---------------------------------------------------------------------------
// sub_82635088 (X360) <-> sub_6BBF90 (PC)
// PC sub_6BBF90 is a __thiscall member function on the Graph Manager object pointed to by *0x00F37F28
// (the twin of X360's dword_82E03114). Passes 	his in ecx and pushes (channel, a, b, c).
typedef int (__thiscall* SetGraphStateFn)(uint32_t graphMgr, uint32_t graphChannel, int a, int b, int c);
static const SetGraphStateFn SetGraphState = reinterpret_cast<SetGraphStateFn>(EXE(0x006BBF90));
static const uint32_t ADDR_GRAPH_MGR = EXE(0x00F37F28);
enum : uint32_t { ENT_GRAPH_CHANNEL = 196 };
enum : int {
    CGST_ENTER = 144, CGST_EXIT = 149, CGST_FIGHT = 150,
    CGST_CC_INSTIGATOR = 311, CGST_CC_DEFENDER = 312,
    CGST_CC_START = 313, CGST_CC_STOP = 314, CGST_CC_SPRINT = 315,
};

// ---- time scale --------------------------------------------------------------------------------
// sub_823C56C8 -- lay a curve: (scale, rampIn, hold, rampOut). __thiscall on the curve manager.
typedef void (__thiscall* SetTimeScaleFn)(uint32_t mgr, float scale, float rampIn, float hold,
                                          float rampOut);
static const SetTimeScaleFn SetTimeScale = reinterpret_cast<SetTimeScaleFn>(EXE(0x009035F0));
// sub_82382FD0 -- cancel ours.
typedef int (__thiscall* ClearTimeScaleFn)(uint32_t mgr);
static const ClearTimeScaleFn ClearTimeScale = reinterpret_cast<ClearTimeScaleFn>(EXE(0x008D10E0));

// ---- the pack ----------------------------------------------------------------------------------
enum : uint32_t { CHARGE_BASE = 1836 };
enum : uint32_t {
    CA_AttIntro         = 4,   CA_AttIntro_Back  = 40,  CA_AttIntro_Left  = 76,
    CA_AttIntro_Right   = 112, CA_AttIntro_Weak  = 148, CA_AttIntro_BackW = 184,
    CA_AttIntro_LeftW   = 220, CA_AttIntro_RightW= 256,
    // Selected by state[65] ("the action was <50% done"), NOT by a side. Left == early.
    CA_AttRTW_Early     = 292, CA_AttRTW_Late    = 328,
    CA_AttRTW_EarlyW    = 364, CA_AttRTW_LateW   = 400,
    CA_DefIntro         = 436, CA_DefIntro_Weak  = 472, CA_DefRTW = 508,
    CA_AttackerCharge   = 544, CA_DefWaitCharge  = 580,
    // The last two of the 19 DuelActions, used only by the post-clash stun (X360 sub_8272BD60
    // reads their DEFAULT ids at pack+2460 and pack+2496 -- CHARGE_BASE + these + DA_DEFAULT --
    // with no variant selection).
    CA_DefStunned       = 616, CA_DefStunnedToWait = 652,
    // The two per-direction time arrays sub_827EDCB8 reads: pack+2524 (normal) and pack+2548
    // (weak). Each field's FIRST DWORD is the float array's base pointer, indexed by the controller's
    // direction code -- `*(float *)(*(_DWORD *)(pack + 2548) + 4 * dir)`. These are the fields that
    // were written down as "the documented never-consumed QuickStepTime arrays"; they ARE consumed,
    // here, and nowhere else in the charge.
    CA_QuickStepTime    = 688, CA_QuickStepTimeW = 712,
    // The authored fixed float[7], in wire order, at 736..760 -- InputTimerLimitSec,
    // StunnedDurationSec, TriggerClashDistance, MinimumSprintDistance, MinimumSprintSlowdownFactor,
    // MinimumSprintTime, QuickStepDistance (pack offsets 2572..2596 = 0xA0C..0xA24). Read off the
    // real data with scratchpad/duel_dump.py; see the pop2008-dueldata-addon-map memory for the
    // per-enemy table (Big_Defense is the only pack with MinimumSprintDistance 2.0, not 3.0).
    CA_InputTimerLimit  = 736, CA_StunnedDuration = 740,
    CA_TriggerClashDist = 744, CA_MinSprintDist  = 748,
    CA_MinSprintSlow    = 752, CA_MinSprintTime  = 756,
    CA_QuickStepDist    = 760,
    CA_Attacks          = 764,
    // CORRECTED: "QuickStep* and Stunned* are read by NO code on console" was PS3-only and is WRONG
    // for X360. StunnedDurationSec (pack+0xA10) is read by sub_8272BD60, the enter of DuelSubState 25
    // ComplexCharge_Stunned -- the post-clash stun PC is missing. A full-binary scan confirms 0xA10 is
    // read there and nowhere else in the duel code, and that 0xA1C/0xA24 are indeed never read.
};
enum : uint32_t { DA_DEFAULT = 8, DA_VARIANTS = 28, DA_COUNT = 32 };

static const float RATIO_LO  = 0.30f;
static const float RATIO_HI  = 1.00f;
static const float ONE_FRAME = 0.0333333351f;   // flt_82DDDA2C, 1/30

// ---- small helpers -----------------------------------------------------------------------------
inline float PackFloat(uint32_t pack, uint32_t caOff, float dflt) {
    float v; return (pack && RdF32(pack + CHARGE_BASE + caOff, &v)) ? v : dflt;
}

// TriggerClashDistance, used exactly the way console uses it: a DISTANCE, squared at the compare
//     lfs f13, 0xA14(pack) ; fmuls f13, f13, f13 ; fcmpu fightMgr[+0xA9C], f13
// The authored value is 6.25 (MinimumSprintDistance 3.0, so the sprint band is 9.25). The clamp that
// used to live here mistook 6.25 for an already-squared number and turned it into 2.5 -- so the clash
// could only fire once the Prince was inside the King.
inline float TriggerClashDist(uint32_t pack) { return PackFloat(pack, CA_TriggerClashDist, 0.0f); }

// sub_38BF98(target + 180) with its 15/16/17 -> 8 and 13/18 -> 13 remap.
inline bool DirCode(uint32_t entity, uint32_t* out) {
    uint32_t raw;
    if (!RdU32(entity + ENT_GRAPH_CHANNEL + 8, &raw)) return false;
    if (raw == 15 || raw == 16 || raw == 17) raw = 8;
    else if (raw == 13 || raw == 18)         raw = 13;
    *out = raw; return true;
}

// sub_826E9F60 -- a DuelAction field resolves to its default unless a variant matches the target's
// direction code. Element is a POINTER: code at +4, action at +8.
inline uint32_t ResolveAction(uint32_t pack, uint32_t caOff, uint32_t targetEnt) {
    if (!pack) return 0;
    const uint32_t field = pack + CHARGE_BASE + caOff;
    uint32_t action = 0;
    if (!RdU32(field + DA_DEFAULT, &action)) return 0;
    uint32_t code;
    if (!targetEnt || !DirCode(targetEnt, &code)) return action;
    uint32_t arr = 0, packed = 0;
    if (!RdU32(field + DA_VARIANTS, &arr) || !RdU32(field + DA_COUNT, &packed)) return action;
    const uint32_t n = packed & 0x3FFF;
    for (uint32_t i = 0; i < n && i < 4096; ++i) {
        uint32_t elem = 0, ecode = 0, eact = 0;
        if (!RdU32(arr + 4 * i, &elem) || !elem) continue;
        if (!RdU32(elem + 4, &ecode) || ecode != code) continue;
        if (RdU32(elem + DA_DEFAULT, &eact) && eact) return eact;
        break;
    }
    return action;
}

// ---- playing actions ---------------------------------------------------------------------------
//
// CORRECTION, 2026-09-12. The three calls below used to find the ActionComponent by walking the
// entity's component array and matching VT_ACTIONCOMPONENT. Console never does that: it reads the
// component straight off the duellist record. Every single call site is the same shape --
//
//     sub_827FCE98:  sub_822BA750(*(*(a1+12) + 832), action, 0, 0, -1)
//     sub_827FD370:  sub_822BAE68(*(*(a1+16) + 832), 0, 1)
//     sub_827E8AB8:  sub_822BB920(*(*(a1+20) + 832), 0)
//
// -- and +832 is X360's 0x340, i.e. PC's REC_ACTIONCOMP (0x240), which was already proven by
// pointer identity. The vtable walk was a heuristic resting on an unverified constant, and when it
// failed it returned 0 and PlayOn returned SILENTLY -- no action played, no log line. That is
// exactly the "Prince stuck in one place, Mourning King kept strafing" symptom: the charge and
// wait-charge actions were never issued at all.
//
// Also corrected: the third argument is a FLAGS word, not a loop flag. Confirmed from the callee --
// sub_A56790 tests it against 0x4000, 0x2000 and 0x400. Console passes 0 in every charge call site.
// Looping is not a flag here; the console re-issues the action whenever the component reports free
// (the two blocks at the top of sub_827FD638), which is what SprintUpdate does.
inline uint32_t RecActionComp(uint32_t rec) {
    uint32_t comp = 0;
    if (!rec || !RdU32(rec + REC_ACTIONCOMP, &comp)) return 0;
    return comp;
}

// sub_822BA750(component, action, flags, 0, a5)
//
// The charge uses TWO DIFFERENT shapes, and they are not interchangeable. Read straight off the
// console's own call sites:
//
//   the ENTER plays  (sub_827FCE98, sub_827FD370, sub_827EDDB0):
//       sub_822BA750(comp, action, 0, 0, -1)                     flags 0, a5 = -1
//
//   the RE-ISSUE plays at the top of sub_827FD638:
//       li r5, 1 ; li r6, 0 ; mr r7, dword_820141DC
//       sub_822BA750(comp, action, 1, 0, dword_820141DC)         flags 1, a5 = the play context
//
// a5 = -1 is a sentinel; dword_820141DC is X360's counterpart of PC's dword_D8E898, which is what
// PC's own call sites push. Passing the context where console passes -1 (or flags 0 where console
// passes 1) is not a harmless difference: flags reaches sub_A56790, which tests it, and a5 goes on
// down into sub_A558B0.
// sub_A22A50(bank, uid) -- the UID -> action-object lookup sub_A56F50 performs before it plays.
// This is the ONE step in the whole chain that fails silently: sub_A56F50 caches the component's
// action bank at comp+84, calls this, and if it comes back 0 it simply returns. No action, no error,
// no observable difference from a successful play. So resolve the UID ourselves first and say so.
typedef uint32_t (__thiscall* ResolveUidFn)(uint32_t bank, uint32_t uid);
static const ResolveUidFn ResolveUid = reinterpret_cast<ResolveUidFn>(EXE(0x00A22A50));

// The action bank sub_A56F50 looks the UID up in: `*(this + 21)`, i.e. component + 84, filled from
// the weak handle at component + 24 the first time it is needed.
inline uint32_t ActionBank(uint32_t comp) {
    uint32_t bank = 0;
    if (!comp || !RdU32(comp + 84, &bank) || bank) return bank;
    uint32_t h = 0, fl = 0;                       // not cached yet -- do what sub_A56F50 does
    if (!RdU32(comp + 24, &h) || !h) return 0;
    if (!RdU32(h + 8, &fl) || !(fl & 0x10000000)) return 0;
    RdU32(h, &bank);
    return bank;
}

// sub_534F20(uid) -- the object registry lookup. Signature verified from the callee: __stdcall,
// one argument. DO NOT CALL IT FROM THE TICK.
//
// It froze and crashed the game the one time it was called from inside StartEnter(). Its body is
//     sub_ACDB70(&unk_F3762C); ... sub_6EAB00(uid) ... sub_ACDB80(&unk_F3762C);
// i.e. the lookup is wrapped in the registry's lock pair -- the same pair sub_6A9470 uses. Nothing
// on the console charge path touches the object registry, so reaching into it from a tick hook is
// our own invention and it is not safe here. Left declared, and deliberately unused, so the address
// is not lost and nobody re-adds the call by accident.
typedef uint32_t (__stdcall* RegistryFindFn)(uint32_t uid);
static const RegistryFindFn RegistryFind_DoNotCallFromTick =
    reinterpret_cast<RegistryFindFn>(EXE(0x00534F20));

// The action bank's two lists, exactly as sub_A22A50 walks them:
//
//     list A: data at bank+44, packed count at bank+48. Elements are DIRECT pointers.
//     list B: data at bank+16, packed count at bank+20. Elements are WEAK HANDLES (**elem).
//
// Each element is an object carrying a SORTED (uid, object) table -- base at +24, packed count at
// +28, 8 bytes per entry -- which is what an ActionBlock is. sub_A22A50 binary-searches each table
// in turn for the action uid. So "register the DLC's extra ActionBlock" means getting its pointer
// into one of these two lists.
enum : uint32_t {
    BANK_LISTA = 44, BANK_LISTA_N = 48,
    BANK_LISTB = 16, BANK_LISTB_N = 20,
    BLOCK_TABLE = 24, BLOCK_TABLE_N = 28,
};

inline uint32_t TryResolveUid(uint32_t comp, uint32_t uid) {
    const uint32_t bank = ActionBank(comp);
    if (!bank || !uid) return 0;
    __try { return ResolveUid(bank, uid); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

inline bool PlayOnRecEx(uint32_t rec, uint32_t action, uint32_t flags, uint32_t a5) {
    const uint32_t comp = RecActionComp(rec);
    if (!comp || !action) return false;
    __try { PlayActionRaw(comp, action, flags, 0, reinterpret_cast<void*>(a5)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}

// sub_A56790 -- the second half of sub_A56F50: play an ALREADY-RESOLVED action object.
//
// Verified from sub_A56F50's disassembly rather than IDA's rendering, because the receiver is the
// exact thing that has gone wrong in this port before:
//
//     a56f84  mov ecx, [esi+54h]     ; ecx = the bank (comp + 84)
//     a56f90  call sub_A22A50        ; __thiscall(bank, uid) -> eax = the action object
//     a56f97  jz  short done         ; a miss returns SILENTLY -- this is the whole bug
//     a56fad  push eax               ; the object is the FIRST stack argument
//     a56fae  mov ecx, esi           ; this = the component, not the bank
//     a56fb0  call sub_A56790
//
// and the four remaining pushes are sub_A56F50's arg_4/arg_8/arg_C/arg_10 in order. Since
// sub_A57150(comp, uid, flags, a4, a5) tails into sub_A56F50(comp, uid, flags, a4, a5, 0), the
// mapping from console's sub_822BA750(comp, uid, flags, a4, a5) is exactly:
//
//     sub_A56790(comp, actionObject, flags, a4, a5, 0)
typedef void (__thiscall* PlayResolvedFn)(uint32_t comp, uint32_t actionObj,
                                         uint32_t flags, uint32_t a4, uint32_t a5, uint32_t a6);
static const PlayResolvedFn PlayResolvedRaw = reinterpret_cast<PlayResolvedFn>(EXE(0x00A56790));

// One ActionBlock's own (uid -> action) lookup, the same search sub_A22A50 does per block: an
// ascending-sorted array of 8-byte [uid][object] pairs, base at +24, packed count at +28. The
// engine uses sub_4F8E30 (a lower_bound); this is the same binary search, done on our side so no
// engine call is needed.
inline uint32_t ResolveInBlock(uint32_t block, uint32_t uid) {
    if (!block || !uid) return 0;
    uint32_t tbl = 0, tpk = 0;
    if (!RdU32(block + BLOCK_TABLE, &tbl) || !tbl) return 0;
    if (!RdU32(block + BLOCK_TABLE_N, &tpk)) return 0;
    const uint32_t n = tpk & 0x3FFF;
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        uint32_t u = 0;
        if (!RdU32(tbl + 8 * mid, &u)) return 0;
        if (u < uid) lo = mid + 1; else hi = mid;
    }
    uint32_t u = 0, obj = 0;
    if (lo < n && RdU32(tbl + 8 * lo, &u) && u == uid && RdU32(tbl + 8 * lo + 4, &obj))
        return obj;
    return 0;
}

inline bool PlayResolvedOnRec(uint32_t rec, uint32_t actionObj, uint32_t flags, uint32_t a5) {
    const uint32_t comp = RecActionComp(rec);
    if (!comp || !actionObj) return false;
    __try { PlayResolvedRaw(comp, actionObj, flags, 0, a5, 0); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}

// The enter shape: flags 0, a5 = -1.
inline bool PlayOnRec(uint32_t rec, uint32_t action) {
    return PlayOnRecEx(rec, action, 0, 0xFFFFFFFFu);
}

// The re-issue shape: flags 1, a5 = -1 (0xFFFFFFFFu), matching X360 sub_827FD638.
inline bool ReIssueOnRec(uint32_t rec, uint32_t action) {
    return PlayOnRecEx(rec, action, 1, 0xFFFFFFFFu);
}

// sub_822BB920(component, 0) -- PC sub_A57EC0. The engine's answer, unmodified.
//
// RETIRED 2026-09-13: QueryActiveTrack() and the `progress >= 0.85 means free` rule on top of it.
// Neither has a console counterpart. It reported progress 0% for the whole sprint, so
// sub_827E8AB8's `progress >= 0.5 || componentFree` could never pass once the mash window lapsed --
// the Prince kept sprinting after the player stopped mashing. (The earlier builds that dropped the
// charge correctly -- "window lapsed after 25 mashes ... ReturnToWait complete after 437ms" -- read
// these functions directly.)
inline float ActionProgressRec(uint32_t rec) {
    const uint32_t comp = RecActionComp(rec);
    if (!comp) return 0.0f;
    float p = 0.0f;
    __try { p = ActionProgressRaw(comp, 0); }
    __except (EXCEPTION_EXECUTE_HANDLER) { p = 0.0f; }
    return p;
}

// sub_822BB368(component, 0) -- PC sub_A57A80: elapsed seconds of the action currently playing.
inline float ActionElapsedRec(uint32_t rec) {
    const uint32_t comp = RecActionComp(rec);
    if (!comp) return 0.0f;
    float el = 0.0f;
    __try { el = ActionElapsedRaw(comp, 0); }
    __except (EXCEPTION_EXECUTE_HANDLER) { el = 0.0f; }
    return el;
}

// sub_822BAE68(component, 0, 1) -- PC sub_A576F0(comp, 0, 1). Returns 1 (FREE) when there is no
// current action, else sub_9F02F0(track, 1) -- verified against X360 sub_8223A1F8.
inline bool ComponentFreeRec(uint32_t rec) {
    const uint32_t comp = RecActionComp(rec);
    if (!comp) return true;
    __try {
        return ComponentFreeRaw(comp, 0, 1) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}

// sub_82635088(graphMgr, entity + 196, a, b, c)
inline bool Graph(uint32_t ent, int a, int b, int c) {
    if (!ent) return false;
    uint32_t mgr = 0;
    if (!RdU32(ADDR_GRAPH_MGR, &mgr) || !mgr) return false;
    __try {
        SetGraphState(mgr, ent + ENT_GRAPH_CHANNEL, a, b, c);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// A vtable call on the controller that returns a bool/int, no arguments.
// A vtable call on the controller, no arguments. The resolved pointer is checked against the exe's
// own code range before it is called: a wrong slot number reads a neighbouring vtable entry, or
// data past the end of the table, and calling that is an instant access violation with no useful
// diagnosis. This is a guard on OUR arithmetic, not a change to engine behaviour.
static const uint32_t EXE_TEXT_LO = 0x00401000, EXE_TEXT_HI = 0x00D24000;
inline uint32_t CtrlCall(uint32_t rec, uint32_t slotByteOff, bool* ok = nullptr) {
    if (ok) *ok = false;
    uint32_t ctrl = 0, vt = 0, fn = 0;
    if (!RdU32(rec + REC_CONTROLLER, &ctrl) || !ctrl) return 0;
    if (!RdU32(ctrl, &vt) || !vt) return 0;
    if (!RdU32(vt + slotByteOff, &fn) || !fn) return 0;
    if (fn < EXE_TEXT_LO || fn >= EXE_TEXT_HI) return 0;      // not a function in the exe
    __try {
        const uint32_t r = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(fn)(ctrl);
        if (ok) *ok = true;
        return r;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// Bool-returning controller virtuals return in AL only; the upper bytes of EAX are whatever the
// callee left there. Console reads them as `unsigned __int8`, so must we.
inline bool CtrlBool(uint32_t rec, uint32_t slotByteOff, bool* ok = nullptr) {
    return static_cast<uint8_t>(CtrlCall(rec, slotByteOff, ok)) != 0;
}
inline bool HasController(uint32_t rec) {
    uint32_t ctrl = 0;
    return rec && RdU32(rec + REC_CONTROLLER, &ctrl) && ctrl;
}
// One-argument controller virtual, same guard as CtrlCall.
inline uint32_t CtrlCall1(uint32_t rec, uint32_t slotByteOff, uint32_t arg, bool* ok = nullptr) {
    if (ok) *ok = false;
    uint32_t ctrl = 0, vt = 0, fn = 0;
    if (!RdU32(rec + REC_CONTROLLER, &ctrl) || !ctrl) return 0;
    if (!RdU32(ctrl, &vt) || !vt) return 0;
    if (!RdU32(vt + slotByteOff, &fn) || !fn) return 0;
    if (fn < EXE_TEXT_LO || fn >= EXE_TEXT_HI) return 0;
    __try {
        const uint32_t r = reinterpret_cast<uint32_t (__thiscall*)(uint32_t, uint32_t)>(fn)(ctrl, arg);
        if (ok) *ok = true;
        return r;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// ---- controller slots used by the charge's MOVE HOOKS and by the clash ------------------------
//
// The ComplexCharge is a duel move (base-class vtable X360 0x820456CC <-> PC 0x00D5478C). Its four
// hook slots call these controller virtuals on both duellists:
//
//     X360 sub_827E3B88  accept   ctrl->vt[+136](16)   both must say yes
//     X360 sub_827E3C28  begin    ctrl->vt[+140]()     attacker, defender
//     X360 sub_827E3CA0  done     state[8] && ctrl->vt[+144]() on both (a null controller counts as yes)
//     X360 sub_827E3D58  end      ctrl->vt[+148]()     record B, then record A
//
// The offsets are IDENTICAL on PC -- measured, not assumed: PC's generic hooks sub_7CDB20 /
// sub_7CDC30 / sub_7CDD20 / sub_7CDE30 (twins of X360 sub_826CF1D0 / F378 / F4E0 / F680, same
// vtable slots 4..7 of the same base) call +0x88 / +0x8C / +0x90 / +0x94 on record+0x244, and even
// read the same `this+8` done flag. Slots 34..37 sit in the delta-0 region of the table above.
//
// CTRL_NOTIFY (slot 0) is pinned by X360 sub_825F9C20 <-> PC sub_693D00: both do
// `record->controller->vt[0](ctrl, 1)` at the same point, record B at +0x244 on PC.
enum : uint32_t {
    CTRL_NOTIFY       = 0,     // vt[0](ctrl, n) -- the clash passes 2
    CTRL_MOVE_ACCEPT  = 136,
    CTRL_MOVE_BEGIN   = 140,
    CTRL_MOVE_READY   = 144,
    CTRL_MOVE_END     = 148,
};

// ---- Elika, the third participant ---------------------------------------------------------------
// X360 sub_826CE0E8(fightMgr) <-> PC sub_7CCF40 (__thiscall): `mgr+52 != 1 && byte(mgr+2687 | PC +1882)
// && handle(mgr+1824 | PC +1280) resolved ? *handle : 0`. Same function, PC's fight manager offsets.
typedef uint32_t (__thiscall* GetElikaFn)(uint32_t mgr);
static const GetElikaFn GetElikaRaw = reinterpret_cast<GetElikaFn>(EXE(0x007CCF40));
// X360 sub_826CD778(mgr, elika, flag) <-> PC sub_7CC970 (__stdcall, retn 8) -- PC dropped the unused
// manager argument. Body: sub_821C12E8/sub_86A870(elika, flag); c = sub_821C12D8/sub_86A820(elika);
// if (c && c->vt[+256]()) sub_82762010/sub_72ED40(that, flag). PC callers do
// `push flag; mov ecx, dword_F38130; call sub_7CCF40; push eax; call sub_7CC970`.
typedef void (__stdcall* ElikaSetFn)(uint32_t elika, int flag);
static const ElikaSetFn ElikaSetRaw = reinterpret_cast<ElikaSetFn>(EXE(0x007CC970));

inline uint32_t GetElika(uint32_t mgr) {
    if (!mgr) return 0;
    __try { return GetElikaRaw(mgr); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// ---- the graph channel's context node (the mash output) -----------------------------------------
// X360 sub_825F58A8(graphMgr, entity+196) <-> PC sub_691540(entity+196) (__stdcall, retn 4; PC dropped
// the manager): *chan == 1 -> 0, *chan == 2 -> by kind (1 -> 1, 7..18 -> 2), else 3.
// X360 sub_82611E98(graphMgr, index) <-> PC sub_6A2E50 (__thiscall, retn 4): index < 3 ?
// (*(graphMgr+264))[index] : 0.
// sub_827FD638 writes node+20 = 1 on an in-window press and 0 otherwise, for record A's entity.
typedef uint32_t (__stdcall*  GraphChannelIndexFn)(uint32_t channel);
typedef uint32_t (__thiscall* GraphChannelNodeFn)(uint32_t graphMgr, uint32_t index);
static const GraphChannelIndexFn GraphChannelIndex = reinterpret_cast<GraphChannelIndexFn>(EXE(0x00691540));
static const GraphChannelNodeFn  GraphChannelNode  = reinterpret_cast<GraphChannelNodeFn>(EXE(0x006A2E50));
enum : uint32_t { GRAPH_NODE_MASH = 20 };

// ---- the fight manager's MOVE slots ---------------------------------------------------------------
//
// A duel move only ever lives in two fight-manager fields. Verified on PC from every reader/writer:
//
//   StartMove   PC sub_7DE130 / X360 sub_826EA478(mgr, type):
//                   obj = factory(type); if (obj->vt[1](obj, mgr)) { mgr[PENDING] = obj; mgr[PENDING_TYPE] = type; }
//   fight-manager HSM (PC builder sub_82EC80):
//       cond  sub_7C8950   pending && pending->vt[4]()               (accept)
//       act   sub_7C89B0   pending->vt[5]()                          (begin)
//       enter sub_7F4B00   running = pending; pending = 0; h = running->vt[2](); if (h) attach h
//       cond  sub_7C89C0   running->vt[6]()                          (done)
//       act   sub_7E8500   DuelEvent 70 -> duellist A, duellist B, Elika
//       exit  sub_7FAC40   running->vt[7]();  sub_7FABA0: detach, running->vt[0](0), allocator free, running = 0
//
//   While RUNNING is non-null the duels release DuelEventType_WaitForDuelNodeStart (36):
//       PC sub_7FF080   `if (fightMgr[+1908]) duel[+0x629] = 0`      (player duel)
//       NPC update      `if (*(this+0xB44)+0x774) this[+0x90C] = 0`  (AI)
//   Without a running move, event 36 parks both fighters for good -- the "can't move after a charge"
//   and "the King never answers the clash" symptoms.
//
// Type 16 is the ComplexCharge on X360 (factory sub_826DC438 case 16 -> sub_828197D0, vtable
// 0x8205E640); PC's factory sub_7D5980 only knows 1, 2 and 4.
enum : uint32_t {
    FM_RUNNING_MOVE = 1908, FM_PENDING_MOVE = 1912, FM_RUNNING_TYPE = 1916, FM_PENDING_TYPE = 1920,
};
enum : uint32_t { MOVE_TYPE_COMPLEX_CHARGE = 16 };
static const uint32_t ADDR_MOVE_BASE_VT = EXE(0x00D5478C);   // PC move base class (X360 0x820456CC)

// The factory's allocation, byte for byte (sub_7D5980 case 4):
//     pool = sub_522AC0(size, align, dword_F37420)                    __cdecl
//     obj  = (**dword_F95598)->vt[4](self, 2, size, pool, 0, 0, 0, 0, 0)   __thiscall
// The engine frees it itself in sub_7FABA0 through the same allocator, so it must come from here.
typedef uint32_t (__cdecl*    PoolForSizeFn)(uint32_t size, uint32_t align, uint32_t pool);
typedef uint32_t (__thiscall* EngineAllocFn)(uint32_t self, int kind, uint32_t size, uint32_t pool,
                                             int, int, int, int, int);
static const PoolForSizeFn PoolForSize = reinterpret_cast<PoolForSizeFn>(EXE(0x00522AC0));
static const uint32_t ADDR_ALLOCATOR = EXE(0x00F95598), ADDR_ALLOC_POOL = EXE(0x00F37420);

inline uint32_t EngineAllocMove(uint32_t size) {
    uint32_t pp = 0, self = 0, vt = 0, fn = 0, poolArg = 0;
    if (!RdU32(ADDR_ALLOCATOR, &pp) || !pp || !RdU32(pp, &self) || !self) return 0;
    if (!RdU32(self, &vt) || !vt || !RdU32(vt + 4, &fn) || !fn) return 0;
    RdU32(ADDR_ALLOC_POOL, &poolArg);
    __try {
        const uint32_t pool = PoolForSize(size, 4, poolArg);
        return reinterpret_cast<EngineAllocFn>(fn)(self, 2, size, pool, 0, 0, 0, 0, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// ---- the console charge TRIGGER (player side) ---------------------------------------------------
//
// X360 sub_827C1968 (the player's duel-input update), on a jump press:
//     v24 = record(opponent, 1)->selector;  v21 = sub_826CECE8(mgr, player)  (= opponent selector->vt[24]())
//     v16 = jump && ((v24 && v24[+8] <= 1) || (v21 && v21[+94]))
//     v17 = ((v24 && v24[+8] == 1) || (v21 && v21[+94])) && record(opponent,0)->controller->vt[+272]()
//     if (v16) { if (ctrl->vt[+424]())  -> vault (vt[+428], vt[+8]) and stop
//                else if (!v17 && ctrl->vt[+436]() /*slot 109*/ && path clear) -> ctrl->vt[+440]() /*slot 110*/ }
// X360 slot 109 sub_826DDF20 (a1 = the duel's controller sub-object):
//     a1[+16] && !vt[+404]() && fightMgr pending move == 0 && pending type == 0
//     && (vt[+224]() || !vt[+228]() || !vt[+260]())
//     if (!entity channel is {1,0,0}) return 1
//     dir = vt[+520](); if (dir) return 0
//     return vt[+260]() && elapsed(action) < pack.QuickStepTime[dir] && pairDist^2 > (*(a1[+12]) + 268)^2
//
// PC controller offsets, measured by comparing the two vtables slot by slot (both are one-line
// sub-state tests `this[+0x24/+0x28] == N`, identical constants): X360 +224 (state 6) -> PC +220,
// +228 (state 7) -> +224, +260 (state 16, JumpStep) -> +256, +272 -> +264 (X360 slot 66, state 25,
// has no PC twin). +424 -> +408 and +404 -> +396, +520 -> +484 are in the table above.
enum : uint32_t {
    CTRL_VAULT_AVAILABLE = 408,   // X360 +424
    CTRL_SUBSTATE_6      = 220,   // X360 +224
    CTRL_SUBSTATE_7      = 224,   // X360 +228
    CTRL_SUBSTATE_JUMPSTEP = 256, // X360 +260  (sub-state 16)
    CTRL_OPPONENT_BUSY   = 264,   // X360 +272
    PACK_CHARGE_MIN_DIST = 268,   // *(controller+12) + 268 -- DuelPack field, same offset on both builds
    SEL_STATE            = 8,     // selector +8
    ATTACK_FLAG94        = 94,    // selector->vt[24]() result +94
};

// X360 sub_826CDD08(mgr, ent) <-> PC sub_7CCD40 (__thiscall): the entity's opponent.
typedef uint32_t (__thiscall* OpponentOfFn)(uint32_t mgr, uint32_t ent);
static const OpponentOfFn OpponentOf = reinterpret_cast<OpponentOfFn>(EXE(0x007CCD40));
// X360 sub_826CECE8(mgr, ent) <-> PC sub_7CD8C0 (__thiscall): record(opponent,0)->selector->vt[24]().
typedef uint32_t (__thiscall* OpponentAttackFn)(uint32_t mgr, uint32_t ent);
static const OpponentAttackFn OpponentAttack = reinterpret_cast<OpponentAttackFn>(EXE(0x007CD8C0));
// X360 sub_82181958(channel, key) <-> PC sub_840A00 (__thiscall, retn 4). sub_813550 calls it as
// (entity + 0xC4, &{1,0,0}) exactly where X360 sub_8272D458 calls sub_82181958(entity + 196, {1,0,0}).
typedef bool (__thiscall* ChannelIsFn)(uint32_t channel, const int32_t* key);
static const ChannelIsFn ChannelIs = reinterpret_cast<ChannelIsFn>(EXE(0x00840A00));

// The path check, exactly as PC sub_81E7C0 calls it (twin of X360 sub_82739E20 / the player's
// sub_827C1968 call of sub_826EAB00):
//     dir = pos(target) - pos(self)
//     if (!sub_40DD10(&dir, 0.0005))  hit = sub_7E8680(fightMgr, *(self+116), pos(self), &dir,
//                                                       |dir|, sub_7D54D0(self), &buf, 14)
// with buf built by sub_613CE0 and destroyed by sub_60E020.
typedef const float* (__thiscall* EntityPosPtrFn)(uint32_t ent, float* out16);       // sub_41C6F0
typedef float (__thiscall* VecLengthFn)(const float* v);                            // sub_4188A0
typedef bool  (__cdecl*    VecNearZeroFn)(const float* v, float eps);               // sub_40DD10
typedef float (__stdcall*  DuelRadiusFn)(uint32_t ent);                              // sub_7D54D0
typedef bool  (__thiscall* PathHitFn)(uint32_t mgr, uint32_t ent116, const float* pos, const float* dir,
                                      float len, float radius, void* buf, int flags); // sub_7E8680, retn 1Ch
typedef void* (__thiscall* PathBufFn)(void* buf);                                    // sub_613CE0 / sub_60E020
static const EntityPosPtrFn EntityPosPtr = reinterpret_cast<EntityPosPtrFn>(EXE(0x0041C6F0));
static const VecLengthFn    VecLength    = reinterpret_cast<VecLengthFn>(EXE(0x004188A0));
static const VecNearZeroFn  VecNearZero  = reinterpret_cast<VecNearZeroFn>(EXE(0x0040DD10));
static const DuelRadiusFn   DuelRadius   = reinterpret_cast<DuelRadiusFn>(EXE(0x007D54D0));
static const PathHitFn      PathHit      = reinterpret_cast<PathHitFn>(EXE(0x007E8680));
static const PathBufFn      PathBufCtor  = reinterpret_cast<PathBufFn>(EXE(0x00613CE0));
static const PathBufFn      PathBufDtor  = reinterpret_cast<PathBufFn>(EXE(0x0060E020));

}  // namespace eng
