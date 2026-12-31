// =================================================================================================
// shapeshift.dll -- the DLC ShapeShift duel move (X360 move type 32): Big_Defense -> Hunter.
// Ported from the Xbox 360 build.
//
// GROUND RULES (same as chargeclash): nothing goes in that is not traceable to a console function;
// every call site names the X360 function it mirrors; deviations live in the Deviations block.
//
// -------------------------------------------------------------------------------------------
// THE CHAIN ON CONSOLE
//
//   1. Struggle QTE complete, X360 sub_825F9E40 <-> PC sub_68FBA0. The DLC build prepends:
//          if (FM[2980] IsShapeShifter && st+12 == st+20 && st+44 >= 1.0 && st+112 == 2
//              && subtype(duellist B) == 9)
//          { st->vt[48](0); st->vt[52](); st+8 = 1; st+108 = 1;
//            (*(st+16))->controller->vt[452]();   FM[2985] = 1; }
//   2. Struggle end, X360 sub_82635B30 <-> PC sub_6BC6D0: in that same case the two DuelEvents
//      that finish the loser (the push off the ledge) are not sent.
//   3. Controller slot 113, X360 sub_8272B280 (a DLC-only slot): duel sub-state := 26
//      (DuelSubState_ShapeShift), StartMove(fightMgr, 32).
//   4. Move type 32 (factory sub_826DC438 -> ctor sub_828146F0, vtable 0x8205E598):
//          slot 1 Init sub_827E61A8   slot 4 accept sub_827E2FE0   slot 5 begin sub_827E30D8
//          slot 6 done sub_827E3190   slot 7 end    sub_827E3288   slot 3 HSM   sub_82803488
//      HSM:
//          ROOT     enter sub_827E63E8   exit sub_827E64F8
//          START    enter sub_827E65F8                              -- cond sub_827E3338 -->
//          UNLOAD   enter sub_827F4388   exit sub_827F45F0   update sub_827E67A0
//                                                                   -- cond sub_827E3350 -->
//          FINISH   enter sub_827E68C8   exit sub_827E6A70   update sub_827E3E30
//      UNLOAD's update calls sub_82731950 -- the arena respawn that brings the Hunter in.
//   5. Fight-manager enemy handler, X360 sub_82730DC0 <-> PC sub_816A40: also accepts state 4
//      while IsShapeShifter (and state 0), and only promotes 1 -> 3.
//   6. Fight-manager trigger start, X360 sub_82730F88 <-> PC sub_816B30: sets FM[2978] =
//      "this arena's world has a DLCWorldComponent". The move's Init refuses without it.
// =================================================================================================
#include <windows.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "host_api.h"
#include "../chargeclash/engine.h"

using namespace eng;

static const ShapeShiftHost* g_host = nullptr;

// Every line also goes to shapeshift_trace.txt, flushed and closed per line: the host log flushes on
// a 250 ms timer, and the two crashes of 2026-09-13 both swallowed the last lines before the fault.
static void Log(const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (g_host && g_host->LogV) {
        struct Fwd { static void Call(const ShapeShiftHost* h, const char* f, ...) {
            va_list a; va_start(a, f); h->LogV(f, a); va_end(a); } };
        Fwd::Call(g_host, "%s", buf);
    }
    if (!g_host || !g_host->CfgHas || !g_host->CfgHas("DLC_LOG")) return;
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    char* sl = strrchr(path, '\\');
    if (sl) strcpy_s(sl + 1, MAX_PATH - (sl + 1 - path), "shapeshift_trace.txt");
    FILE* f = nullptr;
    if (fopen_s(&f, path, "a") == 0 && f) {
        fprintf(f, "%llu %s\n", GetTickCount64(), buf);
        fflush(f);
        fclose(f);
    }
}

// DIAGNOSTIC: the exe return addresses on the current stack (call-validated), innermost first.
#include <intrin.h>
static void StackTrace(const char* tag) {
    const uint32_t esp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()));
    char line[512];
    int len = 0, found = 0;
    for (uint32_t a = esp; a < esp + 0x1800 && found < 20; a += 4) {
        uint32_t v = 0;
        if (IsBadReadPtr(reinterpret_cast<void*>(a), 4)) break;
        v = *reinterpret_cast<uint32_t*>(a);
        if (v < 0x00401006u || v >= 0x00D24000u || IsBadReadPtr(reinterpret_cast<void*>(v - 6), 6)) continue;
        const uint8_t* p = reinterpret_cast<uint8_t*>(v);
        const bool call = p[-5] == 0xE8 || (p[-6] == 0xFF && p[-5] == 0x15) ||
                          (p[-2] == 0xFF && (p[-1] & 0xF8) == 0xD0) || (p[-3] == 0xFF && (p[-2] & 0xF8) == 0x50) ||
                          (p[-6] == 0xFF && (p[-5] & 0xF8) == 0x90);
        if (!call) continue;
        len += _snprintf_s(line + len, sizeof(line) - len, _TRUNCATE, " %06x", v);
        ++found;
    }
    line[len] = 0;
    Log("[ss] STACK %s:%s", tag, line);
}

// =============================================================================================
// DEVIATIONS -- the only place behaviour is allowed to differ from console.
// =============================================================================================
//
// [S1] THE ENTRY POINT AND THE MOVE OBJECT.  Structural.
//      Slot 113 is one of the five controller slots PC's duel does not have, and PC's move factory
//      (sub_7D5980) knows only 1, 2 and 4. So the struggle hook runs slot 113's body itself, and the
//      move is our own object registered in the fight manager's pending slot exactly as
//      sub_7DE130 would (Init first, then pending = obj, type = 32). The HSM is ticked from slot 6,
//      inside the fight manager's update, as chargeclash [D1] does.
//
// [S2] SLOT 113's TWO SIDE WRITES.
//      * sub_8271D800(FM+2748, duel+156, 26) <-> PC sub_808560(FM+1932, duel+148, 26) is NOT called:
//        it maps the sub-state through PC's DuelSubState enum (sub_4EACA0), which has 25 entries and
//        no 26, and indexes a table with the result.
//      * `controller+20 = 1` IS written: it is duel+124, the duel's done flag, PC duel+120 (pinned by
//        the Death enter pair). An earlier build skipped it and the fight ended on release.
//
// [S3] RECORD +862 (X360 0x35E) HAS NO PC FIELD.  PC's record reset sub_7CBE60 drops exactly that
//      byte. It is NOT dead: it is the DLC's "record B is being replaced" flag (fightMgr +1806), set by
//      the release and read by the fight-state exit test and update. Kept in g_replacingB, and the two
//      readers are ported as hooks 7 and 8.
//
// [S4] DuelEvent 72 (RequestClash) IS CONSOLE-ONLY.  PC's DuelEventType table stops at 70. UNLOAD's
//      exit sends it when the new enemy is not sub-type 9; logged and skipped.
//
// [S5] FM+2978.  X360 sub_82730F88 answers "does this arena's world carry a DLCWorldComponent" with
//      sub_8247A870(sub_82468330(arena), 0xB98B6142). The host answers "has a DLCWorldComponent been
//      loaded", which is the same question for every arena the DLC can put a shapeshifter in.
//
// [S6] THE DLC ACTION BLOCK.  As chargeclash [D4]: an action the bank misses is resolved in the
//      addon's own ActionBlock and played through sub_A56790.
//
// [S7] SAFETY NETS.  Never fire on a healthy move; each logs loudly.
//      * a phase with no progress for 30 s makes slot 6 report done;
//      * state+8 set but a controller still not ready after 15 s does the same;
//      * a move the fight manager never accepts is withdrawn from the pending slot after 5 s.
//
// [S8] sub_826CCA50's sub-type 8 test asks sub_826C7C68(mgr, 1), whose PC key has not been mapped.
//      PC's own arena pick (sub_7194C0) accepts sub-type 8 unconditionally; that is used.
//
// [S9] NOT PORTED YET, all gated on FM bytes: the other IsShapeShifter readers (sub_826F1D68,
//      sub_8261C858, sub_82675368; sub_826E5550 + sub_82742D28 = the revert, ported), sub_826ED480's FM[2978]&&FM[2985]
//      positioning gate, and the StruggleWithoutElika / ElikaDoesNotActivateWeakState /
//      InvulnerableEnemy consumers (all three flags are 0 in the shipped DLC_03 data).

// =============================================================================================
// The fight manager's DLC bytes (host-owned, see host_api.h).
// =============================================================================================
enum : int {
    FMB_DLC_WORLD        = 0,   // +2978
    FMB_SPAWN_ENEMY      = 1,   // +2979
    FMB_IS_SHAPESHIFTER  = 2,   // +2980
    FMB_START_WITH_CLASH = 3,   // +2981
    FMB_STRUGGLE_NO_ELIKA= 4,   // +2982
    FMB_ELIKA_NO_WEAK    = 5,   // +2983
    FMB_INVULNERABLE     = 6,   // +2984
    FMB_SHIFT_PENDING    = 7,   // +2985
};
static uint8_t FmByte(int i) { return (g_host && g_host->fmDlcBytes) ? g_host->fmDlcBytes[i] : 0; }
static void SetFmByte(int i, uint8_t v) { if (g_host && g_host->fmDlcBytes) g_host->fmDlcBytes[i] = v; }

// =============================================================================================
// PC twins used here and not already in engine.h.
// =============================================================================================
typedef uint32_t (__thiscall* Th0)(uint32_t);
typedef uint32_t (__thiscall* Th1)(uint32_t, uint32_t);
typedef uint32_t (__thiscall* Th2)(uint32_t, uint32_t, uint32_t);

static uint32_t Call0(uint32_t fn, uint32_t self) {
    __try { return reinterpret_cast<Th0>(fn)(self); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[ss] call %08x(this=%08x) FAULTED %08X", fn, self, GetExceptionCode()); return 0;
    }
}
static uint32_t Call1(uint32_t fn, uint32_t self, uint32_t a) {
    __try { return reinterpret_cast<Th1>(fn)(self, a); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[ss] call %08x(this=%08x, %08x) FAULTED %08X", fn, self, a, GetExceptionCode()); return 0;
    }
}
static uint32_t Call2(uint32_t fn, uint32_t self, uint32_t a, uint32_t b) {
    __try { return reinterpret_cast<Th2>(fn)(self, a, b); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[ss] call %08x(this=%08x, %08x, %08x) FAULTED %08X", fn, self, a, b, GetExceptionCode());
        return 0;
    }
}


static const uint32_t PC_ARENA_CURRENT     = EXE(0x007195A0);   // X360 sub_827034E8   arena -> &arena[+60] (current spawner ref)
static const uint32_t PC_SPAWNER_CAST      = EXE(0x006FDE70);   // X360 sub_821B24D8(obj, sub_825F40C8())
static const uint32_t PC_SPAWNER_RELEASE   = EXE(0x00940D90);   // X360 sub_824ACA48
static const uint32_t PC_SPAWNER_SPAWN     = EXE(0x00912060);   // X360 sub_8246A708
static const uint32_t PC_FM_PARTICIPANTS   = EXE(0x007F4A70);   // X360 sub_827043E8   (fm, arena, fm+672), retn 8
static const uint32_t PC_FM_RESET          = EXE(0x00816450);   // X360 sub_82730790
static const uint32_t PC_ENT_HOLDER        = EXE(0x0086A820);   // X360 sub_821C12D8
static const uint32_t PC_HOLDER_COMP       = EXE(0x008499D0);   // X360 sub_821901D8   (holder, id), retn 4
static const uint32_t PC_CFG_OF            = EXE(0x005A05C0);   // X360 sub_825338D0   __cdecl
static const uint32_t PC_KEY_OF            = EXE(0x0053F7C0);   // X360 sub_829DA1E8
static const uint32_t PC_CAST              = EXE(0x0085F790);   // X360 sub_821B24D8   (obj, typeDesc), retn 4
static const uint32_t PC_SPAWNER_TYPE      = EXE(0x0068FFF0);   // X360 sub_825F40C8
static const uint32_t PC_ARENA_TYPE        = EXE(0x006FDCF0);   // X360 off_82D78EEC
static const uint32_t PC_ARENA_ACTIVE      = EXE(0x008448D0);   // X360 sub_82187B10
static const uint32_t PC_SUBTYPE_OF        = EXE(0x00C861D0);   // X360 sub_82351A90
static const uint32_t PC_RECORD_RESET      = EXE(0x007CBE60);   // X360 sub_826CCB38 (full); sub_826CCBB0 = this minus +603..605
static const uint32_t PC_REF_EMPTY         = EXE(0x00513B60);   // X360 sub_82A0B100   (E483B0, 0, 0), retn 8
static const uint32_t PC_REF_ASSIGN        = EXE(0x005CE260);   // X360 sub_827F8BD0   (slot, &ref), retn 4
static const uint32_t PC_REF_RELEASE       = EXE(0x00745430);   // X360 sub_824F4EA0
static const uint32_t PC_RESOLVE_ACTION    = EXE(0x007DDDC0);   // X360 sub_826E9F60   (field, target), retn 4
static const uint32_t PC_ELIKA_EXCLUDED    = EXE(0x007CD2C0);   // X360 sub_826CE468   (fm, ent, n), retn 8
static const uint32_t PC_SET_POS           = EXE(0x00591590);   // X360 sub_8229AEC8   (ent, &v), retn 4
static const uint32_t PC_SET_BASIS         = EXE(0x00A382F0);   // X360 sub_822954E0   (ent, &axis, &up), retn 8
static const uint32_t PC_UNLOCKS           = EXE(0x00F3821C);   // dword; X360 dword_82E098B8 via sub_826C7C68
static const uint32_t PC_REFMGR            = EXE(0x00E483B0);
static const uint32_t PC_GAME_CLOCK        = EXE(0x00F33318);   // X360 qword_82E33D18, 30000 ticks per second on both; keeps running while paused
static const uint32_t PC_PAUSABLE_CLOCK    = EXE(0x00F33320);   // the same rate, but stops while the game is paused (console timers freeze on pause)


enum : uint32_t {
    FM_STATE         = 52,      // X360 +52
    FM_RECORD_A      = 64,      // X360 +64
    FM_PAIR_REC      = 672,     // X360 +944 (record B, embedded)
    FM_EVENT_REF     = 1888,    // X360 +2704
    FM_ARENA_REF     = 1892,    // X360 +2708
    FM_BYTE_1274     = 1274,    // X360 +1806 (from the sub_82730F88 <-> sub_816B30 pair)
};
enum : uint32_t {
    REC_HEALTH       = 0x254,   // X360 +0x358; vt[8] get, vt[12] set (vt[20] percent pinned both sides)
    ARENA_LIST       = 24, ARENA_LIST_N = 28, ARENA_CUR = 60, ARENA_PICKED = 81, ARENA_BYTE83 = 83,
    ARENA_ACTIVE82   = 82,
    SPAWNER_TARGET   = 92, SPAWNER_SHIFTER = 140,
    HOLDER_COMP_ID   = 8, COMP_FIELD_1900 = 1900,
    CFG_READY        = 0x58,
};
// ShapeShift sits in DuelPackAddon at +2624 (116 bytes): DuelActions at +4, +40, +76; float +112.
enum : uint32_t {
    SS_ACT_START  = 2624 + 4,
    SS_ACT_LOAD   = 2624 + 40,
    SS_ACT_FINISH = 2624 + 76,
    SS_LOAD_TIME  = 2624 + 112,
};
enum : int {
    CGST_ARENA_DONE = 152,
    CGST_SS = 317, CGST_SS_START = 318, CGST_SS_STOP = 319, CGST_SS_UNLOAD = 320, CGST_SS_LOADED = 322,
};
enum : uint32_t { MOVE_TYPE_SHAPESHIFT = 32, DUEL_SUBSTATE_SHAPESHIFT = 26 };

static uint32_t Resolve(uint32_t ref) {
    uint32_t fl = 0, obj = 0;
    if (!ref || !RdU32(ref + 8, &fl) || !(fl & 0x10000000) || !RdU32(ref, &obj)) return 0;
    return obj;
}
static uint32_t RefAt(uint32_t slot) { uint32_t r = 0; return (slot && RdU32(slot, &r)) ? Resolve(r) : 0; }

static uint64_t GameClock() {
    uint32_t lo = 0, hi = 0;
    RdU32(PC_GAME_CLOCK, &lo); RdU32(PC_GAME_CLOCK + 4, &hi);
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

// Timers that must not run while the game is paused (the revert delay, the UNLOAD delay, the [S7] safety nets).
// qword_F33318 above keeps counting through a pause; console timers freeze their reading while paused, which
// qword_F33320 reproduces without a registered timer.
static uint64_t PausableClock() {
    uint32_t lo = 0, hi = 0;
    RdU32(PC_PAUSABLE_CLOCK, &lo); RdU32(PC_PAUSABLE_CLOCK + 4, &hi);
    return (static_cast<uint64_t>(hi) << 32) | lo;
}
// The [S7] safety nets count paused-aware time too: a long pause must not withdraw a pending move or force a
// phase done (a withdrawn move leaves the duels it parked frozen).
static uint64_t SafetyMs() { return PausableClock() / 30; }

static uint32_t SubtypeRaw(uint32_t ent) {       // X360 sub_82186B18 / PC sub_58BC40: [channel+8]
    uint32_t v = 0; if (ent) RdU32(ent + ENT_GRAPH_CHANNEL + 8, &v); return v;
}
static uint32_t RecPack(uint32_t rec) { uint32_t p = 0; if (rec) RdU32(rec + REC_PACK, &p); return p; }
static bool RecLive(uint32_t rec) { uint8_t v = 0; return rec && RdU8(rec + REC_POS_VALID, &v) && v; }

// X360 sub_826E9F60(pack + off, target) <-> PC sub_7DDDC0.
static uint32_t ResolveAct(uint32_t pack, uint32_t off, uint32_t target) {
    if (!pack) return 0;
    return Call1(PC_RESOLVE_ACTION, pack + off, target);
}

// =============================================================================================
// [S6] plumbing -- same as chargeclash.
// =============================================================================================
// kit+44 is an engine DArray {ptr, packed: count bits 0-13, capacity bits 14-27}; kit+52 is NOT its capacity but
// a critical section header. Taking it for one wrote the block past the end of an exact-size buffer, and the
// next owner of that memory left garbage in the list (AV in sub_A22A50). See chargeclash.cpp.
static void EnsureBlockInBank(uint32_t comp, uint32_t block) {
    if (!comp || !block) return;
    uint32_t bank = 0;
    if (!RdU32(comp + 84, &bank) || !bank) return;
    const uint32_t darr = bank + 44;

    uint32_t arr = 0, packed = 0;
    if (!RdU32(darr, &arr) || !RdU32(darr + 4, &packed)) return;
    const uint32_t count = packed & 0x3FFF;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t existing = 0;
        if (RdU32(arr + 4 * i, &existing) && existing == block) return;
    }

    const uint32_t cap = (packed >> 14) & 0x3FFF;
    if (!arr || count + 1 > cap) {
        __try {
            const uint32_t newCap = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(EXE(0x00402DD0))(darr);
            reinterpret_cast<void (__thiscall*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)>(EXE(0x004F85E0))(
                darr, newCap, 4, *reinterpret_cast<uint32_t*>(EXE(0x00F37420)), 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[ss] ActionBank %08x: growing the block array threw -- DLC block %08x not injected", bank, block);
            return;
        }
        if (!RdU32(darr, &arr) || !RdU32(darr + 4, &packed)) return;
        if (!arr || count + 1 > ((packed >> 14) & 0x3FFF)) {
            Log("[ss] ActionBank %08x: block array did not grow (cap %u) -- DLC block %08x not injected",
                bank, (packed >> 14) & 0x3FFF, block);
            return;
        }
    }
    WrU32(arr + 4 * count, block);
    WrU32(darr + 4, (packed & ~0x3FFFu) | (count + 1));
    Log("[ss] Injected DLC block %08x into ActionBank %08x (count=%u, cap=%u)", block, bank, count + 1,
        (packed >> 14) & 0x3FFF);
}

// DIAGNOSTIC (read-only, 2026-09-15): the Hunter's FINISH action e2e55f7f (hu_shapeshift_ledge_to_bd,
// 2.7 s) runs -- its progress rises -- but nothing is seen. Dump the action object's items and every
// reference handle inside them (obj / refcount / flags / uid) so an unresolved animation shows up.
// The Prince's FINISH action (resolved from his bank, visible) is the control.
static void DumpActionRefs(uint32_t obj, const char* what) {
    if (!obj) return;
    uint32_t vt = 0, arr = 0, pk = 0;
    RdU32(obj, &vt); RdU32(obj + 40, &arr); RdU32(obj + 44, &pk);
    const uint32_t n = pk & 0x3FFF;
    Log("[ss] REFS %s: action obj=%08x vt=%08x items=%u arr=%08x", what, obj, vt, n, arr);
    for (uint32_t i = 0; i < n && i < 8; ++i) {
        uint32_t it = 0, ivt = 0;
        if (!RdU32(arr + 4 * i, &it) || !it) continue;
        RdU32(it, &ivt);
        uint32_t aArr = 0, aPk = 0;
        RdU32(it + 4, &aArr); RdU32(it + 8, &aPk);
        const uint32_t aN = aPk & 0x3FFF;
        Log("[ss] REFS %s:   item[%u]=%08x vt=%08x animations=%u arr=%08x", what, i, it, ivt, aN, aArr);
        // item+4/+8: the Animation (0x0FA3067F) handle array read by sub_A5D9B0 via sub_517890.
        for (uint32_t j = 0; j < aN && j < 8; ++j) {
            uint32_t h = 0, o = 0, rc = 0, fl = 0, uid = 0, ovt = 0;
            if (!RdU32(aArr + 4 * j, &h) || !h) { Log("[ss] REFS %s:     anim[%u] slot empty", what, j); continue; }
            RdU32(h, &o); RdU32(h + 4, &rc); RdU32(h + 8, &fl); RdU32(h + 12, &uid);
            if (o) RdU32(o, &ovt);
            Log("[ss] REFS %s:     anim[%u] handle %08x {obj=%08x rc=%u flags=%08x uid=%08x} obj.vt=%08x",
                what, j, h, o, rc, fl, uid, ovt);
        }
        for (uint32_t off = 12; off < 160; off += 4) {
            uint32_t p = 0, o = 0, rc = 0, fl = 0, uid = 0;
            if (!RdU32(it + off, &p) || p < 0x10000) continue;
            if (!RdU32(p, &o) || !RdU32(p + 4, &rc) || !RdU32(p + 8, &fl) || !RdU32(p + 12, &uid)) continue;
            if (!uid || (fl & ~0x10000001u) != 0) continue;
            uint32_t ovt = 0;
            if (o) RdU32(o, &ovt);
            Log("[ss] REFS %s:     +%02x ref %08x {obj=%08x rc=%u flags=%08x uid=%08x} obj.vt=%08x",
                what, off, p, o, rc, fl, uid, ovt);
        }
    }
}

static bool PlayViaDlcBlock(uint32_t rec, uint32_t action, const char* what) {
    if (!g_host || !g_host->GetDlcActionBlock) return false;
    const uint32_t pack = RecPack(rec);
    uint32_t block = 0;
    if (!pack || !g_host->GetDlcActionBlock(pack, &block) || !block) return false;
    EnsureBlockInBank(RecActionComp(rec), block);
    const uint32_t obj = ResolveInBlock(block, action);
    if (!obj) { Log("[ss] %s: uid=%08x not in the DLC block of pack %08x", what, action, pack); return false; }
    DumpActionRefs(obj, what);
    const bool ok = PlayResolvedOnRec(rec, obj, 0, 0xFFFFFFFFu);
    Log("[ss] %s: [S6] uid=%08x via DLC block %08x -> %s", what, action, block, ok ? "played" : "THREW");
    return ok;
}

// sub_822BA750(rec+0x340, action, 0, 0, dword_820141DC)
static void Play(uint32_t rec, uint32_t action, const char* what) {
    if (!rec) return;
    if (!action) { Log("[ss] %s: the pack resolved to no action (rec=%08x)", what, rec); return; }
    if (!TryResolveUid(RecActionComp(rec), action)) {
        if (!PlayViaDlcBlock(rec, action, what))
            Log("[ss] %s: uid=%08x in neither the bank nor the DLC block -- nothing played", what, action);
        return;
    }
    DumpActionRefs(TryResolveUid(RecActionComp(rec), action), what);
    const bool ok = PlayOnRec(rec, action);
    Log("[ss] %s: play uid=%08x %s", what, action, ok ? "ok" : "FAILED");
}

static void GraphLog(uint32_t ent, int a, int b, int c, const char* who) {
    const bool ok = Graph(ent, a, b, c);
    Log("[ss] GRAPH %s ent=%08x [%d, %d, %d] %s", who, ent, a, b, c, ok ? "ok" : "FAILED");
}

// =============================================================================================
// The move's state -- console's fields, same offsets written beside them.
// =============================================================================================
enum Phase { PH_IDLE = 0, PH_START, PH_UNLOAD, PH_FINISH };

struct Move {
    uint8_t  done;           // +8
    uint32_t recA;           // +12  a1[3]  duellist A (the Prince)
    uint32_t recB;           // +16  a1[4]  duellist B (the shapeshifter; null during UNLOAD)
    uint32_t recE;           // +20  a1[5]  Elika, or null
    uint64_t tStart;         // +24
    uint64_t tEnd;           // +32
    uint64_t tOverride;      // +40
    uint32_t savedHealth;    // +56  a1[14]
    uint32_t saved1900;      // +60  a1[15]
    float    pos[4];         // +64
    float    axis[4];        // +80
    uint32_t loadAction;     // +96  a1[24]

    // ours
    Phase    phase;
    uint64_t phaseSinceMs, doneSinceMs;
};
static Move m = {};
static bool g_forceDone = false;

// X360 record +862 of the fight manager's record B (fightMgr +1806): "this duellist is being
// replaced". Set by the release (sub_82704C08), cleared by UNLOAD's exit (sub_827F45F0) and by every
// record reset. Read by sub_826DBB98 (the fight-state exit test: do not end the fight) and by
// sub_82746F08 (the fight-state update: let the new enemy join). PC's record has no byte for it.
static bool g_replacingB = false;
// [D17] "RISE AT THE SPOT" (a requested deviation, cfg DLC_NO_SS_RISE turns it off). Warrior -> Hunter only.
// On console the Hunter spawns hidden at his marker, plays his intro (the rise, when the arena's
// Start_PlayPreDuelAnimationEnemy is set) unseen, and is snapped onto the Warrior's spot afterwards, so the
// transformation shows a pop-in. Here the new Hunter is put on the Warrior's saved spot and unhidden the moment
// he joins record B -- before his duel's start state plays the intro -- so the order seen is: Warrior sinks,
// Hunter rises from the ground at that spot, then the FINISH action. Fights whose flag is off (Water Tank,
// Tunnel) get the flag raised for this one spawn so the rise exists there too.
static bool g_riseAtSpot = true;
static bool g_riseActive = false;
static bool g_riseUsed = false;       // a rise was played this move: tell chargeclash when the move ends

static uint32_t g_moveObj      = 0;
static uint64_t g_movePendingT = 0;
static bool     g_moveRunning  = false;

// =============================================================================================
// Engine-side helpers ported from console.
// =============================================================================================

// Entity matrix base: v = *(ent+80); v ? sub_823FD9D0(v) : ent+16.
// sub_823FD9D0 <-> PC sub_97A110 (the call PC's own SetPos sub_591590 makes at the same spot): it
// first APPLIES the holder's pending transform, then returns *(v+64)+16. Reading *(v+64)+16 without
// that step gave the Warrior's position from before its last update, so the Hunter was put down
// slightly off and then corrected.
static uint32_t EntMatrix(uint32_t ent) {
    uint32_t hold = 0;
    if (!ent || !RdU32(ent + 80, &hold)) return 0;
    if (!hold) return ent + 16;
    // Reverted 2026-09-13 to the build-h read (no sub_97A110 apply call).
    uint32_t inner = 0;
    return (RdU32(hold + 64, &inner) && inner) ? inner + 16 : 0;
}

// holder = sub_821C12D8(ent); c = sub_821901D8(holder, 8); o = c->vt[68]()
static uint32_t Comp8Object(uint32_t ent) {
    if (!ent) return 0;
    const uint32_t holder = Call0(PC_ENT_HOLDER, ent);
    if (!holder) return 0;
    const uint32_t c = Call1(PC_HOLDER_COMP, holder, HOLDER_COMP_ID);
    if (!c) return 0;
    uint32_t vt = 0, fn = 0;
    if (!RdU32(c, &vt) || !RdU32(vt + 68, &fn) || !fn) return 0;
    return Call0(fn, c);
}

// X360 sub_826CCA50(arena, obj)
static bool SpawnerUsable(uint32_t obj) {
    if (!obj) return false;
    const uint32_t cast = Call1(PC_CAST, obj, Call0(PC_SPAWNER_TYPE, 0));
    if (!cast) return false;
    const uint32_t sub = Call0(PC_SUBTYPE_OF, cast);
    uint32_t unlocks = 0;
    RdU32(PC_UNLOCKS, &unlocks);
    uint8_t b = 1;
    switch (sub) {
        case 8:  b = 1; break;                                   // [S8]
        case 15: if (unlocks) RdU8(unlocks + 42, &b); break;     // sub_826C7C68(.., 5)
        case 16: if (unlocks) RdU8(unlocks + 41, &b); break;     // sub_826C7C68(.., 3)
        case 17: if (unlocks) RdU8(unlocks + 40, &b); break;     // sub_826C7C68(.., 2)
        default: b = 1; break;
    }
    return b != 0;
}

// X360 sub_827033D8 -- step the arena to its NEXT usable spawner.
static bool ArenaNextSpawner(uint32_t arena) {
    uint32_t list = 0, packed = 0, cur = 0;
    RdU32(arena + ARENA_LIST, &list);
    RdU32(arena + ARENA_LIST_N, &packed);
    RdU32(arena + ARENA_CUR, &cur);
    uint32_t n = packed & 0x3FFF;
    uint32_t v2 = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t e = 0;
        if (RdU32(list + 4 * i, &e) && e == cur) { v2 = i; break; }
    }
    if (n > 1) {
        for (uint32_t v7 = 1; v7 < n; ++v7) {
            const uint32_t v9 = (v7 + v2) % n;
            uint32_t e = 0;
            if (!RdU32(list + 4 * v9, &e)) break;
            if (SpawnerUsable(Resolve(e))) {
                Call1(PC_REF_ASSIGN, arena + ARENA_CUR, list + 4 * v9);
                Log("[ss] arena %08x: next spawner = entry %u of %u (was %u) -- sub_827033D8", arena, v9, n, v2);
                break;
            }
        }
    }
    WrU8(arena + ARENA_PICKED, 1);
    return true;
}

// X360 sub_82731950 -- the Hunter respawn.
static uint32_t g_ssRespawnSp = 0;   // DIAGNOSTIC (2026-09-15): the spawner the respawn used
static void FmRespawn(uint32_t fm) {
    const uint32_t arena = RefAt(fm + FM_ARENA_REF);
    uint32_t state = 0; RdU32(fm + FM_STATE, &state);
    if (!RefAt(fm + FM_EVENT_REF) || !arena || state != 0) {
        Log("[ss] RESPAWN (sub_82731950): not taken -- event=%08x arena=%08x FM state=%u",
            RefAt(fm + FM_EVENT_REF), arena, state);
        return;
    }
    if (!ArenaNextSpawner(arena)) return;
    WrU8(arena + ARENA_BYTE83, 0);
    if (!RefAt(Call0(PC_ARENA_CURRENT, arena))) { Log("[ss] RESPAWN: arena has no current spawner"); return; }
    const uint32_t sp = Call0(PC_SPAWNER_CAST, RefAt(Call0(PC_ARENA_CURRENT, arena)));
    if (!sp) { Log("[ss] RESPAWN: current entry is not a spawner"); return; }
    if (FmByte(FMB_IS_SHAPESHIFTER)) WrU8(sp + SPAWNER_SHIFTER, 1);
    g_ssRespawnSp = sp;
    const uint32_t target = RefAt(sp + SPAWNER_TARGET);
    if (!target) { Log("[ss] RESPAWN: spawner %08x has no target -> sub_912060", sp); Call0(PC_SPAWNER_SPAWN, sp); return; }
    if (!RefAt(fm + FM_RECORD_A) ||
        !static_cast<uint8_t>(Call2(PC_FM_PARTICIPANTS, fm, arena, fm + FM_PAIR_REC))) {
        Log("[ss] RESPAWN: participants not ready -> fight reset (sub_816450)");
        Call0(PC_FM_RESET, fm);
        return;
    }
    const uint32_t holder = Call0(PC_ENT_HOLDER, target);
    uint32_t c = 0;
    __try { c = reinterpret_cast<uint32_t (__cdecl*)(uint32_t)>(PC_CFG_OF)(holder); }
    __except (EXCEPTION_EXECUTE_HANDLER) { c = 0; }
    if (!c) { Log("[ss] RESPAWN: target %08x has no config -- nothing spawned (as console)", target); return; }
    uint32_t vt = 0, fn = 0;
    RdU32(c, &vt); RdU32(vt + 0xF0, &fn);
    const uint32_t cfg = fn ? Call0(fn, c) : 0;
    uint8_t ready = 0;
    if (!cfg || !RdU8(cfg + CFG_READY, &ready) || !ready) {
        Log("[ss] RESPAWN: target config not ready -- nothing spawned (as console)");
        return;
    }
    Call0(PC_SPAWNER_RELEASE, sp);
    Call0(PC_SPAWNER_SPAWN, sp);
    Log("[ss] RESPAWN: spawner %08x released and spawned (target %08x, shifter=%u) -- sub_82731950",
        sp, target, FmByte(FMB_IS_SHAPESHIFTER));
}

// X360 sub_82704C08 -- let go of the arena's current enemy.
static void FmReleaseArenaEnemy(uint32_t fm) {
    const uint32_t arena = RefAt(fm + FM_ARENA_REF);
    uint32_t state = 0; RdU32(fm + FM_STATE, &state);
    if (!RefAt(fm + FM_EVENT_REF) || !arena || state != 0) {
        Log("[ss] RELEASE (sub_82704C08): not taken -- arena=%08x FM state=%u", arena, state);
        return;
    }
    // sub_7195A0 returns the ADDRESS of the arena's current-spawner ref slot (X360 `**result`), so it is
    // resolved as a slot. Reading it as the ref itself is what made this silently do nothing and let
    // the Warrior stand in for the Hunter (2026-09-13 test).
    if (!RefAt(Call0(PC_ARENA_CURRENT, arena))) { Log("[ss] RELEASE: arena %08x has no current spawner", arena); return; }
    const uint32_t sp = Call0(PC_SPAWNER_CAST, RefAt(Call0(PC_ARENA_CURRENT, arena)));
    if (!sp) { Log("[ss] RELEASE: arena %08x current entry is not a spawner", arena); return; }
    Call0(PC_SPAWNER_RELEASE, sp);
    GraphLog(RefAt(fm + FM_PAIR_REC), CGST_FIGHT, CGST_ARENA_DONE, -1, "released enemy");
    // X360 resets record B with sub_826CCBB0, not the full reset sub_826CCB38 (= PC sub_7CBE60): the
    // DLC variant leaves +864/+865/+866 (PC +603/+604/+605) alone. +864 is the duel-intro flag the fight
    // seed copied in (sub_82730F88 seed+0x38 -> FM+1808 <-> PC sub_816B30 -> FM+0x4FB); the new enemy's
    // duel start state (X360 sub_8271FD18 <-> PC sub_8022D0) plays the intro action only when it is set,
    // and waits for it (guard sub_826D1478 <-> sub_7CED80) before the duel can accept move 32. PC's reset
    // forces it to 1, so the Hunter rose for 3.7 s at the spawner before UNLOAD could move him.
    uint8_t keep[3] = {};
    for (int i = 0; i < 3; ++i) RdU8(fm + FM_PAIR_REC + 603 + i, &keep[i]);
    Call0(PC_RECORD_RESET, fm + FM_PAIR_REC);
    for (int i = 0; i < 3; ++i) WrU8(fm + FM_PAIR_REC + 603 + i, keep[i]);
    Log("[ss] RELEASE: record B reset as sub_826CCBB0 -- intro flags kept +603=%u +604=%u +605=%u",
        keep[0], keep[1], keep[2]);
    if (g_riseActive && !keep[0]) {
        WrU8(fm + FM_PAIR_REC + 603, 1);
        Log("[ss] [D17] this arena's Hunter intro flag was off -- raised for this spawn so he rises at the spot");
    }
    uint32_t empty = Call2(PC_REF_EMPTY, PC_REFMGR, 0, 0);
    Call1(PC_REF_ASSIGN, fm + FM_PAIR_REC, reinterpret_cast<uint32_t>(&empty));
    Call0(PC_REF_RELEASE, reinterpret_cast<uint32_t>(&empty));
    // X360 then writes fightMgr+1806 = 1: record B (+944) + 862, the "being replaced" byte PC's record
    // does not have ([S3], kept in g_replacingB). An early build wrote PC +1274 instead -- record B's
    // LIVE byte -- and the fight manager's update crashed on the empty record it re-marked live.
    g_replacingB = true;
    Log("[ss] RELEASE: spawner %08x released, record B cleared -- sub_82704C08", sp);
}

// =============================================================================================
// The move hooks (slots 4..7).
// =============================================================================================

// sub_827E2FE0 -- accept.
static bool HookAccept() {
    bool ok = false;
    if (!HasController(m.recA) || !static_cast<uint8_t>(CtrlCall1(m.recA, CTRL_MOVE_ACCEPT, 32, &ok)) || !ok)
        return false;
    if (!HasController(m.recB) || !static_cast<uint8_t>(CtrlCall1(m.recB, CTRL_MOVE_ACCEPT, 32, &ok)) || !ok)
        return false;
    if (!m.recE) return true;
    if (!HasController(m.recE)) return false;
    return static_cast<uint8_t>(CtrlCall1(m.recE, CTRL_MOVE_ACCEPT, 16, &ok)) && ok;
}

// sub_827E30D8 -- begin.
static void HookBegin() {
    if (HasController(m.recA)) CtrlCall(m.recA, CTRL_MOVE_BEGIN);
    if (HasController(m.recB)) CtrlCall(m.recB, CTRL_MOVE_BEGIN);
    if (m.recE && RecLive(m.recE) && HasController(m.recE)) CtrlCall(m.recE, CTRL_MOVE_BEGIN);
}

// sub_827E3190 -- done.
static bool HookIsDone() {
    if (g_forceDone) return true;
    if (!m.done) return false;
    if (HasController(m.recA) && !CtrlBool(m.recA, CTRL_MOVE_READY)) return false;
    if (HasController(m.recB) && !CtrlBool(m.recB, CTRL_MOVE_READY)) return false;
    if (m.recE && HasController(m.recE) && !CtrlBool(m.recE, CTRL_MOVE_READY)) return false;
    return true;
}

// sub_827E3288 -- end.
static void HookEnd() {
    if (HasController(m.recA)) CtrlCall(m.recA, CTRL_MOVE_END);
    if (m.recB && HasController(m.recB)) CtrlCall(m.recB, CTRL_MOVE_END);
    if (m.recE && HasController(m.recE)) CtrlCall(m.recE, CTRL_MOVE_END);
}

// =============================================================================================
// sub_827E61A8 -- Init.
// =============================================================================================
static const char* g_bindWhy = "";
static bool BindFail(const char* why) { g_bindWhy = why; return false; }

static bool Bind(uint32_t fm) {
    const uint32_t entA = DuellistA();
    const uint32_t entB = DuellistB();
    const uint32_t elika = GetElika(fm);
    Move t = {};
    __try {
        t.recA = GetRecord(fm, entA, 0);
        t.recB = GetRecord(fm, entB, 0);
        t.recE = GetRecord(fm, elika, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return BindFail("sub_7CCC80 threw"); }
    if (!RecLive(t.recA)) return BindFail("record A +863 (PC +0x25A)");
    if (!RecLive(t.recB)) return BindFail("record B +863 (PC +0x25A)");
    if (!HasController(t.recA) || !HasController(t.recB)) return BindFail("a controller is missing");
    if (!RecPack(t.recA) || !RecPack(t.recB)) return BindFail("a record has no pack (+840)");
    if (!t.recE || !RecLive(t.recE) ||
        static_cast<uint8_t>(Call2(PC_ELIKA_EXCLUDED, fm, entA, 1)))
        t.recE = 0;
    if (!FmByte(FMB_DLC_WORLD)) return BindFail("fightMgr+2978 (DLC world) is 0");
    if (!RecPack(t.recA) || !RecPack(t.recB)) return BindFail("a record has no DuelPackAddon (+844)");
    if (t.recE && FmByte(FMB_DLC_WORLD) && !RecPack(t.recE)) t.recE = 0;

    FireDuelEvent(DE_WAIT_FOR_DUELNODE_START, RecEntity(t.recA), 0, 0);
    FireDuelEvent(DE_WAIT_FOR_DUELNODE_START, RecEntity(t.recB), 0, 0);
    const uint64_t now = PausableClock();
    t.tStart = t.tEnd = now;
    t.tOverride = 0;
    t.savedHealth = t.saved1900 = 0;
    t.loadAction = 0;
    m = t;
    Log("[ss] INIT (sub_827E61A8): A=%08x (ent %08x) B=%08x (ent %08x) Elika=%08x -- DuelEvent 36 sent",
        m.recA, RecEntity(m.recA), m.recB, RecEntity(m.recB), m.recE);
    return true;
}

// =============================================================================================
// The HSM.
// =============================================================================================
static void CharModeOne(uint32_t rec, bool push, const char* who) {
    const uint32_t ent = RecEntity(rec);
    if (!ent) return;
    uint32_t cc = 0;
    __try { cc = GetCharComp(ent); } __except (EXCEPTION_EXECUTE_HANDLER) { cc = 0; }
    if (!cc || IsBadWritePtr(reinterpret_cast<void*>(cc), CC_FLAG1488 + 1)) return;
    __try {
        memset(reinterpret_cast<void*>(cc + CC_VELOCITY), 0, 16);
        *reinterpret_cast<uint8_t*>(cc + CC_FLAG1488) = 1;
        if (push) PushMode(cc + CC_MOTIONMODE, CC_CHARGE_MODE);
        else      PopMode(cc + CC_MOTIONMODE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[ss] mode %s on %s FAULTED %08X", push ? "push" : "pop", who, GetExceptionCode());
    }
}

// sub_827E63E8 -- ROOT enter.
static void RootEnter() {
    CharModeOne(m.recA, true, "A");
    CharModeOne(m.recB, true, "B");
    if (m.recE) CharModeOne(m.recE, true, "Elika");
    WrU8(m.recA + REC_CLASH_FLAG, 1);       // +868
    WrU8(m.recB + REC_CLASH_FLAG, 1);
    Log("[ss] ROOT enter: mode 20 pushed, record +868 set on A and B -- sub_827E63E8");
}

// sub_827E64F8 -- ROOT exit.
static void RootExit() {
    CharModeOne(m.recA, false, "A");
    if (m.recE) CharModeOne(m.recE, false, "Elika");
    const uint32_t fm = FightManager();
    const uint32_t elika = GetElika(fm);
    uint32_t er = 0;
    __try { er = GetRecord(fm, elika, 1); } __except (EXCEPTION_EXECUTE_HANDLER) { er = 0; }
    if (er && RecLive(er)) {
        __try { ElikaSetRaw(GetElika(fm), 0); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    Log("[ss] ROOT exit: mode popped on A%s -- sub_827E64F8", m.recE ? " and Elika" : "");
}

// sub_827E65F8 -- START enter.
static void StartEnter() {
    const uint32_t entA = RecEntity(m.recA), entB = RecEntity(m.recB);
    GraphLog(entA, CGST_FIGHT, CGST_SS, CGST_SS_START, "A START");
    GraphLog(entB, CGST_FIGHT, CGST_SS, CGST_SS_START, "B START");
    Play(m.recA, ResolveAct(RecPack(m.recA), SS_ACT_START, entB), "START A");
    Play(m.recB, ResolveAct(RecPack(m.recB), SS_ACT_START, entB), "START B");
    if (m.recE) Play(m.recE, ResolveAct(RecPack(m.recA), SS_ACT_START, entB), "START Elika");
}

// sub_827E3338 -- START -> UNLOAD.
static bool StartToUnload() { return ComponentFreeRec(m.recB); }

// sub_827F4388 -- UNLOAD enter.
static void UnloadEnter() {
    g_riseActive = false;
    GraphLog(RecEntity(m.recA), CGST_FIGHT, CGST_SS, CGST_SS_UNLOAD, "A UNLOAD");
    GraphLog(RecEntity(m.recB), CGST_FIGHT, CGST_SS, CGST_SS_UNLOAD, "B UNLOAD");
    if (!HasController(m.recB) || !CtrlBool(m.recB, CTRL_MOVE_READY)) {
        Log("[ss] UNLOAD enter: B's controller not ready (vt[+144]) -- nothing else, as console");
        return;
    }
    CtrlCall(m.recB, CTRL_MOVE_END);
    const uint32_t entB = RecEntity(m.recB);
    m.loadAction = ResolveAct(RecPack(m.recA), SS_ACT_LOAD, entB);
    if (const uint32_t o = Comp8Object(entB)) RdU32(o + COMP_FIELD_1900, &m.saved1900);
    uint32_t health = 0;
    if (RdU32(m.recB + REC_HEALTH, &health) && health) {
        uint32_t vt = 0, fn = 0;
        if (RdU32(health, &vt) && RdU32(vt + 8, &fn) && fn) m.savedHealth = Call0(fn, health);
    }
    if (const uint32_t mb = EntMatrix(entB)) {
        RdF32(mb + 48, &m.pos[0]); RdF32(mb + 52, &m.pos[1]); RdF32(mb + 56, &m.pos[2]); m.pos[3] = 0.0f;
        RdF32(mb + 16, &m.axis[0]); RdF32(mb + 20, &m.axis[1]);
        RdF32(mb + 24, &m.axis[2]); RdF32(mb + 28, &m.axis[3]);
    }
    float dur = 0.0f;
    RdF32(RecPack(m.recB) + SS_LOAD_TIME, &dur);
    m.tStart = PausableClock();
    m.tOverride = 0;
    m.tEnd = m.tStart + static_cast<uint64_t>(static_cast<int64_t>(30000.0f * dur));
    Log("[ss] UNLOAD enter: B controller vt[+148]; load action %08x; health %u; +1900 %08x; "
        "pos %.2f %.2f %.2f; timer %.2f s -- sub_827F4388",
        m.loadAction, m.savedHealth, m.saved1900, m.pos[0], m.pos[1], m.pos[2], dur);
    g_riseActive = g_riseAtSpot && SubtypeRaw(entB) == 9;      // the Warrior is leaving: a Hunter follows
    const uint32_t fm = FightManager();
    if (fm) {
        uint32_t cA = 0, cB = 0, st = 0;
        RdU32(fm + 0x284, &cA); RdU32(fm + 0x4E4, &cB); RdU32(fm + FM_STATE, &st);
        Log("[ss] before release: FM state=%u recA ctrl=%08x recB ctrl=%08x", st, cA, cB);
        FmReleaseArenaEnemy(fm);
        RdU32(fm + 0x284, &cA); RdU32(fm + 0x4E4, &cB); RdU32(fm + FM_STATE, &st);
        Log("[ss] after release:  FM state=%u recA ctrl=%08x recB ctrl=%08x", st, cA, cB);
    }
    m.recB = 0;
}

// sub_827E67A0 -- UNLOAD update.
static void UnloadUpdate() {
    if (m.tEnd != m.tStart) {
        const uint64_t now = m.tOverride ? m.tOverride : PausableClock();
        if (now >= m.tEnd) {
            m.tStart = m.tEnd = PausableClock();
            m.tOverride = 0;
            Log("[ss] UNLOAD: timer elapsed -> respawn");
            if (const uint32_t fm = FightManager()) FmRespawn(fm);
        }
    }
    if (ComponentFreeRec(m.recA)) {
        Play(m.recA, m.loadAction, "UNLOAD A load");
        if (m.recE) Play(m.recE, m.loadAction, "UNLOAD Elika load");
    }
    const uint32_t fm = FightManager();
    uint32_t r = 0;
    __try { r = GetRecord(fm, DuellistB(), 0); } __except (EXCEPTION_EXECUTE_HANDLER) { r = 0; }
    if (r != m.recB && r) Log("[ss] UNLOAD: duellist B record is now %08x (ent %08x)", r, RecEntity(r));
    m.recB = r;
}

// sub_827F45F0 -- UNLOAD exit.
static void UnloadExit() {
    if (!m.recB) return;
    g_replacingB = false;                               // record +862 = 0 ([S3])
    SetFmByte(FMB_SHIFT_PENDING, 0);
    const uint32_t entB = RecEntity(m.recB);
    if (HasController(m.recB)) {
        CtrlCall(m.recB, CTRL_MOVE_BEGIN);
        __try { ElikaSetRaw(entB, 0); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    uint32_t health = 0;
    if (RdU32(m.recB + REC_HEALTH, &health) && health) {
        uint32_t vt = 0, fn = 0;
        if (RdU32(health, &vt) && RdU32(vt + 12, &fn) && fn) Call1(fn, health, m.savedHealth);
    }
    if (entB) {
        alignas(16) float p[4] = { m.pos[0], m.pos[1], m.pos[2], m.pos[3] };
        alignas(16) float ax[4] = { m.axis[0], m.axis[1], m.axis[2], m.axis[3] };
        alignas(16) float up[4] = { 0.0f, 0.0f, 1.0f, 0.0f };
        if (!g_riseActive) {                                   // [D17]: he was placed when he joined
            Call1(PC_SET_POS, entB, reinterpret_cast<uint32_t>(&p[0]));
            Call2(PC_SET_BASIS, entB, reinterpret_cast<uint32_t>(&ax[0]), reinterpret_cast<uint32_t>(&up[0]));
        }
        if (const uint32_t o = Comp8Object(entB)) WrU32(o + COMP_FIELD_1900, m.saved1900);
    }
    g_riseActive = false;
    if (SubtypeRaw(entB) != 9)
        Log("[ss] UNLOAD exit: [S4] DuelEvent 72 (RequestClash) to %08x not sent -- console-only", entB);
    Log("[ss] UNLOAD exit: new enemy %08x placed at the old position, health %u restored -- sub_827F45F0",
        entB, m.savedHealth);
}

// sub_827E3350 -- UNLOAD -> FINISH.
static bool UnloadToFinish() {
    if (!m.recB || !RecLive(m.recB) || !HasController(m.recB)) return false;
    bool ok = false;
    return static_cast<uint8_t>(CtrlCall1(m.recB, CTRL_MOVE_ACCEPT, 32, &ok)) && ok;
}

// sub_827E68C8 -- FINISH enter.
static void FinishEnter() {
    if (g_riseUsed) {
        // [D17] The rise makes the move last ~6 s with the new enemy's goal parked, so the charge timer chargeclash
        // started at his goal start has run out by the time he is released and he would charge on the first tick.
        // FINISH starts a fresh charge timer instead, so his first roll comes one row delay after the growl began.
        typedef void (__cdecl* StartFn)();
        if (HMODULE cc = GetModuleHandleA("chargeclash.dll"))
            if (StartFn fn = reinterpret_cast<StartFn>(GetProcAddress(cc, "CcStartEnemyCharge"))) {
                fn();
                Log("[ss] [D17] FINISH after a rise: enemy charge timer started (chargeclash)");
            }
    }
    const uint32_t entA = RecEntity(m.recA), entB = RecEntity(m.recB);
    GraphLog(entA, CGST_FIGHT, CGST_SS, CGST_SS_LOADED, "A FINISH");
    GraphLog(entB, CGST_FIGHT, CGST_SS, CGST_SS_LOADED, "B FINISH");
    Play(m.recA, ResolveAct(RecPack(m.recA), SS_ACT_FINISH, entB), "FINISH A");
    Play(m.recB, ResolveAct(RecPack(m.recB), SS_ACT_FINISH, entB), "FINISH B");
    if (m.recE) Play(m.recE, ResolveAct(RecPack(m.recA), SS_ACT_FINISH, entB), "FINISH Elika");
}

// sub_827E6A70 -- FINISH exit.
static void FinishExit() {
    GraphLog(RecEntity(m.recA), CGST_FIGHT, CGST_SS, CGST_SS_STOP, "A STOP");
    GraphLog(RecEntity(m.recB), CGST_FIGHT, CGST_SS, CGST_SS_STOP, "B STOP");
}

// sub_827E3E30 -- FINISH update.
static void FinishUpdate() {
    if (ComponentFreeRec(m.recA) && ComponentFreeRec(m.recB)) m.done = 1;
}

static void EnterPhase(Phase p) {
    m.phase = p;
    m.phaseSinceMs = SafetyMs();
    Log("[ss] -> phase %s", p == PH_START ? "START" : p == PH_UNLOAD ? "UNLOAD" : p == PH_FINISH ? "FINISH" : "IDLE");
    switch (p) {
        case PH_START:  StartEnter();  break;
        case PH_UNLOAD: UnloadEnter(); break;
        case PH_FINISH: FinishEnter(); break;
        default: break;
    }
}

static void Step() {
    const uint64_t now = SafetyMs();
    if (!g_forceDone) {                                                     // [S7]
        if (!m.done && m.phaseSinceMs && now - m.phaseSinceMs > 30000) {
            Log("[ss] [S7] SAFETY: phase %d made no progress for 30 s -- slot 6 will report done", (int)m.phase);
            g_forceDone = true;
        } else if (m.done && m.doneSinceMs && now - m.doneSinceMs > 15000) {
            Log("[ss] [S7] SAFETY: state+8 set 15 s ago and a controller never reported ready");
            g_forceDone = true;
        }
    }
    if (g_forceDone) return;
    switch (m.phase) {
        case PH_START:
            if (StartToUnload()) EnterPhase(PH_UNLOAD);             // sub_827E3338
            break;
        case PH_UNLOAD:
            UnloadUpdate();                                         // sub_827E67A0
            if (UnloadToFinish()) { UnloadExit(); EnterPhase(PH_FINISH); }   // sub_827E3350
            break;
        case PH_FINISH:
            FinishUpdate();                                         // sub_827E3E30
            break;
        default: break;
    }
    // DIAGNOSTIC (read-only, 2026-09-15): the Hunter appears beside the shapeshift FX on PC and only
    // snaps inside it at UNLOAD exit. Log, on every change during UNLOAD/FINISH: his position, his
    // entity +104 flags (bit 5 = the flag NPCSpawner slot 48 sub_6B2390 copies from spawner +140),
    // the respawn spawner's +140, and his duel sub-state (UNLOAD waits for his accept of move 32).
    // 2026-09-15: also START -- the Warrior must end up on the authored ledge spot (the Hunter's
    // spawner DLC_03_SPAWNER_Hunter_01 at -71.59 -69.29 22.00) before UNLOAD; PC leaves him ~4.4 m out.
    if (m.phase == PH_START || m.phase == PH_UNLOAD || m.phase == PH_FINISH) {
        static uint32_t dEnt = 0, dFlags = 0xFFFFFFFFu, dSub = 0xFFFFFFFFu;
        static int      dPhase = -1;
        static uint8_t  dSp140 = 0xFF;
        static float    dp[3] = { 0, 0, 0 };
        const uint32_t ent = m.recB ? RecEntity(m.recB) : 0;
        uint32_t flags = 0, ctrl = 0, sub = 0xFFFFFFFFu;
        uint8_t sp140 = 0xFF;
        float p[3] = { 0, 0, 0 };
        if (ent) RdU32(ent + 104, &flags);
        // Render record the flag is mirrored into (sub_865080 via sub_434A80): cached per scene
        // generation -- ent+216 == dword_F2F110 -> record = dword_F2F154 + 112 * ent[+220]; hidden bit
        // is record +108 & 4 (from entity +104 bit 5 = NPCSpawner::SpawnInvisible). Read-only: never
        // call sub_434A80 here, it allocates a record.
        uint32_t recGen = 0, recIdx = 0, curGen = 0, recFlags = 0xFFFFFFFFu;
        if (ent && RdU32(ent + 216, &recGen) && RdU32(ent + 220, &recIdx) && RdU32(EXE(0x00F2F110), &curGen) &&
            recGen == curGen) {
            uint32_t base = 0;
            if (RdU32(EXE(0x00F2F154), &base) && base) RdU32(base + 112 * recIdx + 108, &recFlags);
        }
        flags = (flags & 0x3F) | ((recFlags == 0xFFFFFFFFu) ? 0x80000000u : ((recFlags & 4) ? 0x40000000u : 0));
        if (g_ssRespawnSp) RdU8(g_ssRespawnSp + SPAWNER_SHIFTER, &sp140);
        if (m.recB && RdU32(m.recB + REC_CONTROLLER, &ctrl) && ctrl) RdU32(ctrl - 104 + 140, &sub);
        float fw[3] = { 0, 0, 0 }, pa[3] = { 0, 0, 0 };
        if (const uint32_t mb = ent ? EntMatrix(ent) : 0) {
            RdF32(mb + 48, &p[0]); RdF32(mb + 52, &p[1]); RdF32(mb + 56, &p[2]);
            RdF32(mb + 16, &fw[0]); RdF32(mb + 20, &fw[1]); RdF32(mb + 24, &fw[2]);   // row 1 = forward axis
        }
        if (const uint32_t ma = m.recA ? EntMatrix(RecEntity(m.recA)) : 0) {
            RdF32(ma + 48, &pa[0]); RdF32(ma + 52, &pa[1]); RdF32(ma + 56, &pa[2]);
        }
        if (m.phase == PH_START) {
            static int startLines = 0;
            if (ent != dEnt || (startLines < 3)) {
                ++startLines;
                Log("[ss] START axes: B fwd %.2f %.2f %.2f at %.2f %.2f | Prince at %.2f %.2f %.2f",
                    fw[0], fw[1], fw[2], p[0], p[1], pa[0], pa[1], pa[2]);
            }
        }
        const float d = (p[0] - dp[0]) * (p[0] - dp[0]) + (p[1] - dp[1]) * (p[1] - dp[1]) +
                        (p[2] - dp[2]) * (p[2] - dp[2]);
        if (ent != dEnt || flags != dFlags || sub != dSub || sp140 != dSp140 ||
            (int)m.phase != dPhase || d > 0.04f) {
            Log("[ss] HUNTER t=%llu %s ent=%08x pos %.2f %.2f %.2f (Warrior spot %.2f %.2f %.2f, off %.2f) "
                "+104=%08x bit5=%u spawner %08x +140=%u duel sub-state %d",
                GameClock(), m.phase == PH_START ? "START" : m.phase == PH_UNLOAD ? "UNLOAD" : "FINISH",
                ent, p[0], p[1], p[2],
                m.pos[0], m.pos[1], m.pos[2],
                sqrtf((p[0] - m.pos[0]) * (p[0] - m.pos[0]) + (p[1] - m.pos[1]) * (p[1] - m.pos[1])),
                flags, (flags >> 5) & 1, g_ssRespawnSp, sp140, (int)sub);
            dEnt = ent; dFlags = flags; dSub = sub; dSp140 = sp140; dPhase = (int)m.phase;
            dp[0] = p[0]; dp[1] = p[1]; dp[2] = p[2];
        }
    }
    // DIAGNOSTIC (read-only, 2026-09-15): why record B's controller refuses accept(32) for the Hunter's
    // whole 3.7 s rise (console accepts at once, so the UNLOAD-exit move lands before the rise).
    // accept = sub_7CEC20 -> HSM query sub_8484C0(duel = ctrl-104, event 0, &32) == 2. Walk the active
    // state chain exactly as the query does (node+60 child while node+68 & 0x3FFF) and list every
    // event-0 handler object (handler +8 == 0, object at +12, answer fn = object vt[4]). Nothing is called.
    if (m.phase == PH_UNLOAD) {
        static uint32_t lastSig = 0xFFFFFFFFu;
        uint32_t ctrl = 0;
        if (m.recB && RdU32(m.recB + REC_CONTROLLER, &ctrl) && ctrl) {
            char buf[1024]; int len = 0;
            uint32_t sig = 2166136261u;
            uint32_t node = ctrl - 104;
            for (int depth = 0; node && depth < 12 && len < 900; ++depth) {
                uint32_t nvt = 0, arr = 0, cnt = 0, kids = 0, child = 0;
                RdU32(node, &nvt); RdU32(node + 8, &arr); RdU32(node + 12, &cnt); cnt &= 0x3FFF;
                len += _snprintf_s(buf + len, sizeof(buf) - len, _TRUNCATE, " [%d node %08x vt %08x:", depth, node, nvt);
                sig = (sig ^ nvt) * 16777619u;
                for (uint32_t i = 0; arr && i < cnt && i < 32; ++i) {
                    uint32_t h = 0, ev = 0, obj = 0, ovt = 0, fn = 0;
                    if (!RdU32(arr + 4 * i, &h) || !h || !RdU32(h + 8, &ev) || ev != 0) continue;
                    RdU32(h + 12, &obj); if (obj) RdU32(obj, &ovt); if (ovt) RdU32(ovt + 4, &fn);
                    len += _snprintf_s(buf + len, sizeof(buf) - len, _TRUNCATE, " ev0 obj vt %08x fn %08x", ovt, fn);
                    sig = (sig ^ fn) * 16777619u;
                }
                len += _snprintf_s(buf + len, sizeof(buf) - len, _TRUNCATE, "]");
                RdU32(node + 68, &kids);
                if (!(kids & 0x3FFF) || !RdU32(node + 60, &child) || child == node) break;
                node = child;
            }
            // The duel actually sits in state duel+0x670 during the rise (HSM-EVENT log: event 0 from
            // "move begin" sub_799AF0 reaches handlers on +0x670 / +0x7B8 / +0xB10). Dump those states'
            // event-0 handler objects directly: obj vtable + answer fn (vt[4]) + the handler's +20 flag.
            static const uint32_t kStates[] = { 0x670, 0x7B8, 0xB10, 0x598 };
            const uint32_t duel0 = ctrl - 104;
            for (uint32_t s = 0; s < 4 && len < 980; ++s) {
                const uint32_t node = duel0 + kStates[s];
                uint32_t arr = 0, cnt = 0;
                RdU32(node + 8, &arr); RdU32(node + 12, &cnt); cnt &= 0x3FFF;
                len += _snprintf_s(buf + len, sizeof(buf) - len, _TRUNCATE, " {+%x n=%u:", kStates[s], cnt);
                for (uint32_t i = 0; arr && i < cnt && i < 32 && len < 980; ++i) {
                    uint32_t h = 0, ev = 0, obj = 0, ovt = 0, fn = 0; uint8_t flag = 0;
                    if (!RdU32(arr + 4 * i, &h) || !h || !RdU32(h + 8, &ev)) continue;
                    RdU8(h + 20, &flag);
                    RdU32(h + 12, &obj); if (obj) RdU32(obj, &ovt); if (ovt) RdU32(ovt + 4, &fn);
                    len += _snprintf_s(buf + len, sizeof(buf) - len, _TRUNCATE, " ev%u vt %08x fn %08x f%u", ev, ovt, fn, flag);
                    sig = (sig ^ (fn + ev * 131u + flag)) * 16777619u;
                }
                len += _snprintf_s(buf + len, sizeof(buf) - len, _TRUNCATE, "}");
            }
            if (sig != lastSig) {
                lastSig = sig;
                Log("[ss] ACCEPT-HSM t=%llu recB ctrl=%08x chain:%s", GameClock(), ctrl, buf);
            }
        }
    }
#if 0   // FX/offset-chase diagnostics REMOVED 2026-09-13
    // DIAGNOSTIC: where duellist B actually is, tick by tick, from UNLOAD through FINISH -- to find
    // what places the Hunter offset during his rise and then snaps him onto the Warrior's spot.
    if (m.phase == PH_UNLOAD || m.phase == PH_FINISH) {
        static uint32_t lastEnt = 0;
        static int      lastPhase = -1;
        static float    lp[3] = { 0, 0, 0 };
        const uint32_t ent = m.recB ? RecEntity(m.recB) : 0;
        if (const uint32_t mb = ent ? EntMatrix(ent) : 0) {
            float p[3] = { 0, 0, 0 };
            RdF32(mb + 48, &p[0]); RdF32(mb + 52, &p[1]); RdF32(mb + 56, &p[2]);
            const float d = (p[0] - lp[0]) * (p[0] - lp[0]) + (p[1] - lp[1]) * (p[1] - lp[1]) +
                            (p[2] - lp[2]) * (p[2] - lp[2]);
            if (ent != lastEnt || (int)m.phase != lastPhase || d > 0.0025f) {
                Log("[ss] POS t=%llu %s ent=%08x at %.2f %.2f %.2f (saved Warrior %.2f %.2f %.2f, off %.2f)",
                    GameClock(), m.phase == PH_START ? "START" : m.phase == PH_UNLOAD ? "UNLOAD" : "FINISH",
                ent, p[0], p[1], p[2],
                    m.pos[0], m.pos[1], m.pos[2],
                    sqrtf((p[0] - m.pos[0]) * (p[0] - m.pos[0]) + (p[1] - m.pos[1]) * (p[1] - m.pos[1])));
                lastEnt = ent; lastPhase = (int)m.phase;
                lp[0] = p[0]; lp[1] = p[1]; lp[2] = p[2];
            }
        }
    }
    // DIAGNOSTIC: which duel sub-state the new enemy's controller sits in while UNLOAD waits for its
    // accept(32) -- console accepts at once, PC waited ~3.8 s through the Hunter's spawn intro.
    if (m.phase == PH_UNLOAD || m.phase == PH_FINISH) {
        static uint32_t lastCtrl = 0, lastSub = 0xFFFFFFFFu;
        uint32_t ctrl = 0, sub = 0xFFFFFFFFu, prev = 0xFFFFFFFFu, done = 0;
        if (m.recB) RdU32(m.recB + REC_CONTROLLER, &ctrl);
        if (ctrl) {
            RdU32(ctrl - 104 + 140, &sub);
            RdU32(ctrl - 104 + 144, &prev);
            RdU8(ctrl - 104 + 120, reinterpret_cast<uint8_t*>(&done));
        }
        if (ctrl != lastCtrl || sub != lastSub) {
            Log("[ss] SUBSTATE t=%llu %s recB ctrl=%08x duel sub-state %d (prev %d, done=%u)",
                GameClock(), m.phase == PH_UNLOAD ? "UNLOAD" : "FINISH", ctrl, (int)sub, (int)prev, done & 0xFF);
            lastCtrl = ctrl; lastSub = sub;
        }
    }
    if (m.phase == PH_FINISH) {
        static int finishTicks = 0;
        static uint32_t finishMove = 0;
        if (finishMove != g_moveObj) { finishMove = g_moveObj; finishTicks = 0; }
        if (finishTicks < 70) {
            ++finishTicks;
            Log("[ss] FINISH diag tick %d t=%llu: A free=%d B free=%d, A progress=%.3f B progress=%.3f",
                finishTicks, GameClock(), ComponentFreeRec(m.recA) ? 1 : 0, ComponentFreeRec(m.recB) ? 1 : 0,
                ActionProgressRec(m.recA), ActionProgressRec(m.recB));
        }
    }
#endif
    // DIAGNOSTIC (read-only, 2026-09-15): FINISH action progress for A and B across the whole phase.
    if (m.phase == PH_FINISH) {
        static uint32_t fMove = 0;
        static int fTicks = 0;
        if (fMove != g_moveObj) { fMove = g_moveObj; fTicks = 0; }
        if (fTicks < 120 && (fTicks++ % 6) == 0)
            Log("[ss] FINISH tick t=%llu: A free=%d prog=%.3f el=%.2f | B free=%d prog=%.3f el=%.2f",
                GameClock(), ComponentFreeRec(m.recA) ? 1 : 0, ActionProgressRec(m.recA), ActionElapsedRec(m.recA),
                ComponentFreeRec(m.recB) ? 1 : 0, ActionProgressRec(m.recB), ActionElapsedRec(m.recB));
    }
    if (m.done && !m.doneSinceMs) m.doneSinceMs = now;
}

// =============================================================================================
// The engine-side move object -- layout as chargeclash's (PC base vtable 0x00D5478C).
// =============================================================================================
static uint32_t __fastcall MoveSlot0_Dtor(uint32_t self, uint32_t, uint32_t) {
    if (self == g_moveObj) { g_moveObj = 0; g_moveRunning = false; g_riseActive = false; }
    Log("[ss] move %08x destroyed by the fight manager", self);
    return self;
}
static bool __fastcall MoveSlot1_Init(uint32_t self, uint32_t, uint32_t mgr) { WrU32(self + 4, mgr); return true; }
static uint32_t __fastcall MoveSlot2_Hsm(uint32_t, uint32_t) { return 0; }     // [S1]
static void __fastcall MoveSlot3_Build(uint32_t, uint32_t) {}
static bool __fastcall MoveSlot4_Accept(uint32_t, uint32_t) { return HookAccept(); }
static void __fastcall MoveSlot5_Begin(uint32_t self, uint32_t) {
    HookBegin();
    g_moveRunning = true;
    Log("[ss] move %08x accepted -> begin (sub_827E30D8)", self);
    RootEnter();
    EnterPhase(PH_START);
}
static uint64_t g_lastStepClock = ~0ull;
static bool __fastcall MoveSlot6_Done(uint32_t self, uint32_t) {
    if (g_moveRunning && self == g_moveObj) {
        const uint64_t clock = GameClock();
        if (clock != g_lastStepClock) { g_lastStepClock = clock; Step(); }
    }
    return HookIsDone();
}
static void __fastcall MoveSlot7_End(uint32_t self, uint32_t) {
    const Phase ph = m.phase;
    {
        const uint32_t fm = FightManager();
        uint32_t st = 0, bits = 0, c644 = 0, c1252 = 0;
        RdU32(fm + FM_STATE, &st); RdU32(fm + 0x784, &bits); RdU32(fm + 0x284, &c644); RdU32(fm + 0x4E4, &c1252);
        Log("[ss] slot 7 (end) in phase %d: FM state=%u bits(+0x784)=%08x +0x284=%08x +0x4E4=%08x replacing=%d",
            (int)ph, st, bits, c644, c1252, (int)g_replacingB);
        StackTrace("slot 7 end");
    }
    HookEnd();
    if (ph == PH_UNLOAD) UnloadExit();
    if (ph == PH_FINISH) FinishExit();
    RootExit();
    Log("[ss] move %08x ended in phase %d%s", self, (int)ph, g_forceDone ? " [S7 forced]" : "");
    g_riseUsed = false;
    memset(&m, 0, sizeof(m));
    g_forceDone = false;
    // A move that ends without UNLOAD's exit ends through a fight-manager reset on console, and that
    // reset's record reset (sub_826CCB38) clears +862.
    g_replacingB = false;
}

static uint32_t g_moveVtable[24] = {};
static void BuildMoveVtable() {
    if (g_moveVtable[0]) return;
    for (int i = 0; i < 24; ++i) { uint32_t v = 0; RdU32(ADDR_MOVE_BASE_VT + 4 * i, &v); g_moveVtable[i] = v; }
    g_moveVtable[0] = reinterpret_cast<uint32_t>(&MoveSlot0_Dtor);
    g_moveVtable[1] = reinterpret_cast<uint32_t>(&MoveSlot1_Init);
    g_moveVtable[2] = reinterpret_cast<uint32_t>(&MoveSlot2_Hsm);
    g_moveVtable[3] = reinterpret_cast<uint32_t>(&MoveSlot3_Build);
    g_moveVtable[4] = reinterpret_cast<uint32_t>(&MoveSlot4_Accept);
    g_moveVtable[5] = reinterpret_cast<uint32_t>(&MoveSlot5_Begin);
    g_moveVtable[6] = reinterpret_cast<uint32_t>(&MoveSlot6_Done);
    g_moveVtable[7] = reinterpret_cast<uint32_t>(&MoveSlot7_End);
}

// X360 sub_826EA478(fm, 32) <-> PC sub_7DE130.
static bool StartShapeShiftMove(uint32_t fm) {
    if (g_moveObj) { Log("[ss] StartMove(32): a ShapeShift move (%08x) is already live -- ignored", g_moveObj); return false; }
    if (!Bind(fm)) {
        Log("[ss] StartMove(32): Init refused at '%s' -- move destroyed, as sub_7DE130 does", g_bindWhy);
        memset(&m, 0, sizeof(m));
        return false;
    }
    BuildMoveVtable();
    const uint32_t obj = EngineAllocMove(16);
    if (!obj) { Log("[ss] StartMove(32): engine allocator returned nothing"); memset(&m, 0, sizeof(m)); return false; }
    WrU32(obj, reinterpret_cast<uint32_t>(g_moveVtable));
    WrU32(obj + 4, 0);
    WrU8(obj + 8, 0);
    MoveSlot1_Init(obj, 0, fm);
    g_moveObj = obj;
    g_moveRunning = false;
    g_movePendingT = SafetyMs();
    WrU32(fm + FM_PENDING_MOVE, obj);
    WrU32(fm + FM_PENDING_TYPE, MOVE_TYPE_SHAPESHIFT);
    Log("[ss] StartMove(fightMgr, 32): move %08x pending -- sub_826EA478", obj);
    return true;
}

// X360 sub_8272B280 -- controller slot 113. ctrl = duel + 104 on both builds.
static void ControllerSlot113(uint32_t ctrl) {
    if (!ctrl) { Log("[ss] slot 113: no controller"); return; }
    const uint32_t duel = ctrl - 104;
    uint32_t cur = 0;
    RdU32(duel + 140, &cur);                                        // X360 duel+144
    if (cur != DUEL_SUBSTATE_SHAPESHIFT) {
        WrU32(duel + 144, cur);                                     // previous
        WrU32(duel + 140, DUEL_SUBSTATE_SHAPESHIFT);
        // [S2] sub_808560(FM+1932, duel+148, 26) not called
    }
    // X360 `controller+20 = 1` is duel+124: the duel's DONE flag, the same byte the Death enter sets
    // (X360 sub_8272DBA0 `+124 = 1` <-> PC sub_8139D0 `+120 = 1`). With it set, the duel's exit
    // (sub_8271FBF8 <-> PC sub_802230, `if (!duel+120) sub_7F4B80`) does not run the fight-over handler
    // when the Warrior is released. Skipping it (2026-09-13 build a..f) let that handler set the
    // fight-over bit, and the fight state's exit test then ended the move before the Hunter respawn.
    WrU8(duel + 120, 1);
    Log("[ss] slot 113 (sub_8272B280): duel %08x sub-state %u -> 26, done flag +120 = 1, StartMove(32)", duel, cur);
    if (const uint32_t fm = FightManager()) StartShapeShiftMove(fm);
}

// =============================================================================================
// Hook 1 -- X360 sub_825F9E40's DLC branch, in front of PC sub_68FBA0.
// =============================================================================================
static bool StruggleIsShapeShiftWin(uint32_t st) {
    if (!FmByte(FMB_IS_SHAPESHIFTER)) return false;
    uint32_t a = 0, w = 0, type = 0, fmp = 0;
    float prog = 0.0f;
    RdU32(st + 12, &a); RdU32(st + 20, &w);
    if (a != w) return false;
    if (!RdF32(st + 44, &prog) || !(prog >= 1.0f)) return false;
    if (!RdU32(st + 112, &type) || type != 2) return false;
    RdU32(st + 4, &fmp);
    uint32_t entB = 0;
    __try { entB = GetDuellistB(fmp ? fmp : FightManager()); } __except (EXCEPTION_EXECUTE_HANDLER) { entB = 0; }
    return SubtypeRaw(entB) == 9;
}

extern "C" bool __cdecl SsStruggleComplete(uint32_t st) {
    if (!StruggleIsShapeShiftWin(st)) return false;
    uint32_t vt = 0, f48 = 0, f52 = 0;
    RdU32(st, &vt); RdU32(vt + 48, &f48); RdU32(vt + 52, &f52);
    if (f48) Call1(f48, st, 0);
    if (f52) Call0(f52, st);
    WrU8(st + 8, 1);
    WrU8(st + 108, 1);
    uint32_t defRec = 0, ctrl = 0;
    RdU32(st + 16, &defRec);
    if (defRec) RdU32(defRec + REC_CONTROLLER, &ctrl);
    Log("[ss] STRUGGLE won against a shapeshifter (sub_825F9E40 DLC branch): defender record %08x", defRec);
    ControllerSlot113(ctrl);
    SetFmByte(FMB_SHIFT_PENDING, 1);
    return true;
}

static uintptr_t g_resume68FBA8 = EXE(0x0068FBA8);
static uintptr_t g_addr7CC960  = EXE(0x007CC960);
__declspec(naked) static void Hook68FBA0() {
    __asm {
        push ecx
        push ecx
        call SsStruggleComplete
        add  esp, 4
        pop  ecx
        test al, al
        jz   original
        retn
    original:
        push esi                               ; displaced: 56
        mov  esi, ecx                          ; displaced: 8B F1
        call dword ptr [g_addr7CC960]          ; displaced: E8 -> sub_7CC960
        jmp  dword ptr [g_resume68FBA8]
    }
}

// =============================================================================================
// Hook 2 -- X360 sub_82635B30's skip, at PC sub_6BC6D0's two DuelEvent calls (>= 1.0 branch).
// =============================================================================================
extern "C" bool __cdecl SsStruggleEndSkip(uint32_t st) {
    const bool skip = StruggleIsShapeShiftWin(st);
    if (skip) Log("[ss] STRUGGLE end: shapeshifter case -- the finishing DuelEvent is not sent (sub_82635B30)");
    return skip;
}

static uintptr_t g_addr7E8290 = EXE(0x007E8290);
__declspec(naked) static void HookStruggleEndEvent() {
    __asm {
        pushad
        push esi
        call SsStruggleEndSkip
        add  esp, 4
        test al, al
        popad
        jnz  skip
        jmp  dword ptr [g_addr7E8290]
    skip:
        retn 10h
    }
}

// =============================================================================================
// Hook 3 -- X360 sub_82730DC0 replaces PC sub_816A40 (thiscall(fm, event), retn 4).
// =============================================================================================
extern "C" void __fastcall SsFmEnemyEvent(uint32_t fm, uint32_t, uint32_t ev) {
    uint32_t state = 0; RdU32(fm + FM_STATE, &state);
    const bool v5 = state == 1 || (FmByte(FMB_IS_SHAPESHIFTER) && state == 4) || state == 0;
    const uint32_t arena = RefAt(fm + FM_ARENA_REF);
    if (!v5 || !arena) return;
    if (!RefAt(Call0(PC_ARENA_CURRENT, arena))) return;
    const uint32_t v9 = RefAt(ev + 16);
    if (!v9) return;
    const uint32_t v11 = RefAt(v9 + SPAWNER_TARGET);
    if (!v11) return;
    const uint32_t sp = Call0(PC_SPAWNER_CAST, RefAt(Call0(PC_ARENA_CURRENT, arena)));
    if (!sp) return;
    const uint32_t spTarget = RefAt(sp + SPAWNER_TARGET);
    if (!spTarget) return;
    if (Call0(PC_KEY_OF, v11) != Call0(PC_KEY_OF, spTarget)) return;
    if (RefAt(fm + FM_RECORD_A) &&
        static_cast<uint8_t>(Call2(PC_FM_PARTICIPANTS, fm, arena, fm + FM_PAIR_REC))) {
        uint32_t s2 = 0; RdU32(fm + FM_STATE, &s2);
        if (s2 == 1) WrU32(fm + FM_STATE, 3);
    } else {
        Call0(PC_FM_RESET, fm);
    }
}

// =============================================================================================
// Hook 4 -- X360 sub_82730F88's FM[2978] write, around PC sub_816B30 (thiscall(fm, event), retn 4).
// =============================================================================================
static uintptr_t g_resume816B39 = EXE(0x00816B39);
__declspec(naked) static void Tramp816B30() {
    __asm {
        push esi                               ; displaced: 56
        push edi                               ; displaced: 57
        mov  edi, [esp+0Ch]                    ; displaced: 8B 7C 24 0C
        mov  eax, [edi+14h]                    ; displaced: 8B 47 14
        jmp  dword ptr [g_resume816B39]
    }
}

extern "C" void __fastcall SsTriggerStart(uint32_t fm, uint32_t, uint32_t ev) {
    bool arenaOk = false;
    uint32_t stateBefore = 0;
    RdU32(fm + FM_STATE, &stateBefore);
    uint32_t r = 0;
    if (RdU32(ev + 20, &r)) {
        const uint32_t obj = Resolve(r);
        if (obj) {
            const uint32_t arena = Call1(PC_CAST, obj, Call0(PC_ARENA_TYPE, 0));
            uint8_t act82 = 0;
            arenaOk = arena && static_cast<uint8_t>(Call0(PC_ARENA_ACTIVE, arena)) && stateBefore != 0 &&
                      RdU8(arena + ARENA_ACTIVE82, &act82) && act82;
        }
    }
    __try { reinterpret_cast<void (__thiscall*)(uint32_t, uint32_t)>(&Tramp816B30)(fm, ev); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[ss] sub_816B30 FAULTED %08X", GetExceptionCode()); }
    uint32_t stateAfter = 0;
    RdU32(fm + FM_STATE, &stateAfter);
    // X360 writes +2978 before the participant test; that test's failure path resets the fight
    // (sub_82730790 clears +2978 again). The surviving outcomes are state 4, or state 2 left as is.
    if (arenaOk && (stateAfter == 4 || stateBefore == 2)) {
        const uint8_t v = (g_host && g_host->DlcWorldLoaded && g_host->DlcWorldLoaded()) ? 1 : 0;
        SetFmByte(FMB_DLC_WORLD, v);
        Log("[ss] trigger start (sub_816B30 / X360 sub_82730F88): fightMgr+2978 = %u [S5]", v);
    }
}

// =============================================================================================
// Hook 5 -- X360 sub_826CE1B8's record-B guard, in front of PC sub_7CD080.
//
// The fight manager's update ends every frame in PC sub_7CD080 / X360 sub_826CE1B8, which reads
// record B's entity and hands it straight to sub_86A820 / sub_821C12D8. X360 has one test PC does not:
//
//     v4 = clamp(4 * g[+20] / g[+24] + 1, override FM[+2752], max 4)
//     if (!FM[+1807]) { FM[+3000] = v4; return; }      // record B (+944) + 863: not live
//
// ShapeShift's release (sub_82704C08) empties record B until the Hunter spawns, and during that window
// PC's version dereferenced a null entity (sub_86A820(0), crash, 2026-09-13 dumps 22452 and 22224).
// PC offsets: +2996 -> +0x87C (qword +0x878), +2752 -> +0x790, +1807 -> +0x4FA (record B +0x25A),
// +3000 -> +0x880; g = *dword_F37F64 (X360 dword_82E09508), +0x14 / +0x18 on both.
// =============================================================================================
static uintptr_t g_resume7CD086 = EXE(0x007CD086);
__declspec(naked) static void Tramp7CD080() {
    __asm {
        sub  esp, 10h                          ; displaced: 83 EC 10
        push ebp                               ; displaced: 55
        mov  ebp, ecx                          ; displaced: 8B E9
        jmp  dword ptr [g_resume7CD086]
    }
}

extern "C" int __fastcall SsFmRatingUpdate(uint32_t fm, uint32_t) {
    uint32_t lo = 0, hi = 0, g = 0, num = 0, den = 0, ovr = 0;
    RdU32(fm + 0x878, &lo); RdU32(fm + 0x87C, &hi);
    RdU32(EXE(0x00F37F64), &g);
    if ((lo | hi) && g && RdU32(g + 0x18, &den) && den) {
        RdU32(g + 0x14, &num);
        int32_t v4 = static_cast<int32_t>((4 * num) / den + 1);
        RdU32(fm + 0x790, &ovr);
        if (ovr) v4 = static_cast<int32_t>(ovr);
        if (v4 > 4) v4 = 4;
        uint8_t liveB = 0;
        RdU8(fm + 0x4FA, &liveB);
        if (!liveB) {
            WrU32(fm + 0x880, static_cast<uint32_t>(v4));
            return v4;
        }
    }
    return reinterpret_cast<int (__thiscall*)(uint32_t)>(&Tramp7CD080)(fm);
}

// =============================================================================================
// Hook 6 -- [S10] the fight-over handler with record B empty. PC sub_7E8310 <-> X360 sub_82704750.
//
// Both builds run this once (bit 0 of FM+1924 / +2740) when the fight manager reaches state 0: DuelEvent
// 18 to duellist A, duellist B and the two helper handles, clear the +0x878 qword, and if record B's
// entity is not a {2,0,0}-channel sub-type 8/10/15/16/17 count it into F37F64+0x14. Neither build
// null-checks record B's entity before that last block.
//
// On console the handler has fired before ShapeShift's release empties record B. On PC the Warrior's
// duel exits one frame after the release (sub_802230 <- X360 sub_8271FBF8, `if (!duel+120)
// sub_7F4B80`), so the handler runs with record B already empty and faulted reading entity+0xC4
// (2026-09-13 dump 24500). Only in that exact case this reproduces the function minus the record-B
// block; every other call runs PC's original untouched.
// =============================================================================================
static uintptr_t g_resume7E8315 = EXE(0x007E8315);
__declspec(naked) static void Tramp7E8310() {
    __asm {
        sub  esp, 1Ch                          ; displaced: 83 EC 1C
        push ebx                               ; displaced: 53
        push esi                               ; displaced: 56
        jmp  dword ptr [g_resume7E8315]
    }
}

static void SendDuelEvent18(uint32_t ent) {
    if (!ent) return;
    __try {
        const uint32_t ev = reinterpret_cast<uint32_t (__cdecl*)()>(EXE(0x006ACA10))();
        if (!ev) return;
        *reinterpret_cast<uint32_t*>(ev + 0x14) = 18;
        *reinterpret_cast<float*>(ev + 0x18) = 0.0f;
        *reinterpret_cast<uint32_t*>(ev + 0x1C) = 0;
        reinterpret_cast<void (__thiscall*)(uint32_t, uint32_t)>(EXE(0x00847690))(ev, ent);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[ss] [S10] DuelEvent 18 to %08x FAULTED %08X", ent, GetExceptionCode());
    }
}

static void HelperEvent18(uint32_t fm, uint32_t off) {
    uint32_t p = 0, ref = 0;
    if (!RdU32(fm + off, &p) || !p || !RdU32(p, &ref) || !Resolve(ref)) return;
    const uint32_t ent = Call0(EXE(0x00482DB0), p);
    if (ent) FireDuelEvent(18, ent, 0, 0);
}

extern "C" void __fastcall SsFightOver(uint32_t fm, uint32_t, uint32_t a2) {
    uint32_t state = 0, done = 0;
    RdU32(fm + FM_STATE, &state);
    RdU32(fm + 0x784, &done);
    if (state != 0 || !(a2 & 1) || (done & 1) || RefAt(fm + FM_PAIR_REC)) {
        reinterpret_cast<void (__thiscall*)(uint32_t, uint32_t)>(&Tramp7E8310)(fm, a2);
        return;
    }
    SendDuelEvent18(RefAt(fm + FM_RECORD_A));
    HelperEvent18(fm, 0x28C);
    HelperEvent18(fm, 0x4EC);
    WrU32(fm + 0x878, 0);
    WrU32(fm + 0x87C, 0);
    WrU32(fm + 0x784, a2);
    Log("[ss] [S10] fight-over handler (sub_7E8310) ran with record B empty -- record-B block skipped");
    StackTrace("fight-over [S10]");
}

// =============================================================================================
// Hook 7 -- X360 sub_826DBB98 (the fight state's exit test) over PC sub_7D5690.
//
// While the fight-over bit is clear, both builds end the fight state when a duellist slot is empty or
// dead. X360 adds `&& !FM[+1806]` to the two record-B tests, so a record B that is being replaced does
// not end the fight. Without it PC left the fight state the frame the Warrior was released, which
// exits the running-move state and ended ShapeShift in UNLOAD (2026-09-13, "ended in phase 2").
// The bit-set branch is PC's original.
// =============================================================================================
static uintptr_t g_resume7D569A = EXE(0x007D569A);
__declspec(naked) static void Tramp7D5690() {
    __asm {
        sub  esp, 0Ch                          ; displaced: 83 EC 0C
        test byte ptr [ecx+784h], 1            ; displaced: F6 81 84 07 00 00 01
        jmp  dword ptr [g_resume7D569A]        ; 7D569A is the jz on this test
    }
}

static bool SlotDeadAndIdle(uint32_t fm, uint32_t off) {   // v && !v[+836 ctrl] && v[+863 live]
    uint32_t v = 0, ctrl = 0;
    if (!RdU32(fm + off, &v) || !v) return false;
    RdU32(v + REC_CONTROLLER, &ctrl);
    return !ctrl && RecLive(v);
}

static bool SsFightExitTestImpl(uint32_t fm);
extern "C" bool __fastcall SsFightExitTest(uint32_t fm, uint32_t) {
    const bool r = SsFightExitTestImpl(fm);
    if (r && (g_replacingB || g_moveRunning)) {
        static int n = 0;
        if (n++ < 6) {
            uint32_t bits = 0, c644 = 0, c1252 = 0;
            RdU32(fm + 0x784, &bits); RdU32(fm + 0x284, &c644); RdU32(fm + 0x4E4, &c1252);
            Log("[ss] fight-state exit test (sub_7D5690) says EXIT while the move runs: bits=%08x +0x284=%08x "
                "+0x4E4=%08x replacing=%d", bits, c644, c1252, (int)g_replacingB);
            StackTrace("exit test");
        }
    }
    return r;
}
static bool SsFightExitTestImpl(uint32_t fm) {
    uint32_t bits = 0;
    RdU32(fm + 0x784, &bits);
    if (bits & 1)
        return static_cast<uint8_t>(reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(&Tramp7D5690)(fm)) != 0;
    uint32_t v1 = 0, v1252 = 0;
    RdU32(fm + 0x284, &v1);                             // X360 +900
    RdU32(fm + 0x4E4, &v1252);                          // X360 +1780
    uint8_t liveA = 0, liveB = 0;
    RdU8(fm + 0x29A, &liveA);                           // X360 +927
    RdU8(fm + 0x4FA, &liveB);                           // X360 +1807
    if (!v1 && liveA) return true;
    if (!v1252 && liveB && !g_replacingB) return true;
    if (!RefAt(fm + FM_PAIR_REC) && !g_replacingB) return true;
    if (SlotDeadAndIdle(fm, 0x28C)) return true;        // X360 +912
    if (SlotDeadAndIdle(fm, 0x4EC)) return true;        // X360 +1792
    return false;
}

// =============================================================================================
// Hook 8 -- X360 sub_82746F08's record-B arrival test, in front of PC sub_7D160 -> sub_82D160.
//
//     X360:  if ((!FM[+1805] || FM[+1806]) && !FM[+1807] && sub_826DB9A0(FM, FM+944, 0)) sub_82746980(FM)
//     PC:    if ( !FM[+1273]              && !FM[+1274] && sub_7D5550(FM+672, 0))       sub_82CD30(FM)
//
// The release's record reset leaves +1273 (record B +601, X360 +861) at 1, so on PC the new enemy could
// never join. Only the case PC's own test rejects is run here, before PC's function.
// X360 sub_82746980 also sends DuelEvent 72 when StartWithClash (FM+2981) is set and clears it: 72 is
// console-only ([S4]); the byte is cleared.
// =============================================================================================
static uintptr_t g_resume82D16A = EXE(0x0082D16A);
__declspec(naked) static void Tramp82D160() {
    __asm {
        push esi                               ; displaced: 56
        mov  esi, ecx                          ; displaced: 8B F1
        cmp  byte ptr [esi+299h], 0            ; displaced: 80 BE 99 02 00 00 00
        jmp  dword ptr [g_resume82D16A]        ; 82D16A is the jnz on this compare
    }
}

extern "C" void __fastcall SsFightUpdate(uint32_t fm, uint32_t) {
    if (g_replacingB) {
        uint8_t b1273 = 0, liveB = 0;
        RdU8(fm + 0x4F9, &b1273);
        RdU8(fm + 0x4FA, &liveB);
        if (b1273 && !liveB) {
            bool arrived = false;
            __try {
                arrived = reinterpret_cast<bool (__stdcall*)(uint32_t, int)>(EXE(0x007D5550))(fm + FM_PAIR_REC, 0);
            } __except (EXCEPTION_EXECUTE_HANDLER) { arrived = false; }
            if (arrived) {
                Log("[ss] record B arrival while replacing (X360 sub_82746F08) -> sub_82CD30: the new enemy joins");
                Call0(EXE(0x0082CD30), fm);
                if (RefAt(fm + FM_PAIR_REC) && FmByte(FMB_START_WITH_CLASH)) {
                    Log("[ss] [S4] StartWithClash: DuelEvent 72 to the new enemy not sent -- console-only");
                    SetFmByte(FMB_START_WITH_CLASH, 0);
                }
            }
        }
    }
    __try { reinterpret_cast<void (__thiscall*)(uint32_t)>(&Tramp82D160)(fm); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[ss] sub_82D160 FAULTED %08X", GetExceptionCode()); }
}

// =============================================================================================
// Duel facing update -- PC sub_7E0020 <- X360 sub_826ED480
//
//   X360:  if (d+720 && d+112 && !d+721 && !sub_826CED58(FM, d+108) && (!FM[2978] || !FM[2985])) face
//   PC:    if (d+720 && d+112 && !d+721 && !sub_7CD900(FM, d+108))                            face
//
// The per-frame "turn to face the opponent" of every duel state. Console stops it from the struggle
// win (FM+2985 set in sub_825F9E40) until UNLOAD exit clears the byte, so the ShapeShift actions play
// from where the struggle left the actors. [S11] the DLC test is made first: the tests before it
// only read (sub_7CD900 is a lookup), so skipping them changes nothing.
// =============================================================================================
static uintptr_t g_resume7E0029 = EXE(0x007E0029);
__declspec(naked) static void Tramp7E0020() {
    __asm {
        push ebp                               ; displaced: 55
        mov  ebp, esp                          ; displaced: 8B EC
        and  esp, 0FFFFFFF0h                   ; displaced: 83 E4 F0
        sub  esp, 24h                          ; displaced: 83 EC 24
        jmp  dword ptr [g_resume7E0029]
    }
}

extern "C" void __fastcall SsDuelFace(uint32_t duel, uint32_t) {
    if (FmByte(FMB_DLC_WORLD) && FmByte(FMB_SHIFT_PENDING)) return;
    __try { reinterpret_cast<void (__thiscall*)(uint32_t)>(&Tramp7E0020)(duel); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[ss] sub_7E0020 FAULTED %08X", GetExceptionCode()); }
}

// =============================================================================================
// Enemy health bar -- PC sub_7D1380 <- X360 sub_826D50E0
//
//   X360:  keep = !FM[52] && sub_827E5A20() (FM[1806], record B being replaced) && !(FM[2740] & 1)
//          if (!keep && (!recB || FM[52] || !recB+856 || FM[2740]&1 || FM[2861])) return 0
//          ...every health read is "keep ? a1+28 (the last shown value) : recB+856 vt[20]"
//   PC:    only the second line.
//
// So on console the bar never drops while the Warrior is swapped for the Hunter. [S12] PC's body is
// kept: in the keep case edi (record B) is pointed at a stand-in record whose health object answers
// vt[20] with this+80 (X360 a1+28), and execution resumes past the record-B tests at 7D1435.
// =============================================================================================
static uint32_t g_hudThis = 0;
static uint8_t __fastcall FakeHudHealthPct(uint32_t, uint32_t) {
    uint8_t v = 0;
    RdU8(g_hudThis + 80, &v);
    return v;
}
static void*   g_fakeHudHealthVt[6] = { nullptr, nullptr, nullptr, nullptr, nullptr, &FakeHudHealthPct };
static void**  g_fakeHudHealth = g_fakeHudHealthVt;     // object: first dword = vtable
static uint8_t g_fakeHudRec[0x258] = {};                // +0x254 = &g_fakeHudHealth (InstallHooks)

static uintptr_t g_resume7D1400 = EXE(0x007D1400);
static uintptr_t g_resume7D1414 = EXE(0x007D1414);
static uintptr_t g_resume7D1435 = EXE(0x007D1435);
static const uintptr_t kExeF38130 = EXE(0x00F38130);
__declspec(naked) static void Hook7D140B() {
    __asm {
        mov  eax, kExeF38130
        mov  eax, dword ptr [eax]
        cmp  dword ptr [eax+34h], 0            ; FM state
        jnz  pc_tests
        cmp  byte ptr [g_replacingB], 0        ; X360 FM+1806
        jz   pc_tests
        test byte ptr [eax+784h], 1            ; fight-over bit
        jnz  pc_tests
        mov  dword ptr [g_hudThis], esi
        mov  edi, offset g_fakeHudRec
        jmp  dword ptr [g_resume7D1435]
    pc_tests:
        test edi, edi                          ; displaced: 85 FF
        jz   bail                              ; displaced: 74 F1
        jmp  dword ptr [g_resume7D1414]        ; displaced mov eax,[F38130] is done above
    bail:
        jmp  dword ptr [g_resume7D1400]
    }
}

// =============================================================================================
// Duel-state enter -- PC sub_82D2E0 <- X360 sub_82747740 (the "%s Duel State" / "GoDuel Sate" enter)
//
//   X360:  ... sub_826CD778(FM, duel+20 entity, sub_826CDC00(FM, entity, 0)->+862) ...
//   PC:    no such call.
//
// Console hands every duel, as it enters, its record's "being replaced" byte through sub_826CD778
// (PC sub_7CC970: the entity flag + its AI component entries). It is 0 for every duel but the one
// that joins record B during a ShapeShift, so the Hunter starts flagged and UNLOAD exit
// (sub_827F45F0, ported) clears it again. [S13] the call is made after PC's body rather than before
// its state-name registration -- the two share no data. The entity is the one PC's body itself
// resolves: *(holder->vt[100]() + 4) with holder = *(duel+72).
// =============================================================================================
static uintptr_t g_resume82D2E7 = EXE(0x0082D2E7);
__declspec(naked) static void Tramp82D2E0() {
    __asm {
        sub  esp, 8                            ; displaced: 83 EC 08
        push esi                               ; displaced: 56
        push edi                               ; displaced: 57
        mov  esi, ecx                          ; displaced: 8B F1
        jmp  dword ptr [g_resume82D2E7]
    }
}

extern "C" uint32_t __fastcall SsDuelEnter(uint32_t duel, uint32_t) {
    uint32_t r = 0;
    __try { r = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(&Tramp82D2E0)(duel); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[ss] sub_82D2E0 FAULTED %08X", GetExceptionCode()); return 0; }
    uint32_t holder = 0, ent = 0;
    if (RdU32(duel + 72, &holder) && holder) {
        uint32_t vt = 0, fn = 0;
        if (RdU32(holder, &vt) && RdU32(vt + 100, &fn) && fn) {
            const uint32_t o = Call0(fn, holder);
            if (o) RdU32(o + 4, &ent);
        }
    }
    const uint32_t fm = FightManager();
    if (!ent || !fm) return r;
    uint32_t rec = 0;
    __try { rec = GetRecord(fm, ent, 0); } __except (EXCEPTION_EXECUTE_HANDLER) { rec = 0; }
    const int flag = (g_replacingB && rec && rec == fm + FM_PAIR_REC) ? 1 : 0;   // X360 rec+862
    __try { ElikaSetRaw(ent, flag); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (flag)
        Log("[ss] duel enter (sub_82D2E0 <- X360 sub_82747740): entity %08x joins record B while it is "
            "being replaced -> sub_7CC970(entity, 1) [S13]", ent);
    return r;
}

// =============================================================================================
// [S14] GoDuel state enter -- the REAL twin of X360 sub_82747740 is PC sub_82D7C0 (same "GoDuel Sate"
// registration, same sub-state switch on +396), not sub_82D2E0 as [S13] assumed.
//
//   X360 sub_82747740 tail: sub_826CD778(FM, entity(+20), sub_826CDC00(FM, entity, 0)->+862)
//   PC   sub_82D7C0 tail:   0x82D8F6 push 0 / sub_86A870(entity) ... push 0 / sub_72ED40(comp)
//
// PC hardcodes 0 because its record has no +862 byte. The 2026-09-15 [ss] HUNTER trace proved the
// effect: NPCSpawner slot 48 sets the Hunter's entity +104 bit 5 at spawn (+104 = 7540943f), and this
// enter clears it 30 ms later at record-B arrival (7540941f); he then sits in duel sub-state 0 through
// his whole intro beside the FX until UNLOAD exit snaps him in. Console keeps the bit while record B
// is being replaced. The jmp at 0x82D8F6 replaces exactly that block with the PC twin of
// sub_826CD778 -- sub_7CC970(entity, flag), which performs the same two calls -- and resumes at
// 0x82D923. The flag is X360's +862 (kept here as g_replacingB for record B): 0 for every other duel,
// so every other GoDuel enter, the Mourning King fight included, still passes 0 exactly as before.
// =============================================================================================
static uintptr_t g_sub7CC970    = EXE(0x007CC970);
static uintptr_t g_resume82D923 = EXE(0x0082D923);
extern "C" uint32_t __cdecl SsGoDuelFlag(uint32_t ent) {
    const uint32_t fm = FightManager();
    if (!ent || !fm || !g_replacingB) return 0;
    uint32_t rec = 0;
    __try { rec = GetRecord(fm, ent, 0); } __except (EXCEPTION_EXECUTE_HANDLER) { rec = 0; }
    uint32_t flag = (rec && rec == fm + FM_PAIR_REC) ? 1 : 0;   // X360 record +862
    if (flag && g_riseActive) {                                  // [D17]: place him, leave him visible
        alignas(16) float p[4] = { m.pos[0], m.pos[1], m.pos[2], m.pos[3] };
        alignas(16) float ax[4] = { m.axis[0], m.axis[1], m.axis[2], m.axis[3] };
        alignas(16) float up[4] = { 0.0f, 0.0f, 1.0f, 0.0f };
        Call1(PC_SET_POS, ent, reinterpret_cast<uint32_t>(&p[0]));
        Call2(PC_SET_BASIS, ent, reinterpret_cast<uint32_t>(&ax[0]), reinterpret_cast<uint32_t>(&up[0]));
        Log("[ss] [D17] GoDuel enter: Hunter %08x placed on the Warrior's spot %.2f %.2f %.2f and left visible "
            "before his intro plays", ent, m.pos[0], m.pos[1], m.pos[2]);
        g_riseUsed = true;
        return 0;
    }
    if (flag)
        Log("[ss] GoDuel enter (sub_82D7C0 <- X360 sub_82747740): entity %08x joins record B while it is "
            "being replaced -> sub_7CC970(entity, 1) [S14]", ent);
    return flag;
}
__declspec(naked) static void Hook82D8F6() {
    __asm {
        push edi                               ; entity (= [esi+14h], already null-checked at EXE(0x82D8F4))
        call SsGoDuelFlag
        add  esp, 4
        push eax                               ; flag  (X360 record +862)
        push edi                               ; entity
        call dword ptr [g_sub7CC970]           ; stdcall: sub_86A870(ent, flag) + comp sub_72ED40(flag)
        jmp  dword ptr [g_resume82D923]
    }
}

// =============================================================================================
// Shapeshifter revert: the Hunter turns back into the Warrior.
//
// A. Timer -- X360 sub_826E5550(goal), a link in the NPC decision chain sub_8273E540 between
//    sub_82719B48 and sub_826CB508 (PC chain loc_824440: sub_806230 then sub_7D33A0). Per goal:
//    first call arms start = now, end = now + A * 30000 (A = addon[diff].f0, seconds); once expired,
//    with the duel in sub-state 6/7 and the pair farther apart than B (addon[diff].f4), slot 112
//    (sub_826D1230) gates slot 113 = ControllerSlot113. Returns 1 once expired+in range even when
//    112 refuses, which ends the chain for that tick.
// B. Event 27 -- X360 sub_82742D28 case 27 (health/regen recompute), tail: timer reset + slot 113.
//    PC twin sub_8290A0 case 0x1B.
// Both require the GoDuelDataAddon (dinput8 host, ABI 2), FM IsShapeShifter and sub-type != 9.
// PC lacks controller slots 112/113; both are implemented here. The goal layout matches X360
// (+20 entity, +948 controller). The timer lives in a side table (PC goal has no +1944..+1960).
// cfg DLC_NO_SS_REVERT disables both.
// =============================================================================================
enum : uint32_t { GOAL_ENTITY = 20, GOAL_CTRL = 948, FM_DIFFICULTY = 0x880, SUBTYPE_BIG_DEFENSE = 9 };
struct RevertTimer { uint32_t goal; uint64_t start, end; };
static RevertTimer g_revert[8] = {};
static bool g_noRevert = false;

static RevertTimer& RevertFor(uint32_t goal) {
    for (auto& r : g_revert) if (r.goal == goal) return r;
    for (auto& r : g_revert) if (!r.goal) { r.goal = goal; r.start = r.end = 0; return r; }
    static int next = 0;
    RevertTimer& r = g_revert[next++ & 7];
    r.goal = goal; r.start = r.end = 0;
    return r;
}

static uint8_t* RevertAddon(uint32_t goal, uint32_t* entOut) {
    uint32_t ent = 0;
    if (!RdU32(goal + GOAL_ENTITY, &ent) || !ent) return nullptr;
    if (entOut) *entOut = ent;
    if (!g_host || g_host->size < sizeof(ShapeShiftHost) || !g_host->DuelAddonFor) return nullptr;
    return g_host->DuelAddonFor(ent);
}

static uint32_t CtrlSubState(uint32_t ctrl) { uint32_t v = 0; RdU32(ctrl - 104 + 140, &v); return v; }

// X360 sub_826D1230 -- controller slot 112.
static bool ControllerSlot112(uint32_t ctrl, uint32_t fm) {
    uint32_t link = 0, runT = 1, penT = 1;
    RdU32(ctrl + 12, &link);                                          // X360 ctrl+16 (unverified twin)
    RdU32(fm + FM_RUNNING_TYPE, &runT); RdU32(fm + FM_PENDING_TYPE, &penT);
    const uint32_t sub = CtrlSubState(ctrl);
    const bool ok = (sub == 6 || sub == 7) && runT == 0 && penT == 0;
    static bool warned = false;
    if (!link && !warned && (warned = true)) Log("[ss] REVERT slot 112: ctrl+12 is null (X360 ctrl+16 twin unverified) -- not gating on it");
    return ok;
}

// X360 sub_826E5550. Returns true = stop the decision chain.
static bool __fastcall SsRevertTimer(uint32_t goal) {
    if (g_noRevert || !goal || !FmByte(FMB_IS_SHAPESHIFTER)) return false;
    __try {
        uint32_t ent = 0;
        uint8_t* addon = RevertAddon(goal, &ent);
        if (!addon || SubtypeRaw(ent) == SUBTYPE_BIG_DEFENSE) return false;
        const uint32_t fm = FightManager();
        if (!fm) return false;
        uint32_t diff = 0;
        RdU32(fm + FM_DIFFICULTY, &diff);
        if (diff > 4) diff = 0;
        const float a = *reinterpret_cast<float*>(addon + 52 * diff + 4);
        const float b = *reinterpret_cast<float*>(addon + 52 * diff + 8);
        const uint64_t now = PausableClock();
        RevertTimer& t = RevertFor(goal);
        if (t.end == t.start) {
            t.start = now;
            t.end = now + static_cast<uint64_t>(a > 0.0f ? a * 30000.0f : 0.0f);
            Log("[ss] REVERT timer armed: goal %08x diff %u, %.1f s, min distance %.2f", goal, diff, a, b);
            return false;
        }
        if (now < t.end) return false;
        uint32_t ctrl = 0;
        RdU32(goal + GOAL_CTRL, &ctrl);
        if (!ctrl) return false;
        const uint32_t sub = CtrlSubState(ctrl);
        if (sub != 6 && sub != 7) return false;
        float d2 = 0.0f;
        RdF32(fm + FM_PAIRDISTSQ, &d2);
        if (d2 < b * b) return false;
        if (ControllerSlot112(ctrl, fm)) {
            t.start = t.end = now;
            Log("[ss] REVERT (timer): goal %08x, dist^2 %.2f -> slot 113", goal, d2);
            ControllerSlot113(ctrl);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[ss] REVERT timer faulted; skipped");
        return false;
    }
}

// X360 sub_82742D28 case 27 tail.
static void __cdecl SsRevertOnEvent27(uint32_t goal) {
    if (g_noRevert || !goal || !FmByte(FMB_IS_SHAPESHIFTER)) return;
    __try {
        uint32_t ent = 0, ctrl = 0;
        RdU32(goal + GOAL_CTRL, &ctrl);
        if (!ctrl || !RdU32(goal + GOAL_ENTITY, &ent) || !ent || SubtypeRaw(ent) == SUBTYPE_BIG_DEFENSE) return;
        RevertTimer& t = RevertFor(goal);
        t.start = t.end = PausableClock();
        Log("[ss] REVERT (event 27): goal %08x -> slot 113", goal);
        ControllerSlot113(ctrl);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[ss] REVERT event 27 faulted; skipped");
    }
}

// 0x8244A7: `call sub_7D33A0` (ecx = esi = goal) in the decision chain. al = 1 -> caller returns 1.
static const uint32_t g_sub7D33A0 = EXE(0x007D33A0);
__declspec(naked) void HookRevertChain() {
    __asm {
        push ecx
        call SsRevertTimer                  ; fastcall(ecx = goal)
        pop  ecx
        test al, al
        jz   chain
        mov  al, 1
        ret
    chain:
        jmp  dword ptr [g_sub7D33A0]
    }
}

// 0x82930E: `mov byte ptr [esi+5B8h], 1` (7 bytes) at the end of sub_8290A0 case 0x1B.
static const uint32_t g_resume829315 = EXE(0x00829315);
__declspec(naked) void HookRevertEvent27() {
    __asm {
        mov  byte ptr [esi+5B8h], 1
        pushad
        push esi
        call SsRevertOnEvent27
        add  esp, 4
        popad
        jmp  dword ptr [g_resume829315]
    }
}

// =============================================================================================
// Patching
// =============================================================================================
struct Patch { uint32_t at; uint8_t saved[16]; uint32_t n; bool on; };
static Patch g_patches[32] = {};
static int   g_patchN = 0;

static bool WriteCode(uint32_t at, const uint8_t* bytes, uint32_t n) {
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(at), n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(reinterpret_cast<void*>(at), bytes, n);
    VirtualProtect(reinterpret_cast<void*>(at), n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), n);
    return true;
}

static bool PatchBranch(uint8_t op, uint32_t at, const uint8_t* want, uint32_t wantN, void* target,
                        const char* what) {
    if (IsBadReadPtr(reinterpret_cast<void*>(at), wantN) || memcmp(reinterpret_cast<void*>(at), want, wantN) != 0) {
        Log("[ss] %s: bytes at %08x do not match the analysed code -- NOT installed", what, at);
        return false;
    }
    if (g_patchN >= 32) { Log("[ss] %s: patch table full", what); return false; }
    Patch& p = g_patches[g_patchN];
    p.at = at; p.n = 5;
    memcpy(p.saved, reinterpret_cast<void*>(at), 5);
    uint8_t code[5] = { op, 0, 0, 0, 0 };
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(target) - (at + 5));
    memcpy(code + 1, &rel, 4);
    if (!WriteCode(at, code, 5)) { Log("[ss] %s: VirtualProtect failed", what); return false; }
    p.on = true;
    ++g_patchN;
    Log("[ss] %s installed at %08x", what, at);
    return true;
}

// DIAGNOSTIC (behaviour-neutral, 2026-09-15): who starts the new enemy's duel HSM, and when.
// The ACCEPT-HSM trace showed the Hunter's duel root (duel+0x4F8) has NO active state for his whole
// 3.7 s rise, so accept(32) cannot answer 2. Candidate starter = duel-controller slot 8 (PC vtable
// 0xD6D238[8] = sub_818840 == X360 sub_82734058): place at the record position, then HSM -> state 15.
// Wrap the vtable entry: log time / controller / return address, then call the original unchanged.
static uintptr_t g_origCtrlSlot8 = 0;
extern "C" char __fastcall SsCtrlSlot8Probe(uint32_t ctrl, uint32_t) {
    uintptr_t ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
    uint32_t ent = 0; RdU32(ctrl + 4, &ent);
    Log("[ss] SLOT8 t=%llu ctrl=%08x ent=%08x caller=%08x phase=%d recB-ctrl=%08x",
        GameClock(), ctrl, ent, (uint32_t)ret, (int)m.phase, m.recB ? ([&]{ uint32_t c = 0; RdU32(m.recB + REC_CONTROLLER, &c); return c; })() : 0);
    return reinterpret_cast<char (__thiscall*)(uint32_t)>(g_origCtrlSlot8)(ctrl);
}
static void InstallCtrlSlot8Probe() {
    uint32_t* slot = reinterpret_cast<uint32_t*>(EXE(0x00D6D258));
    if (IsBadReadPtr(slot, 4) || *slot != EXE(0x00818840)) {
        Log("[ss] SLOT8 probe: vtable slot unexpected (%08x) -- not installed", IsBadReadPtr(slot, 4) ? 0 : *slot);
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old)) return;
    g_origCtrlSlot8 = *slot;
    *slot = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&SsCtrlSlot8Probe));
    VirtualProtect(slot, 4, old, &old);
    Log("[ss] SLOT8 probe installed on duel-controller vtable 0xD6D238[8] (sub_818840)");
}

// DIAGNOSTIC (behaviour-neutral, 2026-09-15): HSM state transitions of record B's duel.
// PC sub_848600(root, target, action) / sub_848640(root, target, action, arg) == X360 sub_823E5840 /
// sub_823E58A8: exit the current branch, run the action, parent.current(+60) = target, enter target.
// The Hunter sits in duel state duel+0x4F8 (no event-0 handler) for his whole rise; log which transition
// finally moves him on, and from where. Logs only transitions whose root or target lies in recB's duel.
extern "C" void __cdecl SsHsmTransitionLog(int which, uint32_t root, uint32_t target, uint32_t ret) {
    if (!m.recB) return;
    uint32_t ctrl = 0;
    if (!RdU32(m.recB + REC_CONTROLLER, &ctrl) || !ctrl) return;
    const uint32_t duel = ctrl - 104;
    const bool mine = (root >= duel && root < duel + 0x3000) || (target >= duel && target < duel + 0x3000);
    if (!mine) return;
    Log("[ss] HSM-TRANSITION t=%llu %s root=duel+%x target=duel+%x caller=%08x phase=%d",
        GameClock(), which == 0 ? "sub_848600" : "sub_848640", root - duel, target - duel, ret, (int)m.phase);
}
static uintptr_t g_resume848606 = EXE(0x00848606);
static uintptr_t g_resume848646 = EXE(0x00848646);
__declspec(naked) static void Hook848600() {
    __asm {
        pushad
        pushfd
        push dword ptr [esp+36]        ; return address (pushad 32 + pushfd 4)
        push dword ptr [esp+44]        ; target (arg0) -- esp moved by 4
        push ecx                       ; root (this)
        push 0
        call SsHsmTransitionLog
        add  esp, 16
        popfd
        popad
        push esi                       ; displaced: 56
        push edi                       ; displaced: 57
        mov  edi, [esp+0Ch]            ; displaced: 8B 7C 24 0C
        jmp  dword ptr [g_resume848606]
    }
}
__declspec(naked) static void Hook848640() {
    __asm {
        pushad
        pushfd
        push dword ptr [esp+36]
        push dword ptr [esp+44]
        push ecx
        push 1
        call SsHsmTransitionLog
        add  esp, 16
        popfd
        popad
        push esi
        push edi
        mov  edi, [esp+0Ch]
        jmp  dword ptr [g_resume848646]
    }
}

// DIAGNOSTIC (behaviour-neutral, 2026-09-15): HSM events fired at record B's duel.
// The Hunter's duel sits in state duel+0x670 until something fires the event whose handler (a
// sub_58AA40 "goto" action) moves it to duel+0x598 -- only then does accept(32) succeed. Log every
// sub_848560(node, eventId, payload) whose node lies in recB's duel: event id, node, caller.
extern "C" void __cdecl SsHsmEventLog(uint32_t node, uint32_t ev, uint32_t payload, uint32_t ret) {
    if (!m.recB) return;
    uint32_t ctrl = 0;
    if (!RdU32(m.recB + REC_CONTROLLER, &ctrl) || !ctrl) return;
    const uint32_t duel = ctrl - 104;
    if (!(node >= duel && node < duel + 0x3000)) return;
    Log("[ss] HSM-EVENT t=%llu node=duel+%x event=%u payload=%08x caller=%08x phase=%d",
        GameClock(), node - duel, ev, payload, ret, (int)m.phase);
}
static uintptr_t g_resume848565 = EXE(0x00848565);
__declspec(naked) static void Hook848560() {
    __asm {
        pushad
        pushfd
        push dword ptr [esp+36]        ; return address (pushad 32 + pushfd 4)
        push dword ptr [esp+48]        ; payload = arg1: was at +44, +4 after one push
        push dword ptr [esp+48]        ; event id = arg0: was at +40, +8 after two pushes
        push ecx                       ; node (this)
        call SsHsmEventLog
        add  esp, 16
        popfd
        popad
        push ebx                       ; displaced: 53
        mov  ebx, [esp+8]              ; displaced: 8B 5C 24 08
        jmp  dword ptr [g_resume848565]
    }
}

static void InstallHooks() {
    InstallCtrlSlot8Probe();
    {
        static const uint8_t kEv[] = { 0x53, 0x8B, 0x5C, 0x24, 0x08 };
        PatchBranch(0xE9, EXE(0x00848560), kEv, sizeof(kEv), reinterpret_cast<void*>(&Hook848560),
                    "DIAG HSM event log (sub_848560)");
    }
    {
        static const uint8_t kHsm[] = { 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x0C };
        PatchBranch(0xE9, EXE(0x00848600), kHsm, sizeof(kHsm), reinterpret_cast<void*>(&Hook848600),
                    "DIAG HSM transition log (sub_848600)");
        PatchBranch(0xE9, EXE(0x00848640), kHsm, sizeof(kHsm), reinterpret_cast<void*>(&Hook848640),
                    "DIAG HSM transition log (sub_848640)");
    }
    static const uint8_t k68FBA0[] = { 0x56, 0x8B, 0xF1, 0xE8 };
    static const uint8_t kCall7E8290a[] = { 0xE8, 0x92, 0xBA, 0x12, 0x00 };
    static const uint8_t kCall7E8290aGog[] = { 0xE8, 0xF2, 0xBF, 0x12, 0x00 };
    static const uint8_t kCall7E8290b[] = { 0xE8, 0x3D, 0xBA, 0x12, 0x00 };
    static const uint8_t kCall7E8290bGog[] = { 0xE8, 0x9D, 0xBF, 0x12, 0x00 };
    static const uint8_t k816A40[] = { 0x53, 0x55, 0x8B, 0xE9, 0x8B, 0x85, 0x64, 0x07, 0x00, 0x00 };
    static const uint8_t k816B30[] = { 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x0C, 0x8B, 0x47, 0x14 };
    PatchBranch(0xE9, EXE(0x0068FBA0), k68FBA0, sizeof(k68FBA0), reinterpret_cast<void*>(&Hook68FBA0),
                "struggle QTE-complete (sub_68FBA0 <- X360 sub_825F9E40 DLC branch)");
    PatchBranch(0xE8, EXE(0x006BC7F9), exe::Pick(kCall7E8290a, kCall7E8290aGog), sizeof(kCall7E8290a), reinterpret_cast<void*>(&HookStruggleEndEvent),
                "struggle end event #1 (sub_6BC6D0 <- X360 sub_82635B30)");
    PatchBranch(0xE8, EXE(0x006BC84E), exe::Pick(kCall7E8290b, kCall7E8290bGog), sizeof(kCall7E8290b), reinterpret_cast<void*>(&HookStruggleEndEvent),
                "struggle end event #2 (sub_6BC6D0 <- X360 sub_82635B30)");
    PatchBranch(0xE9, EXE(0x00816A40), k816A40, sizeof(k816A40), reinterpret_cast<void*>(&SsFmEnemyEvent),
                "fight-manager enemy handler (sub_816A40 <- X360 sub_82730DC0)");
    PatchBranch(0xE9, EXE(0x00816B30), k816B30, sizeof(k816B30), reinterpret_cast<void*>(&SsTriggerStart),
                "fight-manager trigger start (sub_816B30 <- X360 sub_82730F88)");
    static const uint8_t k7CD080[] = { 0x83, 0xEC, 0x10, 0x55, 0x8B, 0xE9 };
    PatchBranch(0xE9, EXE(0x007CD080), k7CD080, sizeof(k7CD080), reinterpret_cast<void*>(&SsFmRatingUpdate),
                "fight-manager record-B guard (sub_7CD080 <- X360 sub_826CE1B8)");
    static const uint8_t k7E8310[] = { 0x83, 0xEC, 0x1C, 0x53, 0x56, 0x33, 0xDB };
    PatchBranch(0xE9, EXE(0x007E8310), k7E8310, sizeof(k7E8310), reinterpret_cast<void*>(&SsFightOver),
                "fight-over handler, empty record B (sub_7E8310) [S10]");
    static const uint8_t k7D5690[] = { 0x83, 0xEC, 0x0C, 0xF6, 0x81, 0x84, 0x07, 0x00, 0x00, 0x01 };
    PatchBranch(0xE9, EXE(0x007D5690), k7D5690, sizeof(k7D5690), reinterpret_cast<void*>(&SsFightExitTest),
                "fight-state exit test (sub_7D5690 <- X360 sub_826DBB98)");
    static const uint8_t k82D160[] = { 0x56, 0x8B, 0xF1, 0x80, 0xBE, 0x99, 0x02, 0x00, 0x00, 0x00 };
    PatchBranch(0xE9, EXE(0x0082D160), k82D160, sizeof(k82D160), reinterpret_cast<void*>(&SsFightUpdate),
                "fight-state update, record-B arrival (sub_82D160 <- X360 sub_82746F08)");
    static const uint8_t k7E0020[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x24 };
    PatchBranch(0xE9, EXE(0x007E0020), k7E0020, sizeof(k7E0020), reinterpret_cast<void*>(&SsDuelFace),
                "duel facing update, off while the shift is pending (sub_7E0020 <- X360 sub_826ED480) [S11]");
    // [S13] duel-enter flag port DISABLED 2026-09-13: it runs on EVERY duel enter (the Mourning King
    // fight included) and did not change the Hunter's accept timing; suspected of breaking the MK fight.
    (void)&SsDuelEnter;
    // [S14] the correct twin: PC sub_82D7C0's tail clear -> sub_7CC970(entity, X360 record +862).
    static const uint8_t k82D8F6[] = { 0x6A, 0x00, 0x8B, 0xCF, 0xE8, 0x71, 0xCF, 0x03, 0x00 };
    static const uint8_t k82D8F6Gog[] = { 0x6A, 0x00, 0x8B, 0xCF, 0xE8, 0xF1, 0xD2, 0x03, 0x00 };
    PatchBranch(0xE9, EXE(0x0082D8F6), exe::Pick(k82D8F6, k82D8F6Gog), sizeof(k82D8F6), reinterpret_cast<void*>(&Hook82D8F6),
                "GoDuel enter keeps the shapeshifter flag while record B is replaced (sub_82D7C0 <- X360 sub_82747740) [S14]");
    const uintptr_t fakeHealth = reinterpret_cast<uintptr_t>(&g_fakeHudHealth);
    memcpy(g_fakeHudRec + 0x254, &fakeHealth, 4);
    static const uint8_t k7D140B[] = { 0x85, 0xFF, 0x74, 0xF1, 0xA1, 0x30, 0x81, 0xF3, 0x00 };
    PatchBranch(0xE9, EXE(0x007D140B), k7D140B, sizeof(k7D140B), reinterpret_cast<void*>(&Hook7D140B),
                "enemy health bar kept while record B is replaced (sub_7D1380 <- X360 sub_826D50E0) [S12]");
    g_noRevert = g_host->CfgHas && g_host->CfgHas("DLC_NO_SS_REVERT");
    g_riseAtSpot = !(g_host->CfgHas && g_host->CfgHas("DLC_NO_SS_RISE"));
    if (g_noRevert) Log("[ss] DLC_NO_SS_REVERT set: the Hunter never reverts to the Warrior");
    static const uint8_t k8244A7[] = { 0xE8, 0xF4, 0xEE, 0xFA, 0xFF };
    static const uint8_t k8244A7Gog[] = { 0xE8, 0x94, 0xEA, 0xFA, 0xFF };
    PatchBranch(0xE8, EXE(0x008244A7), exe::Pick(k8244A7, k8244A7Gog), sizeof(k8244A7), reinterpret_cast<void*>(&HookRevertChain),
                "shapeshifter revert timer in the NPC decision chain (loc_824440 <- X360 sub_826E5550)");
    static const uint8_t k82930E[] = { 0xC6, 0x86, 0xB8, 0x05, 0x00, 0x00, 0x01 };
    PatchBranch(0xE9, EXE(0x0082930E), k82930E, sizeof(k82930E), reinterpret_cast<void*>(&HookRevertEvent27),
                "shapeshifter revert on event 27 (sub_8290A0 <- X360 sub_82742D28 case 27)");
}

static void RemoveHooks() {
    for (int i = g_patchN - 1; i >= 0; --i)
        if (g_patches[i].on) { WriteCode(g_patches[i].at, g_patches[i].saved, g_patches[i].n); g_patches[i].on = false; }
    g_patchN = 0;
}

// =============================================================================================
// Exports
// =============================================================================================
extern "C" __declspec(dllexport) bool ShapeShiftInit(const ShapeShiftHost* host) {
    if (!host || host->abiVersion != SHAPESHIFT_ABI_VERSION || host->size < sizeof(ShapeShiftHost) ||
        !host->fmDlcBytes) {
        return false;
    }
    g_host = host;
    memset(&m, 0, sizeof(m));
    Log("[ss] shapeshift.dll init (ABI %u). ShapeShift = fight-manager move 32 -- X360 port, build 2026-09-13j",
        host->abiVersion);
    InstallHooks();
    return true;
}

extern "C" __declspec(dllexport) void ShapeShiftTick(void) {
    if (!g_host || !g_moveObj) return;
    const uint32_t fm = FightManager();
    uint32_t pending = 0, running = 0;
    if (fm) { RdU32(fm + FM_PENDING_MOVE, &pending); RdU32(fm + FM_RUNNING_MOVE, &running); }
    if (running == g_moveObj) return;
    if (pending == g_moveObj) {
        if (SafetyMs() - g_movePendingT > 5000) {                                          // [S7]
            Log("[ss] [S7] SAFETY: move %08x never accepted in 5 s -- withdrawing it", g_moveObj);
            WrU32(fm + FM_PENDING_MOVE, 0);
            WrU32(fm + FM_PENDING_TYPE, 0);
            memset(&m, 0, sizeof(m));
            g_moveObj = 0;
        }
    } else if (!g_moveRunning) {
        Log("[ss] move %08x vanished from the fight manager before running", g_moveObj);
        memset(&m, 0, sizeof(m));
        g_moveObj = 0;
    }
}

extern "C" __declspec(dllexport) void ShapeShiftShutdown(void) {
    RemoveHooks();
    g_host = nullptr;
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_DETACH) ShapeShiftShutdown();
    return TRUE;
}
