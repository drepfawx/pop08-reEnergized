// =================================================================================================
// chargeclash.dll -- ComplexCharge / Sprint Attack, ported from the Xbox 360 build.
//
// GROUND RULES, and they are not negotiable:
//
//   1. NOTHING GOES IN THAT IS NOT TRACEABLE TO A CONSOLE FUNCTION. Every call site names the X360
//      function it mirrors. If something will not work without an extra lever, that is a FINDING to
//      chase upstream, not a thing to paper over.
//   2. Deviations live in ONE place -- the Deviations block below -- each with the reason it exists
//      and what finding would let us delete it.
//
// -------------------------------------------------------------------------------------------
// THE ARCHITECTURE
//
// The ComplexCharge is a duel MOVE, move type 16. On console the instigating duel's controller slot
// 110 (sub_826EC6B0) does `this[+0x459] = 1; StartMove(fightMgr, 16)`, after slot 109 (sub_826DDF20)
// said the charge may start. The fight manager then owns the move object:
//
//     slot  1 (X360 slot 9)   sub_827E86B8    Init/bind
//     slot  2 (X360 slot 10)                  the move's HSM root (attached by the fight manager)
//     slot  4 (X360 slot 12)  sub_827E3B88    accept: both controllers vt[+136](16)
//     slot  5 (X360 slot 13)  sub_827E3C28    begin:  both controllers vt[+140]()
//     slot  6 (X360 slot 14)  sub_827E3CA0    done:   state[8] && both controllers vt[+144]()
//     slot  7 (X360 slot 15)  sub_827E3D58    end:    record B, record A controllers vt[+148]()
//
// and -- this is what the previous builds were missing entirely -- while it sits in the fight manager's
// RUNNING slot the duels release WaitForDuelNodeStart, and when it finishes the fight manager fires
// DuelEvent 70 at both duellists and Elika. See engine.h, "the fight manager's MOVE slots".
//
// THE MACHINE (X360 sub_82804E20):
//
//     ROOT          enter sub_827E88F8   exit sub_827E89B0
//     (empty)       -- cond sub_827EDCB8 -->
//     Start   (313) enter sub_827FCE98   -- cond sub_827E3DD0 -->
//     Sprint  (315) enter sub_827FD370   exit sub_827E8AA8   update sub_827FD638
//                   -- cond sub_827E8AB8 -->
//     RtW     (314) enter sub_827EDDB0   update sub_827E3E30
//
// STATE[8] IS THE MOVE'S "FINISHED" FLAG: set after the clash (Start enter, Sprint enter/update) and by
// ReturnToWait's update once both actions are free.
// =================================================================================================
#include <windows.h>
#include <stdio.h>
#include <math.h>
#include "host_api.h"
#include "engine.h"

using namespace eng;

static const ChargeClashHost* g_host = nullptr;

static void Log(const char* fmt, ...) {
    if (!g_host || !g_host->LogV) return;
    va_list ap; va_start(ap, fmt);
    g_host->LogV(fmt, ap);
    va_end(ap);
}

// =============================================================================================
// DEVIATIONS -- the only place behaviour is allowed to differ from console.
// =============================================================================================
//
// [D1] THE ENTRY POINT AND THE MOVE OBJECT.  Structural, unavoidable, always on.
//      Console asks controller slot 109 "may I charge" and slot 110 starts move 16. Both slots are in
//      the five-slot group PC's duel controller does not have, and PC's move factory does not know
//      type 16. So: on a jump press we run console's own decision -- X360 sub_827C1968's jump branch
//      (opponent selector state, vault-first, opponent busy, slot 109 sub_826DDF20, the path check)
//      with PC's twins of every call. Two differences: the press is the host's edge rather than a
//      per-frame button state, and sub_827C1968's "input disabled" test (input->vt[136]) is not
//      made. Only when that decision says "charge" do we do the StartMove -- the same
//      pending-slot gate slot 109 applies (fightMgr pending move and type both empty), the same engine
//      allocator the factory uses, then Init (the bind), then fightMgr[pending] = obj, [type] = 16.
//      From there the ENGINE drives the move exactly as console: accept, begin, running, done,
//      event 70, end, destroy.
//      The one thing the object does not provide is an engine HSM (slot 2 returns null, which
//      sub_7F4B00 and sub_7FABA0 both accept). The machine below is ticked from slot 6, which the
//      fight manager evaluates inside its own update every frame the move is RUNNING -- the same
//      frame phase its HSM would run in -- instead of by attaching an engine HSM.
//      DELETE IT WHEN: the machine is rebuilt on PC's HSM classes (the duel builder sub_82F240 shows
//      the API) and the slot 109/110 logic is hooked into the duel.
//
// [D2] THE MASH READ.  Always on.
//      Console reads the jump button through sub_8277A268(inputObj, 0). PC's leaf has not been found;
//      the host samples the pad and hands us edges. An edge nobody consumed this tick is discarded.
//
// [D3] THE INSTIGATOR PREDICATE.  Forced by the missing slot group.
//      Console asks `record->controller->vtable[+444]()`, which is slot 111 = `return this[+0x459]`,
//      the flag slot 110 sets on the duel that asked for the charge. PC's duel has neither the slot nor
//      the field. The charge is only ever asked for by the local player here, so we answer "is this
//      record's entity the local player's".
//
// [D4] THE DLC ACTION BLOCK.  Forced by a field PC's engine build does not have.
//      When the bank misses, the action is resolved in the addon's own ActionBlock and played through
//      sub_A56790 -- the call sub_A56F50 would have made with the object.
//
// [D5] SAFETY NETS.  Never fire on a healthy charge; each one logs loudly if it does.
//      * a phase that cannot legitimately stall (empty / Start / ReturnToWait, or Sprint after the
//        mash window lapsed) held for > 6 s makes slot 6 report done;
//      * state[8] set but a controller still not ready after 15 s does the same;
//      * a move the fight manager never accepts is withdrawn from the pending slot after 5 s.
//
// [D6] TWO BIND GATES PC HAS NO FIELD FOR.  sub_827E86B8 also requires record+0x348 on both records
//      and the byte at fightMgr+2978. They are skipped.
//
// Nothing else.

// =============================================================================================
// The state object -- the console's fields, same meanings, same names.
// =============================================================================================
enum Phase { PH_IDLE = 0, PH_EMPTY, PH_START, PH_SPRINT, PH_RTW };

struct State {
    Phase    phase;
    uint8_t  done;           // +8   the move is finished (clash, or ReturnToWait complete)
    uint32_t attackerRec;    // +12
    uint32_t defenderRec;    // +16
    uint32_t recA;           // +20  duellist A's record (fightMgr+64)
    uint32_t recB;           // +24  duellist B's record (fightMgr+672) -- the "target"
    uint8_t  introOverride;  // +28  no writer found on console
    uint64_t timerStart;     // +32
    uint64_t deadline;       // +40
    uint64_t freezeRef;      // +48
    uint8_t  windowLapsed;   // +64
    uint8_t  wasEarly;       // +65
    float    ratio;          // +68

    // ours
    uint64_t phaseStart, doneSince, lapsedSince;
    uint32_t attackerEnt, defenderEnt;
    uint32_t mashes;
    int32_t  mashNodeLast;
    uint8_t  lockedAtt, lockedDef;
};
static State s = {};
static bool  g_pressTaken = false;       // [D2]
static bool  g_forceDone  = false;       // [D5]

// The engine-side move object (see [D1]).
static uint32_t g_moveObj      = 0;
static uint64_t g_movePendingT = 0;
static bool     g_moveRunning  = false;

static uint32_t g_localPlayerEnt = 0;    // [D3] refreshed from the host each time we bind

static bool IsLocalPlayer(uint32_t rec) {
    if (!rec || !g_localPlayerEnt) return false;
    return RecEntity(rec) == g_localPlayerEnt;
}

// Console: *(record + 0x34C). PC: record + 0x248 (see engine.h).
static uint32_t RecPack(uint32_t rec) {
    uint32_t p = 0;
    if (rec) RdU32(rec + REC_PACK, &p);
    return p;
}
// Console: the entity behind a1+24, unpacked fresh at every use.
static uint32_t TargetEnt() { return RecEntity(s.recB); }

static bool TakePress() {                // [D2]
    g_pressTaken = true;
    return g_host && g_host->TakeJumpPress && g_host->TakeJumpPress();
}

// =============================================================================================
// [D4] plumbing -- unchanged.
// =============================================================================================
static void EnsureBlockInBank(uint32_t comp, uint32_t block) {
    if (!comp || !block) return;
    uint32_t bank = 0;
    if (!RdU32(comp + 84, &bank) || !bank) return;

    uint32_t arr = 0, countPacked = 0, cap = 0;
    if (!RdU32(bank + 44, &arr)) return;
    if (!RdU32(bank + 48, &countPacked)) return;
    if (!RdU32(bank + 52, &cap)) return;

    uint32_t count = countPacked & 0x3FFF;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t existing = 0;
        if (RdU32(arr + 4 * i, &existing) && existing == block) return;
    }

    if (count < cap && arr) {
        WrU32(arr + 4 * count, block);
        WrU32(bank + 48, (countPacked & ~0x3FFF) | (count + 1));
        Log("[cc] Injected DLC block %08x into ActionBank %08x (count=%u)", block, bank, count + 1);
    } else {
        uint32_t newCap = (cap > 0) ? (cap * 2) : 8;
        uint32_t* newArr = (uint32_t*)malloc(newCap * 4);
        if (newArr) {
            if (arr && count) memcpy(newArr, (void*)arr, count * 4);
            newArr[count] = block;
            WrU32(bank + 44, (uint32_t)newArr);
            WrU32(bank + 48, (countPacked & ~0x3FFF) | (count + 1));
            WrU32(bank + 52, newCap);
            Log("[cc] Reallocated & Injected DLC block %08x into ActionBank %08x (cap=%u, count=%u)", block, bank, newCap, count + 1);
        }
    }
}

static bool PlayViaDlcBlock(uint32_t rec, uint32_t action, uint32_t flags, uint32_t a5,
                            const char* what) {
    if (!g_host || !g_host->GetDlcActionBlock) return false;
    uint32_t obj = 0;
    uint32_t blockUsed = 0;

    uint32_t pack = 0;
    if (RdU32(rec + REC_PACK, &pack) && pack) {
        uint32_t block = 0;
        if (g_host->GetDlcActionBlock(pack, &block) && block) {
            EnsureBlockInBank(RecActionComp(rec), block);
            obj = ResolveInBlock(block, action);
            if (obj) blockUsed = block;
        }
    }

    if (!obj) {
        Log("[cc] %s: uid=%08x is NOT in actor's DLC ActionBlock (pack=%08x)", what, action, pack);
        return false;
    }
    const bool ok = PlayResolvedOnRec(rec, obj, flags, a5);
    Log("[cc] %s: [D4] uid=%08x resolved in DLC block %08x -> action=%08x, sub_A56790 %s",
        what, action, blockUsed, obj, ok ? "issued" : "THREW");
    return ok;
}

// sub_822BA750(comp, action, 0, 0, -1) -- the enter shape.
static void Play(uint32_t rec, uint32_t action, const char* what) {
    if (!action) { Log("[cc] %s: the pack selector resolved to NO action (rec=%08x)", what, rec); return; }
    const uint32_t comp = RecActionComp(rec);
    if (!TryResolveUid(comp, action)) {
        if (PlayViaDlcBlock(rec, action, 0, 0xFFFFFFFFu, what)) return;    // [D4]
        Log("[cc] %s: uid=%08x is in NEITHER the actor's bank NOR its DLC ActionBlock -- "
            "nothing played", what, action);
        return;
    }
    if (!PlayOnRec(rec, action)) {
        Log("[cc] %s: PLAY FAILED -- rec=%08x actionComp=%08x action=%08x", what, rec, comp, action);
        return;
    }
    Log("[cc] %s: play uid=%08x comp=%08x", what, action, comp);
}

// sub_822BA750(comp, action, 1, 0, -1) -- the re-issue shape at the top of sub_827FD638.
static void ReIssue(uint32_t rec, uint32_t action, const char* what) {
    if (!action) return;
    if (!TryResolveUid(RecActionComp(rec), action)) {           // [D4]
        PlayViaDlcBlock(rec, action, 1, 0xFFFFFFFFu, what);
        return;
    }
    if (!ReIssueOnRec(rec, action))
        Log("[cc] %s: RE-ISSUE FAILED -- rec=%08x comp=%08x uid=%08x", what, rec,
            RecActionComp(rec), action);
    else
        Log("[cc] %s: re-issue uid=%08x", what, action);
}

// Entity position -- used ONLY by the fallback in PairDistSq.
static bool EntityPos(uint32_t ent, float* p) {
    if (!ent || IsBadReadPtr(reinterpret_cast<void*>(ent), 84)) return false;
    uint32_t hold = 0, base = 0;
    if (!RdU32(ent + 80, &hold)) return false;
    if (hold) {
        uint32_t inner = 0;
        if (!RdU32(hold + 64, &inner) || !inner) return false;
        base = inner + 16;
    } else {
        base = ent + 16;
    }
    if (IsBadReadPtr(reinterpret_cast<void*>(base + 48), 12)) return false;
    __try {
        p[0] = *reinterpret_cast<float*>(base + 48);
        p[1] = *reinterpret_cast<float*>(base + 52);
        p[2] = *reinterpret_cast<float*>(base + 56);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}

// fightMgr[+0xA9C] on X360 == fightMgr + FM_PAIRDISTSQ on PC (see engine.h).
static bool PairDistSq(float* out) {
    const uint32_t mgr = FightManager();
    float v = 0.0f;
    if (mgr && RdF32(mgr + FM_PAIRDISTSQ, &v) && v >= 0.0f && v < 1.0e12f) { *out = v; return true; }

    float a[3], b[3];
    if (!EntityPos(s.attackerEnt, a) || !EntityPos(s.defenderEnt, b)) return false;
    const float dx = a[0]-b[0], dy = a[1]-b[1], dz = a[2]-b[2];
    *out = dx*dx + dy*dy + dz*dz;
    static bool warned = false;
    if (!warned) { warned = true;
        Log("[cc] WARNING: fightMgr+%u (pair distance) unreadable -- falling back to a position "
            "subtraction.", FM_PAIRDISTSQ); }
    return true;
}

static void GraphLog(uint32_t ent, int a, int b, int c, const char* who, const char* what) {
    const bool ok = Graph(ent, a, b, c);
    Log("[cc] GRAPH %s (%s): ent=%08x [%d, %d, %d] %s", who, what, ent, a, b, c, ok ? "OK" : "FAILED");
}

// =============================================================================================
// The move hooks -- slots 12..15 of off_8205E620 (base slots 4..7).
// =============================================================================================

// sub_827E3B88 -- accept. Both controllers must exist and answer vt[+136](16).
static bool HookAccept() {
    if (!HasController(s.attackerRec)) return false;
    bool ok = false;
    const bool a = static_cast<uint8_t>(CtrlCall1(s.attackerRec, CTRL_MOVE_ACCEPT, 16, &ok)) != 0;
    if (!ok || !a) return false;
    if (!HasController(s.defenderRec)) return false;
    const bool d = static_cast<uint8_t>(CtrlCall1(s.defenderRec, CTRL_MOVE_ACCEPT, 16, &ok)) != 0;
    return ok && d;
}

// sub_827E3C28 -- begin. Attacker, then defender.
static void HookBegin() {
    if (HasController(s.attackerRec)) CtrlCall(s.attackerRec, CTRL_MOVE_BEGIN);
    if (HasController(s.defenderRec)) CtrlCall(s.defenderRec, CTRL_MOVE_BEGIN);
}

// sub_827E3CA0 -- done. state[8], and each controller either absent or ready.
static bool HookIsDone() {
    if (g_forceDone) return true;                                   // [D5]
    if (!s.done) return false;
    if (HasController(s.attackerRec) && !CtrlBool(s.attackerRec, CTRL_MOVE_READY)) return false;
    if (HasController(s.defenderRec) && !CtrlBool(s.defenderRec, CTRL_MOVE_READY)) return false;
    return true;
}

// sub_827E3D58 -- end. Record B (a1+24), then record A (a1+20).
static void HookEnd() {
    if (HasController(s.recB)) CtrlCall(s.recB, CTRL_MOVE_END);
    if (HasController(s.recA)) CtrlCall(s.recA, CTRL_MOVE_END);
}

// =============================================================================================
// Elika -- the block shared by sub_827E86B8 (flag 1) and sub_827E89B0 (flag 0).
// =============================================================================================
static void ElikaToggle(int flag) {
    const uint32_t mgr = FightManager();
    if (!mgr) return;
    const uint32_t elika = GetElika(mgr);
    uint32_t r = 0;
    __try { r = GetRecord(mgr, elika, 1); } __except (EXCEPTION_EXECUTE_HANDLER) { r = 0; }
    uint8_t live = 0;
    if (!r || !RdU8(r + REC_POS_VALID, &live) || !live) {
        Log("[cc] Elika (%08x): no live record -- sub_826CD778(.., %d) skipped, as console", elika, flag);
        return;
    }
    __try { ElikaSetRaw(GetElika(mgr), flag); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[cc] Elika sub_7CC970(%08x, %d) FAULTED %08X", elika, flag, GetExceptionCode());
        return;
    }
    Log("[cc] Elika (%08x): sub_7CC970(elika, %d) -- sub_826CD778", elika, flag);
}

// =============================================================================================
// sub_827E88F8 / sub_827E89B0 -- the ROOT state's enter and exit.
// =============================================================================================
static bool RootModeOne(uint32_t ent, bool push, const char* who) {
    uint32_t cc = 0;
    __try { cc = GetCharComp(ent); } __except (EXCEPTION_EXECUTE_HANDLER) { cc = 0; }
    if (!cc || IsBadWritePtr(reinterpret_cast<void*>(cc), CC_FLAG1488 + 1)) return false;
    __try {
        memset(reinterpret_cast<void*>(cc + CC_VELOCITY), 0, 16);
        *reinterpret_cast<uint8_t*>(cc + CC_FLAG1488) = 1;
        if (push) PushMode(cc + CC_MOTIONMODE, CC_CHARGE_MODE);
        else      PopMode(cc + CC_MOTIONMODE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[cc] root %s: %s cc=%08x FAULTED %08X", push ? "enter" : "exit", who, cc, GetExceptionCode());
        return false;
    }
    return true;
}

static void RootEnter() {
    if (s.attackerEnt) s.lockedAtt = RootModeOne(s.attackerEnt, true, "attacker") ? 1 : 0;
    if (s.defenderEnt) s.lockedDef = RootModeOne(s.defenderEnt, true, "defender") ? 1 : 0;
    Log("[cc] ROOT enter: mode %d pushed (attacker=%u defender=%u) -- sub_827E88F8",
        CC_CHARGE_MODE, s.lockedAtt, s.lockedDef);
}

static void RootExit() {
    if (s.defenderEnt && s.lockedDef) { RootModeOne(s.defenderEnt, false, "defender"); s.lockedDef = 0; }
    if (s.attackerEnt && s.lockedAtt) { RootModeOne(s.attackerEnt, false, "attacker"); s.lockedAtt = 0; }
    ElikaToggle(0);
    Log("[cc] ROOT exit: mode popped -- sub_827E89B0");
}

// =============================================================================================
// sub_827F5DA0 -- the clash. Exactly this, and nothing else.
// =============================================================================================
// =============================================================================================
// THE POST-CLASH STUN -- X360 DuelSubState 25, ComplexCharge_Stunned.
//
// Console runs this as a DUEL sub-state, not as part of the charge move: the move ends at the
// clash and the duel HSM enters node 25 on the loser. PC's duel sub-state enum stops at 24 and the
// holders are compiled-in, so the state cannot be added -- but every effect it has can be driven
// from here, and it has to be driven from OUTSIDE the move, because the move is already over (the
// attacker must be free to act again while the defender is still stunned).
//
// enter, sub_8272BD60, read instruction by instruction:
//     duel+144 = 25 (prev -> +148/+152, notify mgr+2748)          -- the state itself, no PC twin
//     toWaitId = *(pack + 2496)        = CHARGE_BASE + CA_DefStunnedToWait + DA_DEFAULT
//     stunnedId = *(pack + 2460)       = CHARGE_BASE + CA_DefStunned      + DA_DEFAULT
//     dur = StunnedDurationSec(pack + 2576) - animLength(resolved toWait)
//     FP30 = max(dur, 0)   (`fsel f30, f0, f0, f31`)
//     duel+1224 = now;  duel+1232 = now + 30000 * FP30   (30000 ticks/s)
//     play( FP30 <= 0 ? toWaitId : stunnedId , flags 0 )           -- sub_827188E8(duel, id, 0, 0)
//     CGST(entity+196, 150, 316, -1)                               -- sub_82635088
// update/out, sub_82720180: while the action component is free and the timer is armed, RE-ISSUE
// stunnedId looping (flags 1) until now >= deadline, then play toWaitId (flags 0) and clear.
//
// DEVIATION, and the only one: `animLength(toWait)` is X360 sub_8229F688, a full animation walk
// (clip list at action+0x28, per-clip frame counts and speed at element+0x24/+0x28/+0x34). Its PC
// twin has not been found -- a shape scan of PC's action code for the same {+0x1C, +0x2C>>18,
// +0x34} idiom came back empty -- so the subtraction is skipped and the looping phase runs for the
// full StunnedDurationSec. The stun therefore lasts StunnedDurationSec + the recovery animation
// instead of StunnedDurationSec exactly, and for a pack whose StunnedDurationSec is SHORTER than
// its recovery (MK and Hunter author 0.5 s) console would skip the loop entirely and play only the
// recovery, where this loops first. Authored values, for reference: Prince/Lover 5 s, BigDefense
// and MonsterX 1 s, Hunter and MourningKing 0.5 s.
enum : uint32_t { CGST_CC_STUNNED = 316 };

struct StunState {
    uint32_t rec, ent, pack;
    uint32_t stunnedId, toWaitId;
    uint64_t start, deadline;
    bool     active;
};
static StunState g_stun = {};

// sub_8272BD60. `rec`/`ent` are the LOSER's -- console stuns the defender (duel+108 is the entity
// whose graph gets 316).
static void StunEnter(uint32_t rec, uint32_t ent) {
    memset(&g_stun, 0, sizeof(g_stun));
    if (g_host && g_host->CfgHas && g_host->CfgHas("cc_no_stun")) {
        Log("[cc] STUN: cc_no_stun set -- post-clash stun not driven this run");
        return;
    }
    const uint32_t pack = RecPack(rec);
    if (!rec || !ent || !pack) {
        Log("[cc] STUN: no defender record/entity/pack (rec=%08x ent=%08x pack=%08x)", rec, ent, pack);
        return;
    }
    uint32_t stunnedId = 0, toWaitId = 0;
    RdU32(pack + CHARGE_BASE + CA_DefStunned + DA_DEFAULT, &stunnedId);
    RdU32(pack + CHARGE_BASE + CA_DefStunnedToWait + DA_DEFAULT, &toWaitId);
    const float dur = PackFloat(pack, CA_StunnedDuration, 0.0f);
    if (!stunnedId && !toWaitId) {
        Log("[cc] STUN: pack %08x authors neither DefenderStunned nor DefenderStunnedToWait", pack);
        return;
    }

    g_stun.rec = rec; g_stun.ent = ent; g_stun.pack = pack;
    g_stun.stunnedId = stunnedId; g_stun.toWaitId = toWaitId;
    g_stun.start = GetTickCount64();

    if (dur > 0.0f && stunnedId) {
        g_stun.deadline = g_stun.start + static_cast<uint64_t>(dur * 1000.0f);
        g_stun.active   = true;
        Play(rec, stunnedId, "STUN(25) DefenderStunned");
    } else {
        g_stun.deadline = g_stun.start;
        g_stun.active   = false;
        Play(rec, toWaitId ? toWaitId : stunnedId, "STUN(25) DefenderStunnedToWait");
    }
    GraphLog(ent, CGST_FIGHT, CGST_CC_STUNNED, -1, "defender", "STUN");
    Log("[cc] STUN(25): ent=%08x pack=%08x StunnedDurationSec=%.3f stunned=%08x toWait=%08x "
        "-- %s (sub_8272BD60)", ent, pack, dur, stunnedId, toWaitId,
        g_stun.active ? "looping until the deadline" : "recovery only");
}

// sub_82720180. Ticked from ChargeClashTick, which keeps running after the move is gone.
static void StunTick() {
    if (!g_stun.active) return;
    const uint64_t now = GetTickCount64();

    if (now - g_stun.start > 12000) {              // [D5]-style safety, ours
        Log("[cc] STUN: 12 s with no deadline reached -- dropping the stun");
        g_stun.active = false;
        return;
    }
    if (now >= g_stun.deadline) {
        g_stun.active = false;
        if (g_stun.toWaitId) Play(g_stun.rec, g_stun.toWaitId, "STUN(25) -> DefenderStunnedToWait");
        Log("[cc] STUN(25): deadline reached after %llu ms -- recovery (sub_82720180)",
            now - g_stun.start);
        return;
    }
    // "while the component is free": the looping action has run out, so issue it again.
    bool free = false;
    __try { free = ComponentFreeRec(g_stun.rec); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[cc] STUN: the defender's action component vanished -- dropping the stun");
        g_stun.active = false;
        return;
    }
    if (free) ReIssue(g_stun.rec, g_stun.stunnedId, "STUN(25) re-issue");
}

// =============================================================================================
// CLASH OVERSHOOT TRACE (diagnostic, read-only).
//
// The clash gate fires at TriggerClashDistance (6.25) and the move then ends -- nothing in our port
// stops the attacker's sprint, so the question is whether he keeps closing through the defender and
// how fast. This samples the pair distance and BOTH positions for 2 s after the clash, which also
// answers the older "PRINCE 3.469, ENEMY 0.000" question: whether the defender closes at all.
// Its own copies of the entities, because `s` is cleared the moment the move ends.
struct ClashTrace {
    uint32_t attEnt, defEnt, attRec;
    uint64_t until, next;
    int      n;
    float    startDist;
};
static ClashTrace g_ct = {};

static void ClashTraceArm(float dist) {
    g_ct.attEnt = s.attackerEnt; g_ct.defEnt = s.defenderEnt; g_ct.attRec = s.attackerRec;
    g_ct.until = GetTickCount64() + 2000;
    g_ct.next = 0; g_ct.n = 0; g_ct.startDist = dist;
}

static void ClashTraceTick() {
    if (!g_ct.until) return;
    const uint64_t now = GetTickCount64();
    if (now > g_ct.until || g_ct.n >= 24) {
        if (g_ct.n) Log("[cc] TRACE: done (%d samples, clash distance was %.2f)", g_ct.n, g_ct.startDist);
        g_ct.until = 0;
        return;
    }
    if (now < g_ct.next) return;
    g_ct.next = now + 80;
    ++g_ct.n;

    float pa[4] = {0,0,0,0}, pd[4] = {0,0,0,0};
    const bool oka = EntityPos(g_ct.attEnt, pa), okd = EntityPos(g_ct.defEnt, pd);
    float dist = -1.0f;
    if (oka && okd) {
        const float dx = pa[0] - pd[0], dy = pa[1] - pd[1], dz = pa[2] - pd[2];
        dist = sqrtf(dx * dx + dy * dy + dz * dz);
    }
    float d2 = -1.0f;
    const bool okp = PairDistSq(&d2);
    bool free = false;
    __try { free = ComponentFreeRec(g_ct.attRec); } __except (EXCEPTION_EXECUTE_HANDLER) { free = false; }
    float prog = 0.0f;
    __try { prog = ActionProgressRec(g_ct.attRec); } __except (EXCEPTION_EXECUTE_HANDLER) { prog = -1.0f; }
    Log("[cc] TRACE %2d t=+%4llums  dist=%.2f (fightMgr %.2f)  att=(%.2f %.2f %.2f) def=(%.2f %.2f %.2f)  "
        "attFree=%d attProgress=%.2f", g_ct.n, now - (g_ct.until - 2000), dist,
        okp ? sqrtf(d2) : -1.0f, pa[0], pa[1], pa[2], pd[0], pd[1], pd[2], (int)free, prog);
}

static void Clash() {
    for (int i = 0; i < 2; ++i) {
        const uint32_t rec = i ? s.defenderRec : s.attackerRec;
        const uint32_t ent = RecEntity(rec);
        if (!rec || !ent) continue;
        __try { RefreshPositioning(rec + REC_POSITIONING, ent); }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[cc] CLASH: positioning refresh FAULTED on %s", i ? "defender" : "attacker");
        }
    }

    uint32_t kind = 0;
    const uint32_t tgt = TargetEnt();
    if (!tgt || !DirCode(tgt, &kind)) { Log("[cc] CLASH: record B has no entity -- sub_827F5DA0 stops"); return; }

    const uint32_t pack = RecPack(s.attackerRec);
    uint32_t arr = 0, packed = 0;
    if (!pack || !RdU32(pack + CHARGE_BASE + CA_Attacks, &arr) ||
        !RdU32(pack + CHARGE_BASE + CA_Attacks + 4, &packed) || !arr) {
        Log("[cc] CLASH: attacker pack has no Attacks list (pack=%08x)", pack);
        return;
    }
    const uint32_t n = packed & 0x3FFF;
    uint32_t elem = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t e = 0, k = 0;
        if (!RdU32(arr + 4 * i, &e) || !e) continue;
        if (RdU32(e, &k) && k == kind) { elem = e; break; }
    }
    if (!elem) { Log("[cc] CLASH: no Attacks entry for kind %u (%u entries) -- sub_827F5DA0 stops", kind, n); return; }

    uint32_t ref = 0, fl = 0, obj = 0;
    if (!RdU32(elem + 8, &ref) || !ref || !RdU32(ref + 8, &fl) || !(fl & 0x10000000) ||
        !RdU32(ref, &obj) || !obj) {
        Log("[cc] CLASH: Attacks entry for kind %u is unresolved (ref=%08x flags=%08x)", kind, ref, fl);
        return;
    }
    uint32_t sel = 0, vt = 0, fnSet = 0;
    if (!RdU32(s.recB + REC_SELECTOR, &sel) || !sel) {
        Log("[cc] CLASH: record B has no attack selector -- sub_827F5DA0 stops");
        return;
    }
    if (RdU32(sel, &vt) && vt && RdU32(vt + 8, &fnSet) && fnSet >= EXE_TEXT_LO && fnSet < EXE_TEXT_HI) {
        __try { reinterpret_cast<void (__thiscall*)(uint32_t, uint32_t)>(fnSet)(sel, obj); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[cc] CLASH: selector vt[2] FAULTED"); }
    }
    bool okA = false, okD = false;
    if (HasController(s.attackerRec)) CtrlCall1(s.attackerRec, CTRL_NOTIFY, 2, &okA);
    if (HasController(s.defenderRec)) CtrlCall1(s.defenderRec, CTRL_NOTIFY, 2, &okD);
    WrU8(s.attackerRec + REC_CLASH_FLAG, 1);
    WrU8(s.defenderRec + REC_CLASH_FLAG, 1);
    Log("[cc] CLASH: kind=%u attack=%08x -> recB selector %08x; controllers vt[0](2) att=%d def=%d; "
        "clash flags set -- sub_827F5DA0", kind, obj, sel, (int)okA, (int)okD);

    // The duel would now enter sub-state 25 on the loser. PC has no such state, so drive it here.
    StunEnter(s.defenderRec, s.defenderEnt ? s.defenderEnt : RecEntity(s.defenderRec));
    { float d2 = -1.0f; PairDistSq(&d2); ClashTraceArm(d2 >= 0.0f ? sqrtf(d2) : -1.0f); }
}

// =============================================================================================
// sub_827E86B8 -- bind (the move's Init).
// =============================================================================================
static bool GateFail(const char* which, uint32_t a, uint32_t b) {
    static uint64_t last = 0;
    static const char* lastWhich = nullptr;
    if (which != lastWhich || GetTickCount64() - last > 2000) {
        last = GetTickCount64(); lastWhich = which;
        Log("[cc] bind REFUSED at gate '%s' (a=%08x b=%08x)", which, a, b);
    }
    return false;
}

static bool BindAndValidate(uint32_t localPlayerEnt) {
    const uint32_t mgr = FightManager();
    if (!mgr) return GateFail("no fight manager", 0, 0);
    g_localPlayerEnt = localPlayerEnt;                      // [D3]

    const uint32_t entA = DuellistA();       // sub_826CE038 / PC sub_7CCEC0
    const uint32_t entB = DuellistB();       // sub_826CE078 / PC sub_7CCEF0
    uint32_t recA = 0, recB = 0;
    __try {
        recA = GetRecord(mgr, entA, 0);
        recB = GetRecord(mgr, entB, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return GateFail("GetRecord threw", 0, 0); }
    if (!recA || !recB) return GateFail("no duellist record", recA, recB);

    uint8_t posA = 0, posB = 0;
    RdU8(recA + REC_POS_VALID, &posA);
    if (!posA) return GateFail("recA+0x25A (X360 +863)", recA, posA);
    RdU8(recB + REC_POS_VALID, &posB);
    if (!posB) return GateFail("recB+0x25A (X360 +863)", recB, posB);
    if (!HasController(recA)) return GateFail("recA controller", recA, 0);
    if (!HasController(recB)) return GateFail("recB controller", recB, 0);
    // [D6] record+0x348 (both) and fightMgr+2978: no PC field.
    const uint32_t packA = RecPack(recA), packB = RecPack(recB);
    if (!packA || !packB) return GateFail("DuelPackAddon (record+0x248)", packA, packB);

    const bool aIsPlayer = IsLocalPlayer(recA);             // [D3] controller vt[+444]
    State t = {};
    t.recA = recA; t.recB = recB;
    t.attackerRec = aIsPlayer ? recA : recB;
    t.defenderRec = aIsPlayer ? recB : recA;
    t.attackerEnt = RecEntity(t.attackerRec);
    t.defenderEnt = RecEntity(t.defenderRec);
    t.mashNodeLast = -1;
    s = t;

    if (g_host && g_host->GetDlcActionBlock) {              // [D4]
        uint32_t blkA = 0, blkB = 0;
        if (g_host->GetDlcActionBlock(packA, &blkA) && blkA) EnsureBlockInBank(RecActionComp(recA), blkA);
        if (g_host->GetDlcActionBlock(packB, &blkB) && blkB) EnsureBlockInBank(RecActionComp(recB), blkB);
    }

    ElikaToggle(1);
    FireDuelEvent(DE_WAIT_FOR_DUELNODE_START, s.attackerEnt, 0, 0);
    FireDuelEvent(DE_WAIT_FOR_DUELNODE_START, s.defenderEnt, 0, 0);
    const uint64_t now = GetTickCount64();
    s.introOverride = 0;
    s.timerStart = s.deadline = now;
    s.freezeRef  = 0;
    s.ratio      = 1.0f;
    s.windowLapsed = s.wasEarly = 0;

    float d2 = -1.0f; PairDistSq(&d2);
    const uint32_t ap = RecPack(s.attackerRec);
    Log("[cc] bind: attacker=%08x defender=%08x (A is player: %d) dist=%.2f | pack: "
        "TriggerClashDistance=%.3f MinimumSprintDistance=%.3f InputTimerLimit=%.3f MinimumSprintTime=%.3f "
        "-- sub_827E86B8", s.attackerEnt, s.defenderEnt, (int)aIsPlayer, d2 >= 0 ? sqrtf(d2) : -1.0f,
        TriggerClashDist(ap), PackFloat(ap, CA_MinSprintDist, -1.0f),
        PackFloat(ap, CA_InputTimerLimit, -1.0f), PackFloat(ap, CA_MinSprintTime, -1.0f));
    return true;
}

// =============================================================================================
// sub_827FCE98 -- Start(313) enter.
// =============================================================================================
static void StartEnter() {
    GraphLog(s.attackerEnt, CGST_FIGHT, CGST_CC_INSTIGATOR, CGST_CC_START, "attacker", "START");
    GraphLog(s.defenderEnt, CGST_FIGHT, CGST_CC_DEFENDER,   CGST_CC_START, "defender", "START");

    const uint32_t attPack = RecPack(s.attackerRec), defPack = RecPack(s.defenderRec);
    const float trig = TriggerClashDist(attPack);
    float d2 = 0.0f;
    if (PairDistSq(&d2) && d2 < trig * trig) {
        Log("[cc] START: %.2f < TriggerClashDistance %.2f -- clash (sub_827FCE98)", sqrtf(d2), trig);
        Clash();
        s.done = 1;
        return;
    }

    uint32_t off = CA_AttIntro;
    const uint32_t dir = (s.attackerRec == s.recA) ? CtrlCall(s.attackerRec, CTRL_DIRECTION) : 0;
    if (s.attackerRec == s.recA && dir != 0) {
        const bool weak = CtrlBool(s.attackerRec, CTRL_IS_WEAK);
        if (dir == 1)      off = weak ? CA_AttIntro_BackW  : CA_AttIntro_Back;
        else if (dir == 2) off = weak ? CA_AttIntro_LeftW  : CA_AttIntro_Left;
        else if (dir == 3) off = weak ? CA_AttIntro_RightW : CA_AttIntro_Right;
        else               off = weak ? CA_AttIntro_Weak   : CA_AttIntro;
    } else if (s.attackerRec == s.recA && CtrlBool(s.attackerRec, CTRL_IS_WEAK)) {
        off = CA_AttIntro_Weak;
    }
    const uint32_t tgt = TargetEnt();
    Play(s.attackerRec, ResolveAction(attPack, off, tgt), "START(313) attacker");

    const uint32_t dOff = (s.defenderRec == s.recA && CtrlBool(s.defenderRec, CTRL_IS_WEAK))
                              ? CA_DefIntro_Weak : CA_DefIntro;
    Play(s.defenderRec, ResolveAction(defPack, dOff, tgt), "START(313) defender");
    Log("[cc] START(313): dir=%u attacker off=%u defender off=%u -- sub_827FCE98", dir, off, dOff);
}

// sub_827E3DD0 -- Start -> Sprint.
static bool StartToSprint() {
    return ComponentFreeRec(s.attackerRec) || s.introOverride;
}

// sub_827EDCB8 -- (empty) -> Start.
static bool EmptyToStart() {
    const bool     weak = CtrlBool(s.attackerRec, CTRL_IS_WEAK);
    const uint32_t dir  = CtrlCall(s.attackerRec, CTRL_DIRECTION);
    const uint32_t pack = RecPack(s.attackerRec);

    float threshold = 0.0f;
    uint32_t arr = 0;
    if (RdU32(pack + CHARGE_BASE + (weak ? CA_QuickStepTimeW : CA_QuickStepTime), &arr) && arr && dir < 64)
        RdF32(arr + 4 * dir, &threshold);

    if (!IsLocalPlayer(s.recA)) return true;
    if (ComponentFreeRec(s.attackerRec)) return true;
    return ActionElapsedRec(s.attackerRec) > threshold;
}

// =============================================================================================
// sub_827FD370 -- Sprint(315) enter.
// =============================================================================================
static void SprintEnter() {
    GraphLog(s.attackerEnt, CGST_FIGHT, CGST_CC_INSTIGATOR, CGST_CC_SPRINT, "attacker", "SPRINT");
    GraphLog(s.defenderEnt, CGST_FIGHT, CGST_CC_DEFENDER,   CGST_CC_SPRINT, "defender", "SPRINT");

    const uint32_t attPack = RecPack(s.attackerRec), defPack = RecPack(s.defenderRec);
    const uint32_t tgt = TargetEnt();
    Play(s.attackerRec, ResolveAction(attPack, CA_AttackerCharge, tgt), "SPRINT(315) attacker charge");

    if (ComponentFreeRec(s.defenderRec))
        Play(s.defenderRec, ResolveAction(defPack, CA_DefWaitCharge, tgt), "SPRINT(315) defender wait-charge");
    else
        Log("[cc] SPRINT(315): defender busy -- wait-charge left to the update (sub_827FD370)");

    if (!IsLocalPlayer(s.recA)) return;

    const float trig  = TriggerClashDist(attPack);
    const float minS  = PackFloat(attPack, CA_MinSprintDist, 0.0f);
    const float reach = minS + trig;
    float d2 = 0.0f;
    if (PairDistSq(&d2) && d2 < reach * reach) {
        s.ratio = (minS != 0.0f) ? (sqrtf(d2) - trig) / minS : HUGE_VALF;
        if (s.ratio <= RATIO_LO || s.ratio >= RATIO_HI) {
            Log("[cc] SPRINT(315): dist %.2f ratio %.3f -- clash (sub_827FD370)", sqrtf(d2), s.ratio);
            Clash();
            s.done = 1;
        } else {
            const float mst  = PackFloat(attPack, CA_MinSprintTime, 0.0f);
            const float hold = (mst - ONE_FRAME) * (RATIO_HI / s.ratio) + ONE_FRAME;
            uint32_t tsm = 0;
            if (RdU32(ADDR_TIMESCALE_MGR, &tsm) && tsm) {
                __try { SetTimeScale(tsm, s.ratio, 0.0f, hold, 0.0f); }
                __except (EXCEPTION_EXECUTE_HANDLER) {}
            }
            Log("[cc] SPRINT(315): dist %.2f ratio %.3f -- time scale %.3f hold %.3f (sub_823C56C8)",
                sqrtf(d2), s.ratio, s.ratio, hold);
        }
    }

    if (!s.done) {
        const uint32_t mgr = FightManager();
        if (mgr) { __try { Broadcast2(mgr + FM_LISTENERS, 1, 0); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
        const uint64_t now = GetTickCount64();
        s.timerStart = now;
        s.deadline   = now + (uint64_t)(PackFloat(attPack, CA_InputTimerLimit, 0.0f) * 1000.0f);
        s.freezeRef  = 0;
        Log("[cc] SPRINT(315): mash window armed, +%llums -- sub_827FD370", s.deadline - s.timerStart);
    }
}

// sub_827E8AA8 -- Sprint exit: cancel the time-scale curve. That is all it does.
static void SprintExit() {
    uint32_t tsm = 0;
    if (RdU32(ADDR_TIMESCALE_MGR, &tsm) && tsm) {
        __try { ClearTimeScale(tsm); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}

// sub_827FD638's last block: node(entity(recA)+196)->[+20] = v.
static void SetMashNode(int32_t v) {
    const uint32_t ent = RecEntity(s.recA);
    uint32_t gm = 0;
    if (!ent || !RdU32(ADDR_GRAPH_MGR, &gm) || !gm) return;
    uint32_t node = 0;
    __try {
        const uint32_t idx = GraphChannelIndex(ent + ENT_GRAPH_CHANNEL);
        node = GraphChannelNode(gm, idx);
    } __except (EXCEPTION_EXECUTE_HANDLER) { node = 0; }
    if (!node) return;
    WrU32(node + GRAPH_NODE_MASH, (uint32_t)v);
    if (v != s.mashNodeLast) {
        s.mashNodeLast = v;
        Log("[cc] SPRINT: channel node %08x +20 = %d", node, v);
    }
}

// =============================================================================================
// sub_827FD638 -- Sprint update.
// =============================================================================================
static void SprintUpdate() {
    const uint32_t attPack = RecPack(s.attackerRec), defPack = RecPack(s.defenderRec);
    const uint32_t tgt = TargetEnt();

    if (ComponentFreeRec(s.attackerRec) && !s.windowLapsed)
        ReIssue(s.attackerRec, ResolveAction(attPack, CA_AttackerCharge, tgt), "SPRINT re-issue attacker");
    if (ComponentFreeRec(s.defenderRec) && !s.windowLapsed)
        ReIssue(s.defenderRec, ResolveAction(defPack, CA_DefWaitCharge, tgt), "SPRINT re-issue defender");

    const float trig = TriggerClashDist(attPack);
    float d2 = 0.0f;
    if (PairDistSq(&d2) && d2 < trig * trig && !s.done) {
        const uint32_t mgr = FightManager();
        if (IsLocalPlayer(s.recA) && mgr) {
            __try { Broadcast1(mgr + FM_CAMERA, 1); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        Log("[cc] SPRINT: %.2f < TriggerClashDistance %.2f -- clash (sub_827FD638)", sqrtf(d2), trig);
        Clash();
        s.done = 1;
    }

    if (IsLocalPlayer(s.recA)) {
        const bool pressed = TakePress();                   // [D2]
        const uint64_t now = GetTickCount64();
        const uint64_t ref = s.freezeRef ? s.freezeRef : now;
        if (pressed && ref < s.deadline) {
            s.timerStart = now;
            s.deadline   = now + (uint64_t)(PackFloat(attPack, CA_InputTimerLimit, 0.0f) * 1000.0f);
            s.freezeRef  = 0;
            ++s.mashes;
            SetMashNode(1);
        } else {
            SetMashNode(0);
        }
    }
}

// sub_827E8AB8 -- Sprint -> ReturnToWait, and the home of state[64]/state[65].
static bool SprintToRtW() {
    if (!s.windowLapsed) {
        bool expired = false;
        if (IsLocalPlayer(s.recA) && s.deadline != s.timerStart) {
            const uint64_t ref = s.freezeRef ? s.freezeRef : GetTickCount64();
            expired = (ref >= s.deadline);
        }
        s.windowLapsed = expired ? 1 : 0;
        if (expired) {
            const float p = ActionProgressRec(s.recA);
            s.wasEarly = (p < 0.5f) ? 1 : 0;
            s.lapsedSince = GetTickCount64();
            Log("[cc] state[64]: mash window lapsed after %u mash(es); action %.0f%% through so "
                "state[65]=%u -- sub_827E8AB8", s.mashes, p * 100.0f, s.wasEarly);
        }
    }
    if (!s.windowLapsed) return false;
    return (s.wasEarly && ActionProgressRec(s.recA) >= 0.5f) || ComponentFreeRec(s.recA);
}

// =============================================================================================
// sub_827EDDB0 -- ReturnToWait(314) enter.
// =============================================================================================
static void RtWEnter() {
    const uint32_t mgr = FightManager();
    if (mgr) { __try { Broadcast1(mgr + FM_CAMERA, 0); } __except (EXCEPTION_EXECUTE_HANDLER) {} }

    GraphLog(s.attackerEnt, CGST_FIGHT, CGST_CC_INSTIGATOR, CGST_CC_STOP, "attacker", "RTW");
    GraphLog(s.defenderEnt, CGST_FIGHT, CGST_CC_DEFENDER,   CGST_CC_STOP, "defender", "RTW");

    const bool weak = CtrlBool(s.attackerRec, CTRL_IS_WEAK);
    const uint32_t off = weak ? (s.wasEarly ? CA_AttRTW_EarlyW : CA_AttRTW_LateW)
                              : (s.wasEarly ? CA_AttRTW_Early  : CA_AttRTW_Late);
    const uint32_t tgt = TargetEnt();
    Play(s.attackerRec, ResolveAction(RecPack(s.attackerRec), off, tgt), "RTW(314) attacker");
    Play(s.defenderRec, ResolveAction(RecPack(s.defenderRec), CA_DefRTW, tgt), "RTW(314) defender");
    Log("[cc] RTW(314): weak=%d early=%u attacker off=%u -- sub_827EDDB0", (int)weak, s.wasEarly, off);
}

// sub_827E3E30 -- ReturnToWait update: both actions free -> state[8].
static void RtWUpdate() {
    if (ComponentFreeRec(s.attackerRec) && ComponentFreeRec(s.defenderRec)) s.done = 1;
}

// =============================================================================================
// The machine.
// =============================================================================================
static void Enter(Phase p) {
    s.phase = p;
    s.phaseStart = GetTickCount64();
    switch (p) {
        case PH_START:  StartEnter();  break;
        case PH_SPRINT: SprintEnter(); break;
        case PH_RTW:    RtWEnter();    break;
        default: break;
    }
}

// Ticked while the fight manager holds our move as RUNNING ([D1]).
static void Step() {
    const uint64_t now = GetTickCount64();

    // [D5]
    if (!g_forceDone) {
        if (!s.done) {
            const bool stallable = s.phase != PH_SPRINT || s.windowLapsed;
            const uint64_t since = (s.phase == PH_SPRINT) ? s.lapsedSince : s.phaseStart;
            if (stallable && since && now - since > 6000) {
                Log("[cc] [D5] SAFETY: phase %d made no progress for 6 s -- slot 6 will report done", (int)s.phase);
                g_forceDone = true;
            }
        } else if (s.doneSince && now - s.doneSince > 15000) {
            Log("[cc] [D5] SAFETY: state[8] set 15 s ago and a controller never reported ready");
            g_forceDone = true;
        }
    }
    if (g_forceDone || s.phase == PH_IDLE) return;

    switch (s.phase) {
        case PH_EMPTY:
            if (EmptyToStart()) Enter(PH_START);        // sub_827EDCB8
            break;
        case PH_START:
            if (StartToSprint()) Enter(PH_SPRINT);      // sub_827E3DD0
            break;
        case PH_SPRINT:
            SprintUpdate();                             // sub_827FD638
            if (SprintToRtW()) {                        // sub_827E8AB8
                SprintExit();                           // sub_827E8AA8
                Enter(PH_RTW);
            }
            break;
        case PH_RTW:
            RtWUpdate();                                // sub_827E3E30
            break;
        default: break;
    }

    if (s.done && !s.doneSince) {
        s.doneSince = now;
        Log("[cc] state[8] set in phase %d -- the fight manager polls slot 6 (controllers vt[+144])",
            (int)s.phase);
    }
}

// =============================================================================================
// The engine-side move object. Base-class vtable layout (PC 0x00D5478C / X360 0x820456CC):
//     0 dtor(flags)   1 Init(mgr)   2 HSM root   3 build   4 accept   5 begin   6 done   7 end
// The fight manager only ever calls 0, 2, 4, 5, 6 and 7 on a move (every reader of +1908/+1912).
// Slots 8.. are copied from the base vtable so the table has the engine's shape.
// All slots are __thiscall; __fastcall with an unused EDX parameter is the same ABI.
// =============================================================================================
static uint32_t __fastcall MoveSlot0_Dtor(uint32_t self, uint32_t, uint32_t /*flags*/) {
    // sub_7FABA0 calls vt[0](0) and then frees the memory through the allocator itself.
    if (self == g_moveObj) { g_moveObj = 0; g_moveRunning = false; }
    Log("[cc] move %08x destroyed by the fight manager (sub_7FABA0)", self);
    return self;
}
static bool __fastcall MoveSlot1_Init(uint32_t self, uint32_t, uint32_t mgr) {
    WrU32(self + 4, mgr);      // sub_7C8B40: this[1] = mgr
    return true;
}
static uint32_t __fastcall MoveSlot2_Hsm(uint32_t, uint32_t) { return 0; }   // [D1]
static void __fastcall MoveSlot3_Build(uint32_t, uint32_t) {}
static bool __fastcall MoveSlot4_Accept(uint32_t, uint32_t) {
    return HookAccept();                                             // sub_827E3B88
}
static void __fastcall MoveSlot5_Begin(uint32_t self, uint32_t) {
    HookBegin();                                                     // sub_827E3C28
    g_moveRunning = true;
    Log("[cc] move %08x accepted -> begin (sub_827E3C28); fight manager promotes it to RUNNING", self);
    RootEnter();                                                     // sub_827E88F8
    Enter(PH_EMPTY);
}
// The fight manager evaluates slot 6 (sub_7C89C0) from inside its own update on every frame the move
// is RUNNING, so this is where the machine is ticked -- the same frame phase console's fight manager
// runs the move's HSM in. Ticking it from the host's PeekMessage hook instead played and replaced
// actions outside the engine's update; the render thread then called into an effect object that had
// just been released (C0000005 in sub_425A90 on the d3d9 thread, twice, both right after StartMove
// out of a live JumpStep). At most one step per game-clock value (qword_F33318).
static uint64_t g_lastStepClock = ~0ull;
static bool __fastcall MoveSlot6_Done(uint32_t self, uint32_t) {
    if (g_moveRunning && self == g_moveObj) {
        uint32_t lo = 0, hi = 0;
        RdU32(0x00F33318, &lo);
        RdU32(0x00F3331C, &hi);
        const uint64_t clock = (static_cast<uint64_t>(hi) << 32) | lo;
        if (clock != g_lastStepClock) {
            g_lastStepClock = clock;
            g_pressTaken = false;
            Step();
            if (!g_pressTaken) TakePress();                          // [D2]
        }
    }
    return HookIsDone();                                             // sub_827E3CA0
}
static void __fastcall MoveSlot7_End(uint32_t self, uint32_t) {
    const Phase ph = s.phase;
    const uint32_t mashes = s.mashes;
    HookEnd();                                                       // sub_827E3D58
    if (ph == PH_SPRINT) SprintExit();                               // the machine's teardown
    RootExit();
    Log("[cc] move %08x ended (slot 7, after DuelEvent 70 from sub_7E8500): phase %d, %u mash(es)%s",
        self, (int)ph, mashes, g_forceDone ? " [D5 forced]" : "");
    memset(&s, 0, sizeof(s));
    g_forceDone = false;
}

static uint32_t g_moveVtable[24] = {};

static void BuildMoveVtable() {
    if (g_moveVtable[0]) return;
    for (int i = 0; i < 24; ++i) {
        uint32_t v = 0;
        RdU32(ADDR_MOVE_BASE_VT + 4 * i, &v);
        g_moveVtable[i] = v;
    }
    g_moveVtable[0] = (uint32_t)&MoveSlot0_Dtor;
    g_moveVtable[1] = (uint32_t)&MoveSlot1_Init;
    g_moveVtable[2] = (uint32_t)&MoveSlot2_Hsm;
    g_moveVtable[3] = (uint32_t)&MoveSlot3_Build;
    g_moveVtable[4] = (uint32_t)&MoveSlot4_Accept;
    g_moveVtable[5] = (uint32_t)&MoveSlot5_Begin;
    g_moveVtable[6] = (uint32_t)&MoveSlot6_Done;
    g_moveVtable[7] = (uint32_t)&MoveSlot7_End;
}

// =============================================================================================
// The console's charge trigger for the PLAYER: X360 sub_827C1968's jump branch and controller
// slot 109 (sub_826DDF20). See engine.h, "the console charge TRIGGER".
// =============================================================================================
static char g_gateWhy[256];

// Crash-proof trace: its own file, flushed per line, so the last step before a fault survives.
static void Trace(const char* fmt, ...) {
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    char* sl = strrchr(path, '\\');
    if (sl) strcpy_s(sl + 1, MAX_PATH - (sl + 1 - path), "chargeclash_trace.txt");
    FILE* f = nullptr;
    if (fopen_s(&f, path, "a") != 0 || !f) return;
    fprintf(f, "%llu ", GetTickCount64());
    va_list ap; va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fflush(f);
    fclose(f);
}

static bool GateNo(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(g_gateWhy, sizeof(g_gateWhy), fmt, ap);
    va_end(ap);
    return false;
}

// X360 sub_826DDF20 -- "may this duel charge". rec = the player's duel record.
static bool Slot109MayCharge(uint32_t mgr, uint32_t rec, uint32_t ent) {
    // X360 sub_82747150 fills the controller from the record: +12 = record+0x348 (the DuelPack),
    // +16 = record+0x34C (the DuelPackAddon). PC's twin sub_82D2E0 has one pack field and stores
    // it at +12 only (`duel+0x74 = record+0x248`), +16 stays null. PC's pack IS the addon, so
    // both of console's reads -- a1[4] (QuickStepTime) and a1[3]+268 -- come from controller+12.
    uint32_t ctrl = 0, ctrlPack = 0, ctrlDuelPack = 0;
    RdU32(rec + REC_CONTROLLER, &ctrl);
    if (!ctrl) return GateNo("slot109: no controller");
    RdU32(ctrl + 12, &ctrlPack);                                     // a1[4] on X360, merged on PC
    if (!ctrlPack) return GateNo("slot109: controller+12 (pack) is null");
    if (CtrlBool(rec, CTRL_IS_WEAK)) return GateNo("slot109: vt[+404] (weak) is set");

    uint32_t pending = 0, pendingType = 0;
    RdU32(mgr + FM_PENDING_MOVE, &pending);
    RdU32(mgr + FM_PENDING_TYPE, &pendingType);
    if (pending || pendingType) return GateNo("slot109: fight manager has a pending move");

    const bool s6 = CtrlBool(rec, CTRL_SUBSTATE_6);
    const bool s7 = CtrlBool(rec, CTRL_SUBSTATE_7);
    const bool s16 = CtrlBool(rec, CTRL_SUBSTATE_JUMPSTEP);
    if (!(s6 || !s7 || !s16)) return GateNo("slot109: sub-state gate");

    static const int32_t kPlayerChannel[3] = { 1, 0, 0 };
    bool isPlayerChannel = false;
    __try { isPlayerChannel = ChannelIs(ent + ENT_GRAPH_CHANNEL, kPlayerChannel); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return GateNo("slot109: channel test faulted"); }
    if (!isPlayerChannel) return true;                               // console returns 1 here

    const uint32_t dir = CtrlCall(rec, CTRL_DIRECTION);
    if (dir != 0) return GateNo("slot109: direction %u (console needs 0)", dir);

    float threshold = 0.0f;
    uint32_t arr = 0;
    if (!RdU32(ctrlPack + CHARGE_BASE + CA_QuickStepTime, &arr) || !arr || !RdF32(arr, &threshold))
        return GateNo("slot109: controller+16 pack %08x has no QuickStepTime", ctrlPack);
    float minDist = 0.0f;
    RdU32(ctrl + 12, &ctrlDuelPack);
    if (!ctrlDuelPack || !RdF32(ctrlDuelPack + PACK_CHARGE_MIN_DIST, &minDist))
        return GateNo("slot109: controller+12 has no DuelPack");

    if (!s16) return GateNo("slot109: not in JumpStep (sub-state 16)");
    const float elapsed = ActionElapsedRec(rec);
    if (!(elapsed < threshold))
        return GateNo("slot109: jump step too far along (%.3f >= QuickStepTime %.3f)", elapsed, threshold);
    float d2 = 0.0f;
    if (!PairDistSq(&d2)) return GateNo("slot109: no pair distance");
    if (!(d2 > minDist * minDist))
        return GateNo("slot109: too close (%.2f <= %.2f)", sqrtf(d2), minDist);
    return true;
}

// X360 sub_827C1968's jump branch, from the press to slot 110.
static bool ConsoleChargeGate(uint32_t playerEnt) {
    g_gateWhy[0] = 0;
    Trace("gate: press, player=%08x", playerEnt);
    const uint32_t mgr = FightManager();
    if (!mgr || !playerEnt) return GateNo("no fight manager / player");

    uint32_t rec = 0, rec1 = 0, opp = 0, oppRec0 = 0, oppRec1 = 0, attack = 0;
    __try {
        rec  = GetRecord(mgr, playerEnt, 0);
        rec1 = GetRecord(mgr, playerEnt, 1);
        opp  = OpponentOf(mgr, playerEnt);
        if (opp) { oppRec0 = GetRecord(mgr, opp, 0); oppRec1 = GetRecord(mgr, opp, 1); }
        attack = OpponentAttack(mgr, playerEnt);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return GateNo("record lookups faulted"); }
    if (!rec) return GateNo("player has no duel record");

    // sub_826CED58: record(player, 1) && (live ? +0x258 : 1) -> the input path is skipped entirely
    if (rec1) {
        uint8_t live = 0, busy = 0;
        RdU8(rec1 + REC_POS_VALID, &live);
        RdU8(rec1 + 0x258, &busy);
        if (!live || busy) return GateNo("sub_826CED58: player record busy");
    }

    uint32_t sel = 0, selState = 0;
    uint8_t attackFlag = 0;
    if (oppRec1) RdU32(oppRec1 + REC_SELECTOR, &sel);
    const bool haveSelState = sel && RdU32(sel + SEL_STATE, &selState);
    if (attack) RdU8(attack + ATTACK_FLAG94, &attackFlag);

    const bool v16 = (haveSelState && (int32_t)selState <= 1) || (attack && attackFlag);
    if (!v16) return GateNo("v16: opponent selector state %d, attack %08x flag94 %u",
                            haveSelState ? (int32_t)selState : -1, attack, attackFlag);

    if (CtrlBool(rec, CTRL_VAULT_AVAILABLE))
        return GateNo("vault available (controller vt[+408]) -- console vaults instead");

    bool v17 = false;
    if ((haveSelState && selState == 1) || (attack && attackFlag)) {
        uint8_t live = 0;
        if (oppRec0 && RdU8(oppRec0 + REC_POS_VALID, &live) && live && HasController(oppRec0) &&
            CtrlBool(oppRec0, CTRL_OPPONENT_BUSY))
            v17 = true;
    }
    if (v17) return GateNo("v17: opponent controller vt[+264] busy");

    if (!Slot109MayCharge(mgr, rec, playerEnt)) return false;

    // the path check
    if (opp) {
        alignas(16) static float selfPos[4];
        alignas(16) static float oppPos[4];
        alignas(16) static float dir[4];
        alignas(16) static uint8_t pathBuf[512];
        bool hit = false;
        // Positions: sub_41C6F0 returns row 3 of the entity transform with w = 0, but it reaches the
        // transform through sub_97A110, which REFRESHES a dirty scene node first. We run at
        // PeekMessage time, not inside the engine's update, and that write raced the scene thread
        // (C0000005, EIP=0x18 in sub_425A90 on the traversal thread). EntityPos reads the same row
        // without the refresh.
        if (!EntityPos(playerEnt, selfPos) || !EntityPos(opp, oppPos))
            return GateNo("path check: positions unreadable");
        selfPos[3] = 0.0f; oppPos[3] = 0.0f;
        Trace("gate: path check self=(%.2f %.2f %.2f) opp=(%.2f %.2f %.2f)",
              selfPos[0], selfPos[1], selfPos[2], oppPos[0], oppPos[1], oppPos[2]);
        __try {
            for (int i = 0; i < 4; ++i) dir[i] = oppPos[i] - selfPos[i];
            if (!VecNearZero(dir, 0.0005f)) {
                uint32_t ent116 = 0;
                RdU32(playerEnt + 116, &ent116);
                const float len = VecLength(dir);
                const float radius = DuelRadius(playerEnt);
                Trace("gate: raycast begin ent116=%08x len=%.2f radius=%.2f", ent116, len, radius);
                PathBufCtor(pathBuf);
                hit = PathHit(mgr, ent116, selfPos, dir, len, radius, pathBuf, 14);
                PathBufDtor(pathBuf);
                Trace("gate: raycast end hit=%d", (int)hit);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { return GateNo("path check faulted %08X", GetExceptionCode()); }
        if (hit) return GateNo("path to the opponent is blocked (sub_7E8680)");
    }
    return true;
}

// Console: controller slot 110 -> StartMove(fightMgr, 16) -> factory -> Init. See [D1].
static bool StartChargeMove(uint32_t localPlayerEnt) {
    const uint32_t mgr = FightManager();
    if (!mgr) return false;
    uint32_t pending = 0, pendingType = 0, running = 0;
    RdU32(mgr + FM_PENDING_MOVE, &pending);
    RdU32(mgr + FM_PENDING_TYPE, &pendingType);
    RdU32(mgr + FM_RUNNING_MOVE, &running);
    if (pending || pendingType)                                      // sub_826DDF20's gate
        return GateFail("slot 109: the fight manager already has a pending move", pending, pendingType);

    // Console allocates, then runs Init, and destroys the object if Init fails. Running the bind first
    // gives the same outcome without allocating (and freeing) an engine object on every refused press.
    if (!BindAndValidate(localPlayerEnt)) {
        memset(&s, 0, sizeof(s));
        return false;
    }
    BuildMoveVtable();
    const uint32_t obj = EngineAllocMove(16);
    if (!obj) {
        Log("[cc] engine allocator returned no memory for the move -- undoing the bind");
        ElikaToggle(0);
        memset(&s, 0, sizeof(s));
        return false;
    }
    WrU32(obj, (uint32_t)g_moveVtable);                              // sub_7C8B20 + our vtable
    WrU32(obj + 4, 0);
    WrU8(obj + 8, 0);
    MoveSlot1_Init(obj, 0, mgr);
    g_moveObj = obj;
    g_moveRunning = false;
    g_movePendingT = GetTickCount64();
    WrU32(mgr + FM_PENDING_MOVE, obj);
    WrU32(mgr + FM_PENDING_TYPE, MOVE_TYPE_COMPLEX_CHARGE);
    Log("[cc] StartMove(fightMgr, 16): move %08x pending (fightMgr+%u), running slot was %08x -- "
        "sub_826EA478", obj, FM_PENDING_MOVE, running);
    return true;
}

// =============================================================================================
// X360 sub_826D1548 <-> PC sub_7CEDF0 -- the duel's resume-state enter, with console's request-2 case.
//
// The clash (sub_827F5DA0) tells both duels `controller->vt[0](2)`, i.e. `*(duel+0x64)+0x38 = 2`.
// When the duel next enters its resume dispatcher, console picks where to resume from that value:
//
//     X360 sub_826D1548                         PC sub_7CEDF0 (before)
//     1 -> duel + 0x3290                        1 -> duel + 0x30F0
//     2 -> player ? duel + 0x29A8 : + 0x1180    (no case)
//     * -> duel + 0x7F8                         * -> duel + 0x7B8
//     store at duel + 0x6E8                     store at duel + 0x6A8
//
// PC's duel HAS both request-2 targets -- aligned by the builders (X360 sub_82748170 / PC sub_82F240):
//     +0x29A8 <-> PC +0x2808: parent link +0x280C, first child +0x2850 = sub_8134D0 (twin of
//              sub_8272D388, sub-state 5), sub-containers holding sub_803440 (ComplexAttack response),
//              sub_803600 (struggle), sub_8037E0, each linked back to +0x2808.
//     +0x1180 <-> PC +0x1050: active-child slot +0x1088 (X360 +0x11B8), first child sub_8125D0
//              (twin of sub_8272C150).
// Only the selection was missing, so without it the Prince resumed at +0x7B8 (his ordinary set) and the
// clash waited for a dash to reach ComplexAttack on its own.
//
// "Is player": X360 sub_8251BEE0(*(duel+0x48)) = channel{1,0,0} of that entity. PC caches the same
// entity at duel+0x6C (sub_7F50D0) and sub_813550 makes this exact test as sub_840A00(ent+0xC4, {1,0,0}).
// X360 also clears byte +0x4C1, a DLC-only field PC's duel does not have -- not written.
// Everything else below is sub_7CEDF0 instruction for instruction.
// =============================================================================================
static const uint32_t ADDR_DUEL_RESUME_ENTER = 0x007CEDF0;
static const uint8_t  kResumeEnterHead[6]    = { 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x74 };
static uint8_t        g_resumeSaved[5]       = {};
static bool           g_resumeHooked         = false;

static int __fastcall DuelResumeEnter(uint32_t duel, uint32_t /*edx*/) {
    // mov eax,[esi+74h]; test; jz; add eax,194h; jz; mov eax,[eax+8]; mov [esi+144h],eax
    const uint32_t pack = *reinterpret_cast<uint32_t*>(duel + 0x74);
    if (pack && pack + 0x194)
        *reinterpret_cast<uint32_t*>(duel + 0x144) = *reinterpret_cast<uint32_t*>(pack + 0x194 + 8);

    // ctrl = duel+68h; ctrl->vt[1F0h](1)
    const uint32_t ctrl = duel + 0x68;
    reinterpret_cast<void (__thiscall*)(uint32_t, int)>(
        *reinterpret_cast<uint32_t*>(*reinterpret_cast<uint32_t*>(ctrl) + 0x1F0))(ctrl, 1);

    const uint32_t reqObj = *reinterpret_cast<uint32_t*>(duel + 0x64);
    const int32_t  req    = *reinterpret_cast<int32_t*>(reqObj + 0x38);
    uint32_t target;
    if (req == 1) {
        target = duel + 0x30F0;
    } else if (req == 2) {                                         // console's case, ported
        static const int32_t kPlayerChannel[3] = { 1, 0, 0 };
        const uint32_t ent = *reinterpret_cast<uint32_t*>(duel + 0x6C);
        const bool isPlayer = ent && ChannelIs(ent + ENT_GRAPH_CHANNEL, kPlayerChannel);
        target = duel + (isPlayer ? 0x2808u : 0x1050u);
        Log("[cc] duel %08x resume: request 2 -> %s state +0x%X (sub_826D1548)", duel,
            isPlayer ? "player" : "AI", isPlayer ? 0x2808u : 0x1050u);
    } else {
        target = duel + 0x7B8;
    }
    *reinterpret_cast<uint32_t*>(duel + 0x6A8) = target;

    // ctrl->vt[0](0) -- clears the request
    return reinterpret_cast<int (__thiscall*)(uint32_t, int)>(
        *reinterpret_cast<uint32_t*>(*reinterpret_cast<uint32_t*>(ctrl)))(ctrl, 0);
}

static void InstallDuelResumeHook() {
    const uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_DUEL_RESUME_ENTER);
    if (IsBadReadPtr(p, 6) || memcmp(p, kResumeEnterHead, 6) != 0) {
        Log("[cc] sub_7CEDF0 head does not match the analysed bytes -- request-2 resume NOT installed");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_DUEL_RESUME_ENTER), 5, PAGE_EXECUTE_READWRITE, &old)) {
        Log("[cc] VirtualProtect(sub_7CEDF0) failed %lu", GetLastError());
        return;
    }
    memcpy(g_resumeSaved, p, 5);
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&DuelResumeEnter) -
                                             (ADDR_DUEL_RESUME_ENTER + 5));
    uint8_t jmp[5] = { 0xE9, 0, 0, 0, 0 };
    memcpy(jmp + 1, &rel, 4);
    memcpy(reinterpret_cast<void*>(ADDR_DUEL_RESUME_ENTER), jmp, 5);
    VirtualProtect(reinterpret_cast<void*>(ADDR_DUEL_RESUME_ENTER), 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(ADDR_DUEL_RESUME_ENTER), 5);
    g_resumeHooked = true;
    Log("[cc] sub_7CEDF0 -> DuelResumeEnter installed (X360 sub_826D1548's request-2 resume)");
}

static void RemoveDuelResumeHook() {
    if (!g_resumeHooked) return;
    DWORD old = 0;
    if (VirtualProtect(reinterpret_cast<void*>(ADDR_DUEL_RESUME_ENTER), 5, PAGE_EXECUTE_READWRITE, &old)) {
        memcpy(reinterpret_cast<void*>(ADDR_DUEL_RESUME_ENTER), g_resumeSaved, 5);
        VirtualProtect(reinterpret_cast<void*>(ADDR_DUEL_RESUME_ENTER), 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(ADDR_DUEL_RESUME_ENTER), 5);
    }
    g_resumeHooked = false;
}

// =============================================================================================
// Exports
// =============================================================================================
extern "C" __declspec(dllexport) bool ChargeClashInit(const ChargeClashHost* host) {
    if (!host || host->abiVersion != CHARGECLASH_ABI_VERSION ||
        host->size < sizeof(ChargeClashHost)) {
        OutputDebugStringA("[chargeclash] ABI mismatch; refusing to initialise\n");
        return false;
    }
    g_host = host;
    memset(&s, 0, sizeof(s));
    Log("[cc] chargeclash.dll init (ABI %u). ComplexCharge registered as fight-manager move 16 -- "
        "X360 port, build 2026-09-13f", host->abiVersion);
    InstallDuelResumeHook();
    return true;
}

extern "C" __declspec(dllexport) void ChargeClashTick(void) {
    if (!g_host) return;
    g_pressTaken = false;

    // The stun outlives the move: the charge ends at the clash and the defender stays stunned for
    // StunnedDurationSec afterwards, so this cannot live in Step() (which only runs while the fight
    // manager holds our move as RUNNING).
    StunTick();
    ClashTraceTick();

    if (g_moveObj) {
        const uint32_t mgr = FightManager();
        uint32_t pending = 0, running = 0;
        if (mgr) { RdU32(mgr + FM_PENDING_MOVE, &pending); RdU32(mgr + FM_RUNNING_MOVE, &running); }
        if (running == g_moveObj) {
            return;         // ticked from slot 6, inside the fight manager's update (see MoveSlot6_Done)
        } else if (pending == g_moveObj) {
            if (GetTickCount64() - g_movePendingT > 5000) {                  // [D5]
                Log("[cc] [D5] SAFETY: move %08x never accepted in 5 s -- withdrawing it", g_moveObj);
                WrU32(mgr + FM_PENDING_MOVE, 0);
                WrU32(mgr + FM_PENDING_TYPE, 0);
                ElikaToggle(0);
                memset(&s, 0, sizeof(s));
                g_moveObj = 0;
            }
        } else if (!g_moveRunning) {
            // neither slot holds it and it never ran: someone else cleared the pending slot
            Log("[cc] move %08x vanished from the fight manager before running", g_moveObj);
            memset(&s, 0, sizeof(s));
            g_moveObj = 0;
        }
        if (!g_pressTaken) TakePress();     // [D2] an unread edge does not survive the tick
        return;
    }

    // [D1] the entry point.
    if (!TakePress()) return;

    uint32_t prince = 0, enemy = 0;
    if (!g_host->GetDuellists(&prince, &enemy) || !prince) {
        static uint64_t last = 0;
        if (GetTickCount64() - last > 2000) {
            last = GetTickCount64();
            Log("[cc] jump press seen but the host cannot name the local player yet");
        }
        return;
    }
    if (!ConsoleChargeGate(prince)) {                      // X360 sub_827C1968 / sub_826DDF20
        Trace("gate: no -- %s", g_gateWhy);
        Log("[cc] jump press: no charge -- %s (the game's own jump/vault proceeds)", g_gateWhy);
        return;
    }
    Trace("gate: PASSED -> StartMove(16)");
    Log("[cc] jump press -> sub_827C1968 gate passed -> slot 110 -> StartMove(16) "
        "(localPlayer=%08x, duellists=%08x/%08x)", prince, DuellistA(), DuellistB());
    StartChargeMove(prince);
}

extern "C" __declspec(dllexport) void ChargeClashShutdown(void) {
    RemoveDuelResumeHook();
    g_host = nullptr;
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_DETACH) ChargeClashShutdown();
    return TRUE;
}
