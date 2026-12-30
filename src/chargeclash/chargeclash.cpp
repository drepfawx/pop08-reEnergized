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
//      WHEN THE MACHINE EXITS (2026-09-22). An engine HSM would also be TORN DOWN at a precise moment,
//      and the emulation has to reproduce it. sub_7F4B00 hangs the move's HSM under the fight manager's
//      RUNNING state (+0xCF8, root at +0xD30). sub_82EC80 wires that state's way out as the transition
//      at +0xDA8: guard loc_7C89C0 = move slot 6 ("done"), action sub_7E8500 = DuelEvent 70 to every
//      duellist. The parent state +0xD40's exit, loc_7FAC40, is what calls slot 7 and destroys the move
//      (sub_7FABA0) -- later. So on console, the frame slot 6 first answers true:
//          1. the move's HSM exits:  sprint exit sub_827E8AA8, then ROOT exit sub_827E89B0, which pops
//             the collision layer the root enter pushed (sub_821A2DA0 on CharacterComponent+116);
//          2. sub_7E8500: DuelEvent 70 -> the duels resume (request 2) into ComplexAttack(4) /
//             ComplexAttackDefense(5), whose enters (PC sub_812E00 / sub_8134D0) SET layer 20,
//             CharacterNoCharacterCollision (sub_844160; X360 sub_82187660);
//          3. slot 7, destroy.
//      This file used to run 1 inside 3, so its pop landed after 2 and put both duellists back on
//      layer 5 (Character) for the whole complex attack. The attack starts with both roots on one
//      point (sub_8028C0), so collision pushed the capsules apart to whichever side, and when the
//      Warrior landed behind the Prince his stagger walked him into the Prince's back and held him
//      there at 1.68 -- the pass-through (log: SETLAYER 20->20 from 0x812E57/0x813540, then 20->5 from
//      our pop, then "move ended (slot 7)"). The teardown now runs when slot 6 returns true, as the
//      engine HSM's would; slot 7 still runs it for a move that ends any other way.
//      DELETE IT WHEN: the machine is rebuilt on PC's HSM classes (the duel builder sub_82F240 shows
//      the API) and the slot 109/110 logic is hooked into the duel.
//
// [D2] THE MASH READ.  Always on.
//      Console reads the jump button through sub_8277A268(inputObj, 0). PC's leaf has not been found;
//      the host samples the pad and hands us edges. An edge nobody consumed this tick is discarded.
//
// [D3] THE INSTIGATOR PREDICATE.  Forced by the missing slot group.
//      Console asks `record->controller->vtable[+444]()`, which is slot 111 = `return this[+0x459]`
//      (X360 sub_8272A3C0, verified: `lbz r3, 0x459(r3); blr`), the flag slot 110 (sub_826EC6B0,
//      `stb r11, 0x459(r3); StartMove(fightMgr, 16)`) sets on the duel that asked for the charge.
//      PC's duel has neither the slot nor the field, so the flag lives here instead: the ENTITY whose
//      duel asked for the charge, recorded where slot 110 writes +0x459 and compared where slot 111 is
//      read. Console reads slot 111 in sub_827E86B8 (the bind), sub_827EDCB8 and sub_827FD370 -- the
//      three sites this file calls Instigator() from, all on record A, matching the `lwz rN, 0x1BC(..)`
//      reads in those functions.
//
//      2026-09-21: this used to answer "is this record's entity the LOCAL PLAYER's", which was true
//      only because the charge was never asked for by anyone else. Console's flag is set by whichever
//      duel invoked slot 110, player or AI, so the predicate is now the instigator rather than the
//      player. For the player-initiated charge the value is identical -- the entity recorded is the
//      player's -- so that path is unchanged; the difference only appears when an AI duel instigates,
//      which is [D7].
//
//      One detail differs deliberately. A full-range scan finds exactly two accesses to +0x459 in the
//      whole duel code -- the `stb` in slot 110 and the `lbz` in slot 111 -- so console NEVER clears
//      the flag: it is per-controller, set once, and a stale value on one duel cannot be read as
//      another duel's. Ours is a single global entity, so a stale value would outlive its duel. It is
//      overwritten by the next StartChargeMove before anything reads it, and the three read sites all
//      run only inside the charge state machine, so this is belt-and-braces rather than a fix: we
//      clear it when the bind refuses and the charge therefore never started.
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
// [D6] ONE BIND GATE PC HAS NO FIELD FOR.  sub_827E86B8 requires, in order (0x827E8750..0x827E878C):
//          recX+0x348 != 0 and recY+0x348 != 0      (the duel pack, IsA DuelPack -- X360 sub_826D96E0)
//          fightMgr+0xBA2 != 0
//          recA+0x34C != 0 and recB+0x34C != 0      (the SAME pack, but only if it IsA DuelPackAddon --
//                                                    sub_826D9728; set together in sub_826DB9A0)
//      PC keeps one pack pointer (record+0x248) and no +0x34C, so the two +0x34C tests are made as a
//      type test on it: the pack must be a DuelPackAddon (its class descriptor's name, vt slot 5 ->
//      +32), not the base-game DuelPack (vtable 0x00D6D204). A fight whose Prince carries a plain
//      DuelPack therefore has no charge from either side, as on console -- that is the first Mourning
//      King fight, where the Prince's pack has neither QuickStepTime nor a ComplexAttackResponse, and
//      where MK used to charge and then hang the QTE (2026-09-22). fightMgr+0xBA2 (set through
//      X360 sub_8275AE60) has not been located on PC and is still skipped.
//
// [D7] THE ENEMY ASKS FOR THE CHARGE.  on by default; cfg `cc_no_enemy_charge` switches it off.
//      Console's enemy decides to charge inside X360 sub_82739E20, the approach link of the goal's
//      per-tick behaviour chain sub_8273E540. PC's chain is sub_82A0C0 and its approach link is
//      sub_81E7C0 -- the same function with exactly one piece cut out. Where console runs the charge
//      branch, PC just returns 0:
//          if (!ctrl->vt[188]() && (timer@+1264 running || !sub_7C89E0(FM) || FM[1900] > engage^2))
//              return 0;                                  // 0x81E8B3 `ja loc_81EAAE`
//      Only the third arm (out of engage range) is where console does charge work -- in the first
//      two it re-checks the timer / sub_826CDEE0 and leaves. So that one `ja` is retargeted at a stub
//      that runs console's branch with esi = the goal and then continues to loc_81EAAE, the same
//      `return 0` console reaches. It therefore runs exactly when, and only when, console runs it.
//
//      Console's branch, per goal (a1 = goal, row = GoalDifficultySettings[difficulty]):
//          addon = *(GoDuelData + 96); if (!addon) return;
//          if (!armed[+1911] || FM[pairDist^2] <= row.MinDist^2 || !ctrl->slot109()) {
//              if (timer idle)                    timer = now .. now + row.Delay s
//              else if (now >= deadline && ent)   send event 72, reason 5
//              return;
//          }
//          if (target position degenerate || !sub_826EAB00(path, 14))
//              { ctrl->slot110(); timer idle; armed = 0; }
//      and event 72 (sub_82742D28 case 70) is the roll:
//          p = {reason 0: 1.0, 1: row+16, 3: row+24, 5: row+32, 6: row+36, else 0.0}
//          r = LCG(*dword_F3336C + 4) & 0x0FFFFFFF, * 2^-28          (the game's shared RNG)
//          if (r <= p) { timer = now .. now + row.Delay s; armed = 1; }
//      A failed roll does not restart the timer, so after the delay it re-rolls every AI tick: a
//      per-tick probability. The row is GoalDifficultySettingsAddon (52 bytes, ctor sub_82714250),
//      reached as addon + 4 + 52*difficulty (the same indexing the weak-state port proved), which
//      makes MinDist Val1 (+8), Delay Val2 (+12), the reason-1/3/5/6 probabilities Val3/Val5/Val7/Val8.
//      Difficulty is PC fightMgr+0x880 (the rating, 0..4), which is why a charge gets likelier as the
//      fight goes against the player. X360 sub_8272ECF0 clears the arm and the timer when the goal
//      starts; its PC twin is sub_8143E0 (same `+60 = 0`, `+944 = -1`, `+1904` writes).
//
//      What differs from console, and why:
//        * WHERE the state lives. Console keeps the arm byte at goal+1911 and the timer at +1912..1935.
//          PC's goal uses those bytes for something else (its ctor sub_837240 stores a vtable pointer
//          at +1912), so the arm flag and timer are kept here, keyed by goal.
//        * HOW event 72 arrives. Console sends it through the entity (sub_8218BD40) and the goal's
//          dispatcher routes it to case 70; the branch calls the handler directly with the goal.
//        * WHICH reasons fire. Reason 5 (the re-arm timer) and reason 0: X360 sub_82746980 (the join,
//          PC sub_82CD30) sends event 72 reason 0 to the joining enemy when StartWithClash (FM+2981)
//          is set, and clears it. p = 1.0, so the fight opens armed: the enemy charges as soon as he is
//          out of MinDist with a clear path, the approach timer being reset too. Here the join notes
//          the entity and both are applied on that enemy's first approach-link call (see SwcDeliver). Reason 6 comes from the block, sub_8270A648 (ported onto PC's
//          twin sub_7D33A0, see InstallBlockReason6); reason 3 from sub_8273F5B0, which PC does not have.
//        * The clock. Console's timer runs on qword_82E33D18 with a freeze field for pauses; this one
//          runs on PC's game clock qword_F33320 (30000/s, and it stops while paused), which gives the
//          same behaviour without a registered timer.
//        * One guard console does not need. This port can host a single move object, so the branch
//          will not start a charge while the fight manager is still running or holding one.
//
// [D8] DUELEVENT 59 CLEARANCE -- console's value, restored in PC's own handler.  Always on;
//      cfg `cc_keep_pc_case59` restores PC's.
//      When a duel enters sub-state 4 (the complex attack -- X360 sub_8272CB10, which also stamps
//      reason 1 when ComplexAttackType is 6, the clash) it sends DuelEvent 59 to the player, whose
//      brain resolves his spacing against his own positioning slots (the eight wall probes
//      sub_821D00 casts around him) and snaps him there.
//          X360 sub_8277C3F0 case 0x3B:  slot136(ctrl, &p, 1.25*radius(B), sub_826EB7E8(FM))
//          PC   sub_733CF0  case 59:     vt[0x1FC](ctrl, &p, sub_7DEF80(FM) + 1.25*radius(B), 0)
//      sub_826EB7E8 and sub_7DEF80 are the same lookup -- a per-ComplexAttackType extra spacing
//      from the fight manager's table -- except that console's also writes a flag, set when the
//      type is 6 (the clash), which is the solver's last argument (r7 at 0x8277C7EC). Console's solver
//      (sub_826EDED8) then runs:
//          clr = max(1.25*radius, own radius); probes = flag ? 0..7 : 2..6
//          each probe:  slot within clr  -> push out along the slot normal to clr     (= PC sub_7E08F0)
//          probe 0 only (so flag set):  slot 0 within 1.25*radius + extra
//                                       -> push along (pos - hit) until |pos - hit| = 1.25r + extra
//      Slot 0 is straight ahead of the Prince -- the way the clash travels -- so on console a wall
//      closer than 1.25r + extra in front of him moves him back before the Warrior is snapped onto
//      him, and the pair's animation has room. PC kept the flag argument on its solver but always
//      passes 0, has no probe-0 extension, and instead folds the extra into every probe's
//      clearance, which shoved the Prince several units along any SIDE wall (log: 5.37 units along
//      pure world Y, caller 0x733F45) and never looked ahead.
//      2026-09-25: the first version of this fix only dropped the fold (`fldz`), on the reading that
//      console's flag is always clear. It is not: it is an out-parameter of sub_826EB7E8. The fix is
//      now console's whole path: the `call sub_7DEF80` at 0x733EFF goes to Case59Spacing (the extra and
//      the flag, returning 0 so PC's fadd leaves 1.25*radius), and the vt[0x1FC] load at 0x733F10
//      becomes `mov edx, Case59Solve`, a port of sub_826EDED8 built on PC's own slot probe sub_7D7D00
//      and radius sub_7D54D0 (it hands off to the object's real slot if that is not sub_7E08F0).
//      PC retail code, so it applies to every complex attack; only type 6 behaves differently from
//      the fldz version, as on console.
//
// [D9] COMPLEX-ATTACK ENTER: RESTART THE NEW ACTION AT t=0 BEFORE THE SNAP -- restored.  Always on;
//      cfg `cc_keep_pc_ca_enter` restores PC's.
//      The complex-attack enter snaps the follower onto the leader, facing him:
//          X360 sub_82720520:  play(CA.EngageAction)            sub_827188E8
//                              SetLayerTime(player, 0, 0.0)     sub_822BB5E8(player, 0, 1, 1, 0.0)
//                              SetPosition / SetOrientation     sub_8229AEC8 / sub_822954E0
//          PC   sub_8028C0:    play(CA.EngageAction)            sub_7FCE90
//                              -- missing --
//                              SetPosition / SetOrientation     sub_591590 / sub_A382F0
//      sub_822BB5E8 (PC twin sub_A57C40, same body: flush the queued play via sub_A57170, then for every
//      track on the layer playing the new clip, sub_9E3470 / sub_9F0010(time) / sub_9E34C0 -- the clip's
//      vtable +72 on both) instantiates the Engage action NOW and pins it to time 0, so the snap lands on
//      the clip's first frame. PC teleports the follower while the queued clip has not started yet.
//      Suspected (to be confirmed by the trace): the first animation update after the snap then
//      extracts root motion across the blend out of the charge, carrying the follower (the Warrior on
//      every enemy charge) back toward where it stood -- the log's 4.8-6 unit walk-back and, when that
//      lands off the valid area, sub_8223D0's restore to the pre-snap spot (SETPOS 0x822471 <- 0x8262E7).
//      The player comes from the same place on both: record+72, vtable slot 25, then sub_A11BE0
//      (X360 sub_82261588) -- the path sub_802A40 already uses. The fix redirects the `call sub_7FCE90`
//      at 0x802965 to a stub that makes that call unchanged and then calls sub_A57C40(player, 0.0f,
//      0, 1, 1); the rest of sub_8028C0 is untouched. PC retail code, so every complex attack gets it,
//      as on console.
//
// [D10] THE POST-CLASH STUN'S GUARD.  Always on.
//      Console enters node 25 from the complex attack's result state through transition +0x1B28,
//      guarded by sub_826D2750: `if (!duel[+120]) pass; else pass only when sub_822BBEE0 /
//      sub_822BBC80 / sub_822BBD58 all say the action player is idle`. PC has no node 25 and no such
//      transition, so the entry is driven from outside: sub_802C70 (the result enter) is hooked for
//      console's clash result (type 6) and arms on duel+724 == 2 (the owner lost -- see THE POST-CLASH
//      STUN for why that outcome is inferred rather than read), and the result state's polled exit
//      guard sub_7CF840 ("result action finished") is wrapped to take node 25 at that moment and to
//      hold the duel in the result state while the stun runs. Console's +0x1B28 is EVENT-driven; the
//      event it waits for was not decoded, so the moment of the cut-over is the end of the failure
//      animation rather than whatever that event marks. The `duel[+120]` short-circuit is not ported --
//      its PC field is unidentified -- so the stun always waits for the result action (on console a duellist
//      without that data would take node 25 at once; the clash duellists all have it, since the bind
//      requires it on record B). DuelEvent 71 itself is
//      not sent; whether anything else on console reacts to it has not been checked.
//
// [D11] NO INSTANT ENEMY CLASH.  cfg `cc_no_instant_enemy_clash`, default OFF (console behaviour).
//      Console's enemy may start a charge from anywhere beyond row.MinDist (X360 sub_82739E20), and the
//      charge's start (sub_827FCE98) clashes at once below TriggerClashDistance. With the authored data
//      (Warrior MinDist 6.00, TriggerClashDistance 6.25) a charge begun from 6.0-6.25 clashes on its
//      first frame. With the key set, the enemy's branch uses max(MinDist, its own pack's
//      TriggerClashDistance) as the floor instead, so every enemy charge starts outside clash range and
//      sprints first. Failing the floor is treated exactly like failing MinDist (stays armed, timer
//      logic unchanged). The player's charge does not go through this branch and is untouched.
//
// [D12] THE MODE SETTER'S NULL CHECK -- console's, restored.  Always on.
//      The complex-attack mode setter (PC sub_7EA8A0 = vtable slot 108, X360 sub_827071C8) takes its
//      player branch as
//          X360:  if (!isPlayerChannel || (v9 = *(a1 + 724)) == 0)  -> the non-player branch
//          PC:    if (!sub_58E6E0(...))                              -> loc_7EAA03
//      where a1+724 (PC [esi+2D4h]) is duel+828, the ComplexAttackResponse. PC dropped the second half,
//      and its mode-4 case then reads [ComplexAttackResponse+0FCh] (0x7EA952). A clash whose
//      defender has no response for the attack (the Mourning King's, 2026-09-22) set mode 4 on the
//      Prince's duel with duel+828 null and crashed there (c0000005 at PrinceOfPersia_Launcher+0x3EA952).
//      The fix puts console's test back: at 0x7EA933, a null duel+828 goes to loc_7EAA03, console's
//      non-player branch, and everything else runs as before.
//
// [D14] ELIKA'S JOIN TELEPORT.  Always on; cfg `cc_keep_pc_elika_join` restores PC's. Console skips
//      the fight-start "Elika is far, bring her to the Prince" teleport in the Epilogue unless there
//      is height between them or no line of sight (FM[2978]); PC dropped the gate. Notes at the patch.
//
// [D13] THE CLASH CAMERA'S CUT, IN THE SAME FRAME.  Always on; cfg `cc_keep_late_clash_cut` restores
//      PC's timing. PC's camera manager runs before the fight update, so the clash start shot's cut
//      landed one frame after the snap/spacing teleport and that frame was drawn from the old camera.
//      The transition is updated once as soon as the rule starts it. Full notes at CamSwitchPost.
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
    uint8_t  hsmExited;      // the machine's exits ran on the done transition ([D1])
};
static State s = {};
static bool  g_pressTaken = false;       // [D2]
static bool  g_forceDone  = false;       // [D5]

// The engine-side move object (see [D1]).
static uint32_t g_moveObj      = 0;
static uint64_t g_movePendingT = 0;
// The [D5] safety nets count GAME time (qword_F33320, 30000/s, stopped while paused), not wall-clock time: a
// pause of more than 5 s with the opening charge pending withdrew the move, and the duels it had parked
// (DuelEvent 36) stayed parked -- neither the enemy nor the Prince could move after unpausing.
static uint64_t SafetyMs() {
    uint32_t lo = 0, hi = 0;
    RdU32(EXE(0x00F33320), &lo); RdU32(EXE(0x00F33324), &hi);
    return ((static_cast<uint64_t>(hi) << 32) | lo) / 30;
}
static bool     g_moveRunning  = false;

// [D3] The entity whose duel asked for the charge -- our stand-in for controller[+0x459], written
// where X360 slot 110 (sub_826EC6B0) writes that byte and read where slot 111 (sub_8272A3C0) is read.
static uint32_t g_chargeInstigatorEnt = 0;

// X360 slot 111, sub_8272A3C0: `return controller[+0x459]`. See [D3].
static bool Instigator(uint32_t rec) {
    if (!rec || !g_chargeInstigatorEnt) return false;
    return RecEntity(rec) == g_chargeInstigatorEnt;
}

// [D7] Console's goal+1911 (armed) and goal+1912 timer {start, deadline}, kept here per goal.
struct AiChargeState { uint32_t goal; uint8_t armed; uint32_t start; uint32_t deadline; uint32_t rolls; };
static AiChargeState g_aiCharge[8];
static bool g_enemyCharge = true;        // cfg cc_no_enemy_charge, read once at init
static bool g_noInstantEnemyClash = false;  // [D11] cfg cc_no_instant_enemy_clash
static bool g_keepNoTimerReset = false;     // [D15] cfg cc_keep_no_timer_reset

// Console: *(record + 0x34C). PC: record + 0x248 (see engine.h).
static uint32_t RecPack(uint32_t rec) {
    uint32_t p = 0;
    if (rec) RdU32(rec + REC_PACK, &p);
    return p;
}
// [D6] X360 sub_826D9728 / sub_826CBE48: IsA DuelPackAddon. PC's DuelPackAddon class is registered by
// the host, so the test is by name on the object's class descriptor (vt slot 5 -> descriptor, name at
// +32), with the base-game DuelPack vtable as a fast negative.
static const uint32_t VT_DUELPACK_BASE = EXE(0x00D6D204);
static uint32_t PackVt(uint32_t pack) { uint32_t vt = 0; if (pack) RdU32(pack, &vt); return vt; }
static bool IsDuelPackAddon(uint32_t pack) {
    const uint32_t vt = PackVt(pack);
    if (!vt || vt == VT_DUELPACK_BASE) return false;
    uint32_t fn = 0;
    if (!RdU32(vt + 20, &fn) || !fn) return false;
    __try {
        const uint32_t desc = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(fn)(pack);
        uint32_t name = 0;
        if (!desc || !RdU32(desc + 32, &name) || !name || IsBadReadPtr(reinterpret_cast<void*>(name), 14)) return true;
        return strcmp(reinterpret_cast<const char*>(name), "DuelPackAddon") == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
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
// The bank is the ActionKit at comp+84 (ctor sub_A4B640); +44 is a DArray of ActionBlock pointers
// that sub_A22A50 searches before the kit's own list. A DArray is {ptr, packed}: count in bits 0-13,
// CAPACITY in bits 14-27, flags above. kit+52 is NOT a capacity -- it is the header of the critical
// section at kit+56 (sub_AD0A60 stores kit+56 there), so reading it as one made every append look
// like it fit. These arrays are deserialized at exact size, so the append wrote one pointer past
// the buffer into the next heap chunk: the crash where the allocator handed out 0x00D91540
// (ActionBlock's vtable, the first dword of the block pointer we wrote) as a free block.
// Grow it the way the engine does (sub_ABB9D0): sub_402DD0 for the new capacity, sub_4F85E0 to
// reserve -- engine heap, copies, and releases the old buffer only when the array owns it.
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
            Log("[cc] ActionBank %08x: growing the block array threw -- DLC block %08x not injected", bank, block);
            return;
        }
        if (!RdU32(darr, &arr) || !RdU32(darr + 4, &packed)) return;
        if (!arr || count + 1 > ((packed >> 14) & 0x3FFF)) {
            Log("[cc] ActionBank %08x: block array did not grow (cap %u) -- DLC block %08x not injected",
                bank, (packed >> 14) & 0x3FFF, block);
            return;
        }
    }
    WrU32(arr + 4 * count, block);
    WrU32(darr + 4, (packed & ~0x3FFFu) | (count + 1));
    Log("[cc] Injected DLC block %08x into ActionBank %08x (count=%u, cap=%u)", block, bank, count + 1,
        (packed >> 14) & 0x3FFF);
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

// DIAGNOSTIC (read-only). EntityPos above FOLLOWS the hold pointer at ent+80: when it is non-null
// the position comes from the holder's transform, not the entity's own. If the enemy is attached or
// held by the attacker at the clash, EntityPos would report the ATTACKER'S position for him -- which
// is exactly what the post-clash "gap 0.05" looks like -- and the fight manager's own distance
// would agree, because it would follow the same hold. These read the entity's OWN row (ent+16+48)
// and the hold pointer itself, so the two explanations can be told apart: a real warp moves the
// own-row too; an attachment leaves it where it was.
static uint32_t EntityHold(uint32_t ent) {
    uint32_t h = 0;
    __try { if (ent) RdU32(ent + 80, &h); } __except (EXCEPTION_EXECUTE_HANDLER) { h = 0xDEAD0000u; }
    return h;
}
static bool EntityOwnPos(uint32_t ent, float* p) {
    p[0] = p[1] = p[2] = 0.0f;
    if (!ent || IsBadReadPtr(reinterpret_cast<void*>(ent + 16 + 48), 12)) return false;
    __try {
        p[0] = *reinterpret_cast<float*>(ent + 16 + 48);
        p[1] = *reinterpret_cast<float*>(ent + 16 + 52);
        p[2] = *reinterpret_cast<float*>(ent + 16 + 56);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}

// The whole split is on a WORLD axis: -y clips everywhere, +y never does. Nothing in a duel should
// care which way the arena faces, so either a role assignment is flipping with direction, or the
// basis that sub_822070 lays its slots out from is degenerate for one facing.
//
// sub_822070 takes its reference from `*(_OWORD *)(v5 + 16)` -- the transform base plus 16, i.e.
// ROW 1 of the entity's matrix -- and rotates it about (0,0,1) by i * -45 degrees. So it is the
// actor's own basis that decides where the slots land, and printing all three rows says at once
// whether that basis is sane on the failing approach.
static void DumpBasis(uint32_t ent, const char* who) {
    if (!ent || IsBadReadPtr(reinterpret_cast<void*>(ent + 16 + 48), 12)) return;
    float r[3][3];
    __try {
        for (int row = 0; row < 3; ++row)
            for (int c = 0; c < 3; ++c)
                r[row][c] = *reinterpret_cast<float*>(ent + 16 + 16 * row + 4 * c);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    Log("[cc] BASIS %s ent=%08x row0=(%.3f %.3f %.3f) row1=(%.3f %.3f %.3f) row2=(%.3f %.3f %.3f)",
        who, ent, r[0][0], r[0][1], r[0][2], r[1][0], r[1][1], r[1][2], r[2][0], r[2][1], r[2][2]);
}

// Which action is actually playing on a record right now. dinput8 reaches this through the duel
// (sub_A57490 on the action PLAYER, id at +8); from a record we already have the action component,
// and sub_A57490 takes the same shape. The clash meet is expected -- both duellists close on each
// other -- so the open question is narrower than it looked: what carries the PRINCE a further 4.49
// units AFTER the lock, and which action is it. Progress alone cannot say; the id can.
static uint32_t CurActionId(uint32_t rec) {
    const uint32_t comp = RecActionComp(rec);
    if (!comp) return 0;
    __try {
        const uint32_t recd =
            reinterpret_cast<uint32_t (__thiscall*)(uint32_t, int, int)>(EXE(0x00A57490))(comp, 0, 0);
        if (!recd || IsBadReadPtr(reinterpret_cast<void*>(recd + 8), 4)) return 0;
        return *reinterpret_cast<uint32_t*>(recd + 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// The positioning block at record + REC_POSITIONING: +8 radius, +12 a gate flag, then 8 slots at
// +16, one per 45 degrees. PC sub_822070 (the twin of X360 sub_8273BFB0) indexes them
// `(a3 << 6) + this + 16`, so the PC stride is 64 BYTES, not X360's 96 -- which is why the first
// dump printed ASCII for `kind`: it was reading 96 bytes apart through a 64-byte table. Inside a
// slot: +0 distance squared, +16 the candidate position, +48 a kind (0 = no slot, 1..4 = how it
// was derived). sub_821D00 fills them.
//
// sub_822070 also EXCLUDES slots by index, and differently depending on whether the entity is the
// player: `a3 < 2 || a3 >= 7` gates the write, then one branch skips slots 1 and 7 and another
// skips 3 and 5. Slot index is the angle, so which slots exist depends on the direction the pair
// are facing -- which is exactly the axis the clipping splits on.
static void DumpPosBlock(uint32_t rec, const char* who) {
    if (!rec) return;
    const uint32_t pb = rec + REC_POSITIONING;
    float radius = -1.0f; uint32_t flag = 0xFFFFFFFFu; uint8_t valid = 0;
    RdF32(pb + 8, &radius); RdU32(pb + 12, &flag); RdU8(rec + REC_POS_VALID, &valid);
    Log("[cc] POS %s rec=%08x: radius=%.3f flag=%08x posValid=%u", who, rec, radius, flag, valid);
    for (uint32_t i = 0; i < 8; ++i) {
        const uint32_t sl = pb + 16 + 64 * i;   // PC stride, from sub_822070
        uint32_t kind = 0; float d2 = -1.0f, x = 0, y = 0, z = 0;
        RdU32(sl + 48, &kind); RdF32(sl, &d2);
        RdF32(sl + 16, &x); RdF32(sl + 20, &y); RdF32(sl + 24, &z);
        Log("[cc] POS   slot%u kind=%u dist2=%.3f pos=(%.2f %.2f %.2f)", i, kind, d2, x, y, z);
    }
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
// Console runs this as a DUEL sub-state, not as part of the charge move.
//
// WHO AND WHEN (2026-09-22, read off the X360 duel builder sub_82748170). Node 25 (duel+0xEF8, enter
// sub_8272BD60, update sub_82720180) is reached by exactly one transition: +0x1B28, registered on the
// COMPLEX ATTACK's RESULT state (+0x1A18, enter sub_82720950 = PC +0x18E8 / sub_802C70), guarded by
// sub_826D2750 -- "the result action has finished" (sub_822BBEE0 / BC80 / BD58 on the action player).
// The result state's siblings are identical on PC (+0x1950 -> CA root, +0x1988 -> +0x1D10); +0x1B28
// is DLC-only. And the result enter adds, over PC's sub_802C70:
//     if (CA->ComplexAttackType == 6 && target == self)  send DuelEvent 71 to self
// where target is self only when duel+724 == 1. X360's DuelEventType enum names 71 WonClash (and 72
// RequestClash), so mode 1 is the OWNER's win -- he gets WonClash and plays SuccessActionID -- and
// mode 2 is his loss (FailureActionID; the only other mode-2 reaction, DuelEvent 51
// EnterWeakStateComplex, is gated on EnterWeakStateOnFailure, which the clash attacks leave 0).
// The transition itself carries a number (0x1A) whose meaning in the HSM library was not decoded,
// so the outcome that takes it is INFERRED: the stun is the owner's (always the Warrior/Hunter,
// record B, whoever charged) after he LOSES -- only the enemy packs author DefenderStunned, the
// winner is told WonClash instead, and the loser has no other consequence. It starts when his
// result action ends. (2026-09-22: a first cut armed it on mode 1 and stunned him after he WON.)
// This file used to start it inside Clash() on the charge's defender: on a player charge the complex
// attack then overrode the stun animation and ran its timer down, so he was free the moment the
// result played; on an enemy charge it tried the Prince (no DefenderStunned in his pack) and the
// Warrior was never stunned at all.
// The port: CaResultProbe on sub_802C70 applies console's condition and arms the stun for that duel.
// How the result state is LEFT (both builders, read side by side): two event-driven exits (list +8;
// PC +0x1950 / +0x1988, X360 +0x1AB8 / +0x1AF0, guard sub_7CF7B0 / sub_826D26A0), console's extra
// event-driven +0x1B28 to node 25, and two POLLED exits (list +0x10) evaluated every update:
//     PC +0x19C0 guard sub_7CF820 / X360 +0x1B60 guard sub_826D2828 -- stubbed to `return 0` on BOTH
//     PC +0x19F8 guard sub_7CF840 / X360 +0x1B98 guard sub_8251E920 -- "the current action reached
//                t = 1.0" (sub_A57720(player, 0, 1.0))  -> the duel's next state (Wait)
// A live watch (2026-09-22) showed the loser's duel go 4 -> 7 -> 2 through the polled one about a
// second after the result began, with sub_7CF7B0 never consulted. So the stun is taken on THAT exit:
// ResultExitHook wraps sub_7CF840, and the first time it would pass for the armed duel -- the failure
// animation has finished -- the stun starts (StunEnter) and the exit answers "not yet"; it keeps
// answering "not yet" while the stun runs and until the recovery has played to its end, so the duel
// stays parked in the result state (console's sits in node 25) and cannot go to Wait and attack.
// Which HSM event console's +0x1B28 fires on, and so exactly when inside the failure animation it
// cuts over, was not decoded -- [D10].
// LEAVING NODE 25 (X360 sub_82748170 at 0x827496A0..0x82749760). Two exits:
//     +0xF78  event 7 -> +0x1EB0, guard sub_826CB640 = `return 2` (always allowed; 2 = allow)
//     +0xFB0  polled  -> +0x7F8,  guard sub_82520678 = the action component is free
// +0x1EB0's enter, sub_827065F0, reads the opponent's pending attack (record+852) and picks a defence
// table -- the "opponent attacks me" state, PC +0x1D10, the same target as the result state's own
// event-7 exit (+0x1988). So on console the stun is broken by the Prince's attack at any moment. The
// duel parked here sits in the RESULT state instead, whose event-7 exit is guarded by sub_7CF7B0
// (allow only while the action player reports certain states), which during the stun said no: the
// Prince could not hit him. While the stun runs that guard now answers 2, as node 25's does, and
// StunTick cancels the stun the moment the duel leaves sub-state 4 (the hit took it), so the stun
// animation is not re-issued over the hit reaction.
// (2026-09-22: the first cut started it from our own tick when the component went free -- by then the
// duel had left the result state and the AI's next attack was playing, which the stun cut into; the
// second wrapped sub_7CF7B0, an exit this flow never takes.) PC's duel sub-state enum stops at 24 and the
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

// [D10] The complex attack's result enter (PC sub_802C70, X360 sub_82720950) -- console's clash branch.
static const uintptr_t ADDR_CA_RESULT = EXE(0x00802C70);        // 83 EC 1C 56 8B F1 -> 6 displaced
static uintptr_t g_caResultResume = ADDR_CA_RESULT + 6;
struct StunArm { uint32_t duel, rec, ent; uint64_t since; bool armed; };
static uint32_t g_stunDuel = 0;                             // the duel parked in its result state
static StunArm g_stunArm = {};

extern "C" void __stdcall CaResultProbe(uint32_t duel) {
    uint32_t ca = 0, type = 0, mode = 0, ent = 0;
    if (!RdU32(duel + 824, &ca) || !ca || !RdU32(ca + 112, &type) || type != 6) return;   // ComplexAttackType
    RdU32(duel + 724, &mode);
    RdU32(duel + 108, &ent);
    if (mode == 1) {                                    // he won: DuelEvent 71 WonClash to self, no stun
        Log("[cc] CA result (clash): duel %08x mode 1 -- owner WON (DuelEvent 71 WonClash), no stun "
            "(sub_82720950)", duel);
        return;
    }
    if (mode != 2 || !ent) {
        Log("[cc] CA result (clash): duel %08x mode %u -- not a result, no stun", duel, mode);
        return;
    }
    const uint32_t mgr = FightManager();
    uint32_t rec = 0;
    __try { rec = mgr ? GetRecord(mgr, ent, 0) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { rec = 0; }
    if (!rec) { Log("[cc] CA result (clash): no record for %08x -- stun not armed", ent); return; }
    g_stunArm.duel = duel; g_stunArm.rec = rec; g_stunArm.ent = ent;
    g_stunArm.since = GetTickCount64(); g_stunArm.armed = true;
    Log("[cc] CA result (clash): duel %08x mode 2 -- owner LOST; stun armed for %08x, taken on the result "
        "state's exit guard (transition +0x1B28 / sub_826D2750 <-> sub_7CF7B0)", duel, ent);
}

__declspec(naked) static void CaResultStub() {
    __asm {
        pushad
        pushfd
        push ecx
        call CaResultProbe
        popfd
        popad
        sub  esp, 1Ch           // displaced: 83 EC 1C
        push esi                // displaced: 56
        mov  esi, ecx           // displaced: 8B F1
        jmp  dword ptr [g_caResultResume]
    }
}

static void InstallCaResultHook() {
    static const uint8_t kHead[6] = { 0x83, 0xEC, 0x1C, 0x56, 0x8B, 0xF1 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_CA_RESULT);
    if (memcmp(f, kHead, 6) != 0) { Log("[cc] [D10] unexpected bytes at %08x -- clash stun not wired", ADDR_CA_RESULT); return; }
    DWORD old = 0;
    if (!VirtualProtect(f, 6, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&CaResultStub) - (ADDR_CA_RESULT + 5));
    f[5] = 0x90;
    VirtualProtect(f, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] [D10] sub_802C70 hooked: clash result -> stun (X360 sub_82720950 + transition +0x1B28)");
}

// Node 25's event-7 exit (see LEAVING NODE 25): while the stun runs, the result state's event exits
// are allowed, as sub_826CB640 allows node 25's. sub_7CF7B0 = __thiscall(duel, a2, a3), retn 8.
static const uintptr_t ADDR_RESULT_GUARD = EXE(0x007CF7B0);
static uint8_t* g_guardTramp = nullptr;                     // 56 8B F1 8B 4E 48 + jmp 0x7CF7B6
static uint32_t g_stunDuelFwd = 0;                          // mirror of g_stunDuel (declared below)
static bool     g_stunActiveFwd = false;

extern "C" int __stdcall ResultGuardDecide(uint32_t duel, uint32_t a2, uint32_t a3, int orig) {
    if (g_stunDuelFwd && duel == g_stunDuelFwd && g_stunActiveFwd) {
        Log("[cc] STUN: event exit asked during the stun (sub_7CF7B0 a2=%08x a3=%08x, engine said %d) -> 2, "
            "as node 25's sub_826CB640", a2, a3, orig);
        return 2;
    }
    return orig;
}

__declspec(naked) static void ResultGuardStub() {
    __asm {
        push ecx                    // the duel
        push dword ptr [esp+12]     // a3
        push dword ptr [esp+12]     // a2
        mov  eax, g_guardTramp
        call eax                    // the original, ecx still the duel; pops 8
        pop  ecx
        push eax                    // its answer
        push dword ptr [esp+12]     // a3   (orig, ret, a2, a3 at +0/+4/+8/+12)
        push dword ptr [esp+12]     // a2   (the push above moved it to +12)
        push ecx                    // the duel
        call ResultGuardDecide      // pops 16
        ret  8
    }
}

static void InstallResultGuardHook() {
    static const uint8_t kHead[6] = { 0x56, 0x8B, 0xF1, 0x8B, 0x4E, 0x48 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_RESULT_GUARD);
    if (memcmp(f, kHead, 6) != 0) { Log("[cc] [D10] unexpected bytes at %08x -- stun interrupt not wired", ADDR_RESULT_GUARD); return; }
    g_guardTramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_guardTramp) return;
    memcpy(g_guardTramp, kHead, 6);
    g_guardTramp[6] = 0xE9;
    *reinterpret_cast<int32_t*>(g_guardTramp + 7) =
        static_cast<int32_t>((ADDR_RESULT_GUARD + 6) - (reinterpret_cast<uintptr_t>(g_guardTramp) + 11));
    DWORD old = 0;
    if (!VirtualProtect(f, 6, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ResultGuardStub) - (ADDR_RESULT_GUARD + 5));
    f[5] = 0x90;
    VirtualProtect(f, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] [D10] sub_7CF7B0 hooked: the result state's event exits stay open during the stun (node 25 +0xF78)");
}

// The transition +0x1B28, taken on the result state's polled exit (see THE POST-CLASH STUN).
static const uintptr_t ADDR_RESULT_EXIT = EXE(0x007CF840);      // __thiscall(duel) -> bool, retn
static uint8_t* g_exitTramp = nullptr;                      // 8B 49 48 8B 01 + jmp 0x7CF845
static bool     g_recoverySeen = false;                     // recovery action seen before its end
static int      g_exitLastLogged = -1;

extern "C" int __stdcall ResultExitDecide(uint32_t duel, int orig) {
    if (g_stunArm.armed && duel == g_stunArm.duel && orig != g_exitLastLogged) {   // DIAGNOSTIC
        g_exitLastLogged = orig;
        Log("[cc] STUN watch: sub_7CF840(duel %08x) = %d", duel, orig);
    }
    if (g_stunDuel && duel == g_stunDuel) {
        if (g_stun.active) return 0;                        // node 25 holds the duel
        {   // DIAGNOSTIC (2026-09-25): a clash whose recovery never finished left the camera on it
            static int last = -1;
            const int key = orig | (g_recoverySeen ? 2 : 0);
            if (key != last) {
                last = key;
                Log("[cc] STUN: recovery watch +%llums: sub_7CF840=%d seen=%d action %08x free=%d",
                    GetTickCount64() - g_stun.deadline, orig, (int)g_recoverySeen, CurActionId(g_stun.rec),
                    (int)ComponentFreeRec(g_stun.rec));
            }
        }
        if (!orig) { g_recoverySeen = true; return 0; }     // recovery playing
        if (!g_recoverySeen) return 0;                      // the stun loop's end, not the recovery's
        g_stunDuel = 0;
        Log("[cc] STUN: recovery finished -- the result state's exit is the engine's again");
        return orig;
    }
    if (g_stunArm.armed && duel == g_stunArm.duel && orig) {
        g_stunArm.armed = false;
        StunEnter(g_stunArm.rec, g_stunArm.ent);
        if (g_stun.stunnedId || g_stun.toWaitId) {
            g_stunDuel = duel;
            g_stunDuelFwd = duel; g_stunActiveFwd = g_stun.active;
            g_recoverySeen = false;
            Log("[cc] STUN: failure animation finished -> node 25 instead of the result state's exit "
                "(sub_7CF840 held)");
            return 0;
        }
    }
    return orig;
}

__declspec(naked) static void ResultExitStub() {
    __asm {
        push ecx                    // the duel
        mov  eax, g_exitTramp
        call eax                    // the original (it reloads ecx itself); returns al
        movzx eax, al
        pop  ecx
        push eax                    // its answer
        push ecx                    // the duel
        call ResultExitDecide       // pops 8
        ret
    }
}

static void InstallResultExitHook() {
    static const uint8_t kHead[5] = { 0x8B, 0x49, 0x48, 0x8B, 0x01 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_RESULT_EXIT);
    if (memcmp(f, kHead, 5) != 0) { Log("[cc] [D10] unexpected bytes at %08x -- stun exit not wired", ADDR_RESULT_EXIT); return; }
    g_exitTramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_exitTramp) return;
    memcpy(g_exitTramp, kHead, 5);
    g_exitTramp[5] = 0xE9;
    *reinterpret_cast<int32_t*>(g_exitTramp + 6) =
        static_cast<int32_t>((ADDR_RESULT_EXIT + 5) - (reinterpret_cast<uintptr_t>(g_exitTramp) + 10));
    DWORD old = 0;
    if (!VirtualProtect(f, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ResultExitStub) - (ADDR_RESULT_EXIT + 5));
    VirtualProtect(f, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] [D10] sub_7CF840 hooked: the CA result state's polled exit takes node 25 for the clash loser");
}

// Safety only: an armed stun whose result state never reached its exit.
static uint32_t g_watchSub = 0xFFFFFFFF;
static void StunArmedTick() {
    if (!g_stunArm.armed) { g_watchSub = 0xFFFFFFFF; g_exitLastLogged = -1; return; }
    {   // DIAGNOSTIC: how the armed duel leaves its result state
        uint32_t sub = 0, prev = 0;
        RdU32(g_stunArm.duel + 140, &sub); RdU32(g_stunArm.duel + 144, &prev);
        if (sub != g_watchSub) {
            Log("[cc] STUN watch: duel %08x sub-state %u (prev %u) at +%llums, owner action %08x free=%d",
                g_stunArm.duel, sub, prev, GetTickCount64() - g_stunArm.since, CurActionId(g_stunArm.rec),
                (int)ComponentFreeRec(g_stunArm.rec));
            g_watchSub = sub;
        }
    }
    if (GetTickCount64() - g_stunArm.since > 10000) {           // ours: never wait forever
        Log("[cc] STUN: armed 10 s and the result state never reached its exit -- dropped");
        g_stunArm.armed = false;
    }
}

// sub_82720180. Ticked from ChargeClashTick, which keeps running after the move is gone.
static void StunTick() {
    // LEAVING NODE 25: the Prince's attack took the duel out of the result state (event 7) -- the stun
    // is over, and must not be re-issued over the hit reaction.
    if (g_stunDuel) {
        uint32_t sub = 0;
        if (RdU32(g_stunDuel + 140, &sub) && sub != 4) {
            Log("[cc] STUN: duel %08x left the result state (sub-state %u) -- stun interrupted (node 25 +0xF78)",
                g_stunDuel, sub);
            g_stun.active = false;
            g_stunDuel = 0;
        }
    }
    // Ours, like the 10 s / 12 s safeties: the hold on the result state's exit ends with the recovery.
    // If that never reports finished, give the exit back rather than park the duel (and the clash
    // camera the mode setter turned on) in the result state for good.
    if (g_stunDuel && !g_stun.active && GetTickCount64() > g_stun.deadline + 4000) {
        Log("[cc] STUN: recovery not finished 4 s after the deadline (action %08x free=%d) -- the result "
            "state's exit is the engine's again", CurActionId(g_stun.rec), (int)ComponentFreeRec(g_stun.rec));
        g_stunDuel = 0;
    }
    g_stunDuelFwd = g_stunDuel; g_stunActiveFwd = g_stun.active;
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
// PRE-CLASH RING (diagnostic, read-only).
//
// The post-clash trace showed the pair collapsing from ~6.2 apart (the reading that fired the
// clash) to 0.05-0.9 within one to four frames, in every clash. That leaves two very different
// explanations and the post-clash trace cannot tell them apart, because it starts after the fact:
//   (a) the entities really were ~6 apart and something in the clash carries them together in a
//       frame -- a snap; or
//   (b) the fight manager's pair distance (+0xA9C) the trigger reads was stale, and the entities
//       were already far closer than the 6.2 it reported.
// This samples both entity positions and the fight manager's own distance on EVERY sprint frame and
// dumps the last 24 at the clash, so the frame-by-frame closing speed and the entity-vs-fightMgr
// disagreement are both on the record.
struct PreSample { uint64_t t; float a[4], d[4]; float mgr; };
static PreSample g_pre[64];
static int       g_preN = 0;

static void PreClashSample() {
    PreSample& p = g_pre[g_preN & 63];
    p.t = GetTickCount64();
    for (int i = 0; i < 4; ++i) p.a[i] = p.d[i] = 0.0f;
    __try { EntityPos(s.attackerEnt, p.a); EntityPos(s.defenderEnt, p.d); }
    __except (EXCEPTION_EXECUTE_HANDLER) { }
    float d2 = -1.0f;
    p.mgr = PairDistSq(&d2) ? sqrtf(d2) : -1.0f;
    ++g_preN;
}

static float PreGap(const float* a, const float* d) {
    const float dx = a[0] - d[0], dy = a[1] - d[1], dz = a[2] - d[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

static void PreClashDump() {
    const uint64_t now = GetTickCount64();
    float a[4] = {0,0,0,0}, d[4] = {0,0,0,0};
    __try { EntityPos(s.attackerEnt, a); EntityPos(s.defenderEnt, d); }
    __except (EXCEPTION_EXECUTE_HANDLER) { }
    float d2 = -1.0f;
    const bool okp = PairDistSq(&d2);
    Log("[cc] PRE-CLASH: at the clash check  entity gap %.2f | fightMgr gap %.2f | "
        "att=(%.2f %.2f) def=(%.2f %.2f)  [%d frame(s) sampled this move]",
        PreGap(a, d), okp ? sqrtf(d2) : -1.0f, a[0], a[1], d[0], d[1], g_preN);
    {
        float oa[3], od[3];
        EntityOwnPos(s.attackerEnt, oa); EntityOwnPos(s.defenderEnt, od);
        Log("[cc] PRE-CLASH: holds att=%08x def=%08x | OWN rows att=(%.2f %.2f) def=(%.2f %.2f)",
            EntityHold(s.attackerEnt), EntityHold(s.defenderEnt), oa[0], oa[1], od[0], od[1]);
        // Unambiguous role check. The earlier attempt matched traced positions against the gate's
        // logged self/opp, but those samples are taken at a different moment and the residuals ran
        // to 2.5 units, so it could not actually tell attacker from defender. This can.
        Log("[cc] ROLES: attacker=%08x defender=%08x instigator=%08x -> attacker is %s, "
            "recA is %s", s.attackerEnt, s.defenderEnt, g_chargeInstigatorEnt,
            (s.attackerEnt == g_chargeInstigatorEnt) ? "the INSTIGATOR" : "the OTHER duellist",
            (s.attackerRec == s.recA) ? "the attacker" : "the defender");
        DumpBasis(s.attackerEnt, "attacker");
        DumpBasis(s.defenderEnt, "defender");
        DumpPosBlock(s.attackerRec, "attacker");
        DumpPosBlock(s.defenderRec, "defender");
    }
    const int n = g_preN < 24 ? g_preN : 24;
    for (int i = g_preN - n; i < g_preN; ++i) {
        const PreSample& p = g_pre[i & 63];
        Log("[cc] PRE %+5lldms  gap=%.2f (fightMgr %.2f)  att=(%.2f %.2f) def=(%.2f %.2f)",
            static_cast<long long>(p.t) - static_cast<long long>(now), PreGap(p.a, p.d), p.mgr,
            p.a[0], p.a[1], p.d[0], p.d[1]);
    }
}

// The DuelAttackData handed to the selector at the clash -- never actually inspected until now.
// Layout from the schema (class 51a14fc8, 96 bytes, parent bb96607d):
//     +16 ActionID   +24 AttackID   +28/+32 stance types   +36 SlowdownLength  +40 SlowdownFactor
//     +44 TransitionStanceState_Success   +48 AttackType   +52 DamageType      +56 MagicLightPoints
//     +60 StaminaDamage  +68 DetectionAngleTolerance
//     +88 HasBeenExecuted  +89 SkipProjection  +90 IsConclusion  +91 IsTransition
//     +92 IsStarterAttack  +93 IsComboBreaker  +94 IsProvokingNoAnticipation
//
// SkipProjection is the field worth the trip: "projection" is the engine's own word for moving a
// duellist onto the attack's position, and the pair ending co-located is exactly what skipping it
// would look like. The shipped packs set it on only four attacks, all DuelBasicAttackData on the
// Prince, none of them the clash -- but the clash attack is a separate resource reached by uid, so
// what the DATA says and what the OBJECT holds after our deserializer has run are different
// questions. The raw dwords come along so the alignment can be checked rather than assumed.
static void DumpAttackData(uint32_t obj) {
    if (!obj || IsBadReadPtr(reinterpret_cast<void*>(obj), 96)) {
        Log("[cc] ATTACKDATA %08x unreadable", obj);
        return;
    }
    uint32_t d[24];
    __try { for (int i = 0; i < 24; ++i) d[i] = *reinterpret_cast<uint32_t*>(obj + 4 * i); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    const uint8_t* b = reinterpret_cast<const uint8_t*>(d);
    Log("[cc] ATTACKDATA %08x: ActionID=%08x AttackID=%08x AttackType=%u DamageType=%u "
        "SlowdownLength=%.3f SlowdownFactor=%.3f DetectionAngle=%.3f",
        obj, d[4], d[6], d[12], d[13],
        *reinterpret_cast<const float*>(b + 36), *reinterpret_cast<const float*>(b + 40),
        *reinterpret_cast<const float*>(b + 68));
    Log("[cc] ATTACKDATA   HasBeenExecuted=%u SkipProjection=%u IsConclusion=%u IsTransition=%u "
        "IsStarter=%u IsComboBreaker=%u NoAnticipation=%u",
        b[88], b[89], b[90], b[91], b[92], b[93], b[94]);
    for (int r = 0; r < 24; r += 8)
        Log("[cc] ATTACKDATA   +%02X: %08x %08x %08x %08x %08x %08x %08x %08x", r * 4,
            d[r], d[r+1], d[r+2], d[r+3], d[r+4], d[r+5], d[r+6], d[r+7]);

    // The object the clash resolves to is a DuelComplexAttackData (f5faa4c3, 120 bytes) deriving
    // from DuelAttackData, so the base fields above are at the same offsets and these follow:
    //     +96 EngageActionID  +100 WooActionID  +104 SuccessActionID  +108 FailureActionID
    //     +112 ComplexAttackType  +116 EnterWeakStateOnFailure
    // Confirmed independently by sub_802A40, which compares the currently playing action against
    // [eax+60h] and [eax+64h] -- Engage then Woo. That native update is gated on exactly those two
    // ids, so if the actions actually playing after our clash are neither, it runs but does
    // nothing, and whatever locking it performs never happens.
    if (IsBadReadPtr(reinterpret_cast<void*>(obj + 96), 24)) return;
    uint32_t c[6] = {0,0,0,0,0,0};
    __try { for (int i = 0; i < 6; ++i) c[i] = *reinterpret_cast<uint32_t*>(obj + 96 + 4 * i); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    Log("[cc] ATTACKDATA   COMPLEX: Engage=%08x Woo=%08x Success=%08x Failure=%08x "
        "ComplexAttackType=%u EnterWeakStateOnFailure=%u", c[0], c[1], c[2], c[3], c[4], c[5] & 0xFF);
}

// =============================================================================================
// ACTION-PLAY PROBE (diagnostic, read-only).
//
// sub_A56790 is where every action play lands, ours and the engine's alike:
//     sub_A57150 -> sub_A56F50 -> (resolve uid) -> sub_A56790(comp, actionObj, flags, a4, a5, a6)
// and its one interesting branch is
//     if ((flags & 0x400) == 0 && *(actionObj + 36))
//         if (a4) sub_A50650(...)      // a4 links this action to a PARTNER action
//         else    sub_A4E3D0(..., 0)   // no partner: the companion plays unpaired
// sub_A4E3D0 resolves a companion action (sub_A4C120) and re-enters sub_A56F50 for it, so a4 is
// what pairs the attacker's action with the defender's. Every DuelAction in the shipped packs asks
// for OffSetType 3 = BlendToAndCorrectPosition (enum at 0x00E83510), the blend plainly happens --
// the enemy closes onto the Prince -- and the correction plainly does not, because they end up at
// zero separation instead of at contact distance.
//
// Reading the argument chain statically stalled: the decompiler drops ecx at EVERY hop here, so the
// mapping shifts by one each time and cannot be trusted. This settles it by observation instead.
// The clash attack is played by the native duel, not by us, so the run will show both -- ours and
// the engine's -- and whether either carries a partner reference.
//
// Windowed to the clash so a per-play hook on the hottest function in the animation system costs
// one compare the rest of the time.
static const uint32_t ADDR_PLAY_INNER   = EXE(0x00A56790);
static const uint8_t  kPlayInnerHead[6] = { 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x0C };
static uint8_t        g_playSaved[6]    = {};
static bool           g_playHooked      = false;
static uint32_t       g_playResumeAt    = ADDR_PLAY_INNER + 6;
static uint64_t       g_playWindowUntil = 0;
static int            g_playLogged      = 0;

extern "C" void __cdecl PlayInnerLog(uint32_t comp, uint32_t action, uint32_t flags, uint32_t pair,
                                     uint32_t a5, uint32_t a6, uint32_t caller) {
    // Widened deliberately. Every play captured so far was inside a clash window, i.e. all DLC
    // actions, and every one reported offsetData = 0 -- which I took as "this branch is unused".
    // That is only safe to conclude if RETAIL actions also read 0. actionObj+36 is the gate on the
    // whole position-correction branch, so if retail actions carry it and DLC ones do not, the
    // correction the pack data asks for (BlendToAndCorrectPosition on every DuelAction) is
    // impossible for DLC actions and the pair can only ever end up co-located. Log the first plays
    // of the session regardless of any clash, then keep the clash window on top of that.
    const bool inClash = (GetTickCount64() <= g_playWindowUntil);
    if (!inClash && g_playLogged >= 60) return;
    if (inClash && g_playLogged >= 120) return;
    ++g_playLogged;
    uint32_t offsetData = 0, partnerObj = 0;
    __try {
        if (action && !IsBadReadPtr(reinterpret_cast<void*>(action + 36), 4))
            offsetData = *reinterpret_cast<uint32_t*>(action + 36);
        if (pair && !IsBadReadPtr(reinterpret_cast<void*>(pair + 4), 4))
            partnerObj = *reinterpret_cast<uint32_t*>(pair + 4);
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
    const bool corrects = ((flags & 0x400) == 0) && offsetData != 0;
    Log("[cc] PLAY comp=%08x action=%08x flags=%08x PAIR=%08x(->%08x) a5=%08x a6=%08x "
        "offsetData=%08x %s caller=%08x", comp, action, flags, pair, partnerObj, a5, a6,
        offsetData, corrects ? (pair ? "-> PAIRED (sub_A50650)" : "-> UNPAIRED (sub_A4E3D0)")
                             : "-> no offset branch", caller);
}

// At entry esp is the caller's: [+0] return address, [+4] action, [+8] flags, [+12] pair,
// [+16] a5, [+20] a6, with `comp` in ecx. pushad then pushfd shift that by 36, and pushad stores
// ECX at +24 of its own block. Each argument push shifts the rest by a further 4, which is why the
// reads below all land on +60 after the first.
__declspec(naked) static void PlayInnerStub() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+36]          // return address -> caller
        push eax
        mov  eax, [esp+60]          // a6
        push eax
        mov  eax, [esp+60]          // a5
        push eax
        mov  eax, [esp+60]          // pair
        push eax
        mov  eax, [esp+60]          // flags
        push eax
        mov  eax, [esp+60]          // action
        push eax
        mov  eax, [esp+52]          // saved ecx -> comp
        push eax
        call PlayInnerLog
        add  esp, 28
        popfd
        popad
        push esi                    // the six bytes the detour overwrote, re-executed verbatim
        push edi
        mov  edi, [esp+0Ch]
        jmp  dword ptr [g_playResumeAt]
    }
}

static void InstallPlayProbe() {
    const uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_PLAY_INNER);
    if (IsBadReadPtr(p, 6) || memcmp(p, kPlayInnerHead, 6) != 0) {
        Log("[cc] sub_A56790 head does not match -- action-play probe NOT installed");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_PLAY_INNER), 6, PAGE_EXECUTE_READWRITE, &old)) {
        Log("[cc] VirtualProtect(sub_A56790) failed %lu", GetLastError());
        return;
    }
    memcpy(g_playSaved, p, 6);
    uint8_t patch[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&PlayInnerStub) -
                                             (ADDR_PLAY_INNER + 5));
    memcpy(patch + 1, &rel, 4);
    memcpy(reinterpret_cast<void*>(ADDR_PLAY_INNER), patch, 6);
    VirtualProtect(reinterpret_cast<void*>(ADDR_PLAY_INNER), 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(ADDR_PLAY_INNER), 6);
    g_playHooked = true;
    Log("[cc] sub_A56790 action-play probe installed (log only, windowed to the clash)");
}

static void RemovePlayProbe() {
    if (!g_playHooked) return;
    DWORD old = 0;
    if (VirtualProtect(reinterpret_cast<void*>(ADDR_PLAY_INNER), 6, PAGE_EXECUTE_READWRITE, &old)) {
        memcpy(reinterpret_cast<void*>(ADDR_PLAY_INNER), g_playSaved, 6);
        VirtualProtect(reinterpret_cast<void*>(ADDR_PLAY_INNER), 6, old, &old);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(ADDR_PLAY_INNER), 6);
    }
    g_playHooked = false;
}

// =============================================================================================
// CLASH OVERSHOOT TRACE (diagnostic, read-only).
//
// The clash gate fires at TriggerClashDistance (6.25) and the move then ends -- nothing in our port
// stops the attacker's sprint, so the question is whether he keeps closing through the defender and
// how fast. This samples the pair distance and BOTH positions for 2 s after the clash, which also
// answers the older "PRINCE 3.469, ENEMY 0.000" question: whether the defender closes at all.
// Its own copies of the entities, because `s` is cleared the moment the move ends.
//
// 2026-09-22: extended into a teleport detector for "after the QTE both are sent back to where the
// Warrior started the charge". The snap happens after the old 2 s window closed, so this now samples
// EVERY tick for 10 s but only logs the first 12 samples, action changes, a 1 s heartbeat, and any
// tick-to-tick jump over 0.75 units -- reporting where each actor landed relative to its position at
// the clash and at the charge's bind. Read-only.
struct ClashTrace {
    uint32_t attEnt, defEnt, attRec, defRec;
    uint64_t until, next, beat, t0;
    int      n;
    float    startDist;
    float    lastA[3], lastD[3];
    bool     haveLast;
    uint32_t lastActA, lastActD;
    float    clashA[3], clashD[3];
};
static ClashTrace g_ct = {};
static float g_bindPosAtt[3], g_bindPosDef[3];    // set when the charge binds (StartChargeMove)

static void ClashTraceArm(float dist) {
    memset(&g_ct, 0, sizeof(g_ct));
    g_ct.attEnt = s.attackerEnt; g_ct.defEnt = s.defenderEnt;
    g_ct.attRec = s.attackerRec; g_ct.defRec = s.defenderRec;
    g_ct.t0 = GetTickCount64();
    g_ct.until = g_ct.t0 + 10000;
    g_ct.startDist = dist;
    float t[4];
    if (EntityPos(g_ct.attEnt, t)) memcpy(g_ct.clashA, t, 12);
    if (EntityPos(g_ct.defEnt, t)) memcpy(g_ct.clashD, t, 12);
}

static float Dist3(const float* a, const float* b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return sqrtf(x * x + y * y + z * z);
}

// DIAGNOSTIC (2026-09-22), read-only: each duellist's collision layer and duel sub-state.
// The complex attack starts with both roots on one point. Console lets them overlap because its
// ComplexAttack enter (X360 sub_8272CB10 / PC sub_812E00) switches the owner's filter to layer 20,
// CharacterNoCharacterCollision (sub_82187660 / sub_844160 on sub_A11C30(...)+116, low 6 bits); its
// exit (sub_7E9DE0) puts 5 back. The traces settle at a fixed 1.68 gap -- two capsules resting on each
// other -- so this logs the live layer (5 Character, 20 no-char, 21 MainCharacter...) of both, read from
// the CharacterComponent (the component sub_A11C30 resolves, descriptor 0xE92900).
static bool CollLayer(uint32_t ent, uint32_t* layer, uint32_t* word) {
    *layer = 0xFF; *word = 0;
    uint32_t cc = 0;
    __try { cc = GetCharComp(ent); } __except (EXCEPTION_EXECUTE_HANDLER) { cc = 0; }   // sub_A11C30's target
    if (!cc || !RdU32(cc + 116, word)) return false;
    *layer = *word & 0x3F;
    return true;
}

static void CorrDump(const char* when);
static void ClashTraceTick() {
    if (!g_ct.until) return;
    const uint64_t now = GetTickCount64();
    if (now > g_ct.until) {
        Log("[cc] TRACE: done (%d samples over 10 s, clash distance was %.2f)", g_ct.n, g_ct.startDist);
        g_ct.until = 0;
        return;
    }
    ++g_ct.n;
    float pa[4] = {0,0,0,0}, pd[4] = {0,0,0,0};
    const bool oka = EntityPos(g_ct.attEnt, pa), okd = EntityPos(g_ct.defEnt, pd);
    if (!oka || !okd) return;
    const uint32_t actA = CurActionId(g_ct.attRec), actD = CurActionId(g_ct.defRec);
    const float jumpA = g_ct.haveLast ? Dist3(pa, g_ct.lastA) : 0.0f;
    const float jumpD = g_ct.haveLast ? Dist3(pd, g_ct.lastD) : 0.0f;
    const bool jumped  = jumpA > 0.75f || jumpD > 0.75f;
    const bool actChg  = g_ct.haveLast && (actA != g_ct.lastActA || actD != g_ct.lastActD);
    const bool beat    = now >= g_ct.beat;
    if (g_ct.n <= 12 || jumped || actChg || beat) {
        if (beat) g_ct.beat = now + 1000;
        float prog = 0.0f;
        __try { prog = ActionProgressRec(g_ct.attRec); } __except (EXCEPTION_EXECUTE_HANDLER) { prog = -1.0f; }
        Log("[cc] TRACE %3d t=+%5llums %s att=(%.2f %.2f %.2f) def=(%.2f %.2f %.2f) dist=%.2f | "
            "actions att=%08x def=%08x attProgress=%.2f",
            g_ct.n, now - g_ct.t0, jumped ? "*** JUMP ***" : (actChg ? "action->  " : "          "),
            pa[0], pa[1], pa[2], pd[0], pd[1], pd[2], Dist3(pa, pd), actA, actD, prog);
        if (jumped)
            Log("[cc] TRACE       jump att %.2f def %.2f | landed: att %.2f from clash pos, %.2f from bind "
                "pos; def %.2f from clash pos, %.2f from bind pos | move %s",
                jumpA, jumpD, Dist3(pa, g_ct.clashA), Dist3(pa, g_bindPosAtt),
                Dist3(pd, g_ct.clashD), Dist3(pd, g_bindPosDef), g_moveObj ? "still alive" : "gone");
    }
    if (g_ct.n == 1 || g_ct.n == 3) CorrDump(g_ct.n == 1 ? "@1" : "@3");
    if (g_ct.n == 1 || g_ct.n == 2 || g_ct.n == 3 || g_ct.n == 6 || g_ct.n == 12) {
        uint32_t la = 0xFF, sa = 0xFF, ld = 0xFF, sd = 0xFF;
        __try { CollLayer(g_ct.attEnt, &la, &sa); CollLayer(g_ct.defEnt, &ld, &sd); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[cc] LAYER probe faulted"); }
        Log("[cc] LAYER @%d attacker layer=%u (filter %08x) | defender layer=%u (filter %08x)",
            g_ct.n, la, sa, ld, sd);
    }
    memcpy(g_ct.lastA, pa, 12); memcpy(g_ct.lastD, pd, 12);
    g_ct.lastActA = actA; g_ct.lastActD = actD;
    g_ct.haveLast = true;
}

// =============================================================================================
// DIAGNOSTIC (2026-09-22), read-only: who puts both duellists on one point at the clash.
// Every clash since the start of this port co-locates the pair within one frame (gap 0.05-0.09),
// the defender travelling along pure world Y. This logs every call of the entity position setter
// sub_591590 (__thiscall(ent, const float* pos)) that targets either duellist in the 600 ms after
// Clash() starts, with the caller and the caller's caller. Runs the original untouched.
// =============================================================================================
static const uintptr_t ADDR_SETPOS = EXE(0x00591590);
static uintptr_t g_setPosResume = ADDR_SETPOS + 6;
static uint32_t  g_spAtt = 0, g_spDef = 0;
static uint64_t  g_spUntil = 0, g_spT0 = 0;
static int       g_spLogged = 0;

extern "C" void __stdcall SetPosProbe(uint32_t ent, const float* pos, uint32_t ret, uint32_t ebp) {
    if (!g_spUntil || !ent || (ent != g_spAtt && ent != g_spDef)) return;
    const uint64_t now = GetTickCount64();
    if (now > g_spUntil || g_spLogged >= 60) return;
    ++g_spLogged;
    float want[3] = {0,0,0}, cur[4] = {0,0,0,0};
    __try { memcpy(want, pos, 12); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    EntityPos(ent, cur);
    uint32_t ret2 = 0;
    if (ebp && !IsBadReadPtr(reinterpret_cast<void*>(ebp + 4), 4)) RdU32(ebp + 4, &ret2);
    const float dx = want[0] - cur[0], dy = want[1] - cur[1], dz = want[2] - cur[2];
    uint64_t clk = 0;
    __try { clk = *reinterpret_cast<volatile uint64_t*>(EXE(0x00F33318)); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    Log("[cc] SETPOS t=+%3llums clk=%llu %s %08x: (%.2f %.2f %.2f) -> (%.2f %.2f %.2f)  moved %.2f  caller=%08x <- %08x",
        now - g_spT0, clk, ent == g_spAtt ? "attacker" : "defender", ent, cur[0], cur[1], cur[2],
        want[0], want[1], want[2], sqrtf(dx * dx + dy * dy + dz * dz), ret, ret2);
}

__declspec(naked) static void SetPosStub() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+12]      // saved EBP -- still the caller's frame pointer
        push eax
        mov  eax, [esp+40]      // return address   (36 + the push above)
        push eax
        mov  eax, [esp+48]      // arg0, the position pointer
        push eax
        mov  eax, [esp+40]      // saved ECX -> the entity (28 + 12)
        push eax
        call SetPosProbe
        popfd
        popad
        push ebp                // displaced: 55
        mov  ebp, esp           // displaced: 8B EC
        and  esp, 0FFFFFFF0h    // displaced: 83 E4 F0
        jmp  dword ptr [g_setPosResume]
    }
}

static void InstallSetPosProbe() {
    static const uint8_t kHead[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_SETPOS);
    if (memcmp(f, kHead, 6) != 0) { Log("[cc] SETPOS probe: unexpected bytes at %08x -- not installed", ADDR_SETPOS); return; }
    DWORD old = 0;
    if (!VirtualProtect(f, 6, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&SetPosStub) - (ADDR_SETPOS + 5));
    f[5] = 0x90;
    VirtualProtect(f, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] SETPOS probe installed on sub_591590 (read-only, 600 ms after each clash)");
}

// DIAGNOSTIC (2026-09-22), read-only: the position-correction setup sub_7EA1C0(this, actionId).
// The target the pair is blended onto (this+512) is `reference entity matrix * descriptor offset`,
// with the descriptor taken off the DuelAction (this+644) and the reference chosen by its type
// (1 opponent, 2 fightMgr+64, 3 fightMgr+1280). This logs the descriptor for either duellist in the
// clash window, and ClashTraceTick dumps the resulting target a frame later.
static const uintptr_t ADDR_CORR_SETUP = EXE(0x007EA1C0);
static uintptr_t g_corrResume = ADDR_CORR_SETUP + 6;
static uint32_t  g_corrObj[4];
static int       g_corrN = 0;

static uint32_t RefSlotObj(uint32_t slotAddr) {
    uint32_t slot = 0, obj = 0, fl = 0;
    if (!RdU32(slotAddr, &slot) || !slot) return 0;
    if (!RdU32(slot + 8, &fl) || !(fl & 0x10000000u)) return 0;
    RdU32(slot, &obj);
    return obj;
}

extern "C" void __stdcall CorrSetupProbe(uint32_t self, uint32_t actionId, uint32_t ret) {
    if (!g_spUntil || GetTickCount64() > g_spUntil) return;
    uint32_t ent = 0;
    if (!RdU32(self + 108, &ent) || (ent != g_spAtt && ent != g_spDef)) return;
    uint32_t desc = 0, bone = 0;
    RdU32(self + 644, &desc); RdU32(self + 568, &bone);
    float off[4] = {0,0,0,0}; uint32_t mode = 0, type = 0, win = 0; float w0 = -1, w1 = -1;
    if (desc) {
        for (int i = 0; i < 4; ++i) RdF32(desc + 16 + 4 * i, &off[i]);
        RdU32(desc + 32, &mode); RdU32(desc + 36, &type); RdU32(desc + 40, &win);
        if (win) { RdF32(win + 4, &w0); RdF32(win + 8, &w1); }
    }
    const uint32_t mgr = FightManager();
    uint32_t ref = 0, fm52 = 0; uint8_t f666 = 0, f1882 = 0;
    if (mgr) { RdU32(mgr + 52, &fm52); RdU8(mgr + 666, &f666); RdU8(mgr + 1882, &f1882); }
    if (type == 1) ref = OpponentOf(mgr, ent);
    else if (type == 2 && fm52 != 1 && f666) ref = RefSlotObj(mgr + 64);
    else if (type == 3 && fm52 != 1 && f1882) ref = RefSlotObj(mgr + 1280);
    Log("[cc] CORR setup %s %08x: action %08x desc %08x mode(OffSetType) %u refType %u -> ref %08x (%s) "
        "offset (%.2f %.2f %.2f, %.1f deg) window [%.2f %.2f] bone %08x caller %08x",
        ent == g_spAtt ? "attacker" : "defender", ent, actionId, desc, mode, type, ref,
        ref == g_spAtt ? "the attacker" : ref == g_spDef ? "the defender" : ref ? "OTHER" : "none",
        off[0], off[1], off[2], off[3], w0, w1, bone, ret);
    bool known = false;
    for (int i = 0; i < g_corrN; ++i) if (g_corrObj[i] == self) known = true;
    if (!known && g_corrN < 4) g_corrObj[g_corrN++] = self;
}

__declspec(naked) static void CorrSetupStub() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+36]      // return address
        push eax
        mov  eax, [esp+44]      // arg0: action id (40 + 4)
        push eax
        mov  eax, [esp+36]      // saved ECX: this (28 + 8)
        push eax
        call CorrSetupProbe
        popfd
        popad
        push ebp                // displaced: 55
        mov  ebp, esp           // displaced: 8B EC
        and  esp, 0FFFFFFF0h    // displaced: 83 E4 F0
        jmp  dword ptr [g_corrResume]
    }
}

static void CorrDump(const char* when) {
    for (int i = 0; i < g_corrN; ++i) {
        const uint32_t o = g_corrObj[i];
        uint32_t ent = 0, act = 0, type = 0, ref = 0; uint8_t f[4] = {0,0,0,0};
        float off[4] = {0,0,0,0}, tgt[4] = {0,0,0,0}, st[4] = {0,0,0,0}, rp[4] = {0,0,0,0}, rf[4] = {0,0,0,0};
        float w0 = 0, w1 = 0;
        RdU32(o + 108, &ent); RdU32(o + 468, &act); RdU32(o + 472, &type); RdU32(o + 640, &ref);
        for (int k = 0; k < 4; ++k) {
            RdU8(o + 464 + k, &f[k]);
            RdF32(o + 480 + 4 * k, &off[k]); RdF32(o + 512 + 4 * k, &tgt[k]); RdF32(o + 496 + 4 * k, &st[k]);
            RdF32(o + 576 + 48 + 4 * k, &rp[k]); RdF32(o + 576 + 16 + 4 * k, &rf[k]);
        }
        RdF32(o + 560, &w0); RdF32(o + 564, &w1);
        Log("[cc] CORR %s obj %08x %s: action %08x type %u ref %08x | start (%.2f %.2f) offset (%.2f %.2f %.2f) "
            "refPos (%.2f %.2f) refFwd (%.2f %.2f) -> TARGET (%.2f %.2f %.2f) | window [%.2f %.2f] flags %u%u%u%u",
            when, o, ent == g_spAtt ? "attacker" : ent == g_spDef ? "defender" : "other", act, type, ref,
            st[0], st[1], off[0], off[1], off[2], rp[0], rp[1], rf[0], rf[1], tgt[0], tgt[1], tgt[2],
            w0, w1, f[0], f[1], f[2], f[3]);
    }
}

static void InstallCorrSetupProbe() {
    static const uint8_t kHead[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_CORR_SETUP);
    if (memcmp(f, kHead, 6) != 0) { Log("[cc] CORR probe: unexpected bytes at %08x -- not installed", ADDR_CORR_SETUP); return; }
    DWORD old = 0;
    if (!VirtualProtect(f, 6, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&CorrSetupStub) - (ADDR_CORR_SETUP + 5));
    f[5] = 0x90;
    VirtualProtect(f, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] CORR probe installed on sub_7EA1C0 (read-only, clash window)");
}

// DIAGNOSTIC (2026-09-22), read-only: who changes a duellist's collision layer around the clash.
// Both duellists sit on layer 20 (CharacterNoCharacterCollision) up to the clash and on 5 (Character)
// from the first trace sample on, so the pair collides through the whole complex attack. Every layer
// write goes through sub_844160 (__thiscall(filterWord, layer); X360 sub_82187660); this logs the ones
// aimed at either duellist's CharacterComponent+116 from the bind until 1.5 s after the clash.
static const uintptr_t ADDR_SET_LAYER = EXE(0x00844160);       // 8B 54 24 04 57 8B F9 -> 7 displaced
static uintptr_t g_setLayerResume = ADDR_SET_LAYER + 7;
static uint32_t  g_lwFilt[2] = {0, 0};
static uint64_t  g_lwUntil = 0, g_lwT0 = 0;

static void LayerWatchArm(uint32_t attEnt, uint32_t defEnt) {
    uint32_t cc = 0;
    g_lwFilt[0] = g_lwFilt[1] = 0;
    __try { cc = GetCharComp(attEnt); } __except (EXCEPTION_EXECUTE_HANDLER) { cc = 0; }
    if (cc) g_lwFilt[0] = cc + 116;
    __try { cc = GetCharComp(defEnt); } __except (EXCEPTION_EXECUTE_HANDLER) { cc = 0; }
    if (cc) g_lwFilt[1] = cc + 116;
    g_lwT0 = GetTickCount64();
    g_lwUntil = g_lwT0 + 30000;       // narrowed to clash + 1.5 s by Clash()
}

extern "C" void __stdcall SetLayerProbe(uint32_t filt, uint32_t layer, uint32_t ret, uint32_t ebp) {
    if (!g_lwUntil || !filt || (filt != g_lwFilt[0] && filt != g_lwFilt[1])) return;
    const uint64_t now = GetTickCount64();
    if (now > g_lwUntil) { g_lwUntil = 0; return; }
    uint32_t w = 0, ret2 = 0;
    RdU32(filt, &w);
    if (ebp && !IsBadReadPtr(reinterpret_cast<void*>(ebp + 4), 4)) RdU32(ebp + 4, &ret2);
    Log("[cc] SETLAYER t=+%llums %s: %u -> %u  caller=%08x <- %08x",
        now - g_lwT0, filt == g_lwFilt[0] ? "attacker" : "defender", w & 0x3F, layer, ret, ret2);
}

__declspec(naked) static void SetLayerStub() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+12]      // saved EBP
        push eax
        mov  eax, [esp+40]      // return address (36 + 4)
        push eax
        mov  eax, [esp+48]      // arg0 = layer (40 + 8)
        push eax
        mov  eax, [esp+40]      // saved ECX = filter word (28 + 12)
        push eax
        call SetLayerProbe
        popfd
        popad
        mov  edx, [esp+4]       // displaced: 8B 54 24 04
        push edi                // displaced: 57
        mov  edi, ecx           // displaced: 8B F9
        jmp  dword ptr [g_setLayerResume]
    }
}

static void InstallSetLayerProbe() {
    static const uint8_t kHead[7] = { 0x8B, 0x54, 0x24, 0x04, 0x57, 0x8B, 0xF9 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_SET_LAYER);
    if (memcmp(f, kHead, 7) != 0) { Log("[cc] SETLAYER probe: unexpected bytes at %08x -- not installed", ADDR_SET_LAYER); return; }
    DWORD old = 0;
    if (!VirtualProtect(f, 7, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&SetLayerStub) - (ADDR_SET_LAYER + 5));
    f[5] = 0x90; f[6] = 0x90;
    VirtualProtect(f, 7, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] SETLAYER probe installed on sub_844160 (read-only, bind -> clash + 1.5 s)");
}

// DIAGNOSTIC (2026-09-22), read-only: every on/off of the fight camera list (fightMgr+32, the list
// the sprint broadcasts 1 on -- X360 sub_82471510, PC sub_4F27A0) with its caller, for the "camera
// stuck on the clash camera" report. Console turns it off from the AI goal's camera flag (+0x774,
// sub_82719F20 / PC sub_806520 and the event cases of sub_82742D28 / PC sub_8290A0), from ReturnToWait
// (sub_827EDDB0), and from the mode setter (sub_827071C8 / PC sub_7EA8A0: player duel, mode 1 -> 0,
// mode 2 -> 1).
static const uintptr_t ADDR_BROADCAST1 = EXE(0x004F27A0);      // 56 8B 71 04 80 7E 10 00 -> 8 displaced
static uintptr_t g_bcResume = ADDR_BROADCAST1 + 8;         // lands on the jz, flags from the cmp

extern "C" void __stdcall CamBroadcastProbe(uint32_t list, uint32_t value, uint32_t ret) {
    const uint32_t mgr = FightManager();
    if (!mgr || list != mgr + FM_CAMERA) return;
    Log("[cc] CAMERA fightMgr+32 <- %u  caller=%08x", value, ret);
}

__declspec(naked) static void CamBroadcastStub() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+36]      // return address
        push eax
        mov  eax, [esp+44]      // arg0 = value (40 + 4)
        push eax
        mov  eax, [esp+36]      // saved ECX = the listener list (28 + 8)
        push eax
        call CamBroadcastProbe
        popfd
        popad
        push esi                            // displaced: 56
        mov  esi, [ecx+4]                   // displaced: 8B 71 04
        cmp  byte ptr [esi+10h], 0          // displaced: 80 7E 10 00
        jmp  dword ptr [g_bcResume]
    }
}

static void InstallCamBroadcastProbe() {
    static const uint8_t kHead[8] = { 0x56, 0x8B, 0x71, 0x04, 0x80, 0x7E, 0x10, 0x00 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_BROADCAST1);
    if (memcmp(f, kHead, 8) != 0) { Log("[cc] CAMERA probe: unexpected bytes at %08x -- not installed", ADDR_BROADCAST1); return; }
    DWORD old = 0;
    if (!VirtualProtect(f, 8, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&CamBroadcastStub) - (ADDR_BROADCAST1 + 5));
    f[5] = f[6] = f[7] = 0x90;
    VirtualProtect(f, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] CAMERA probe installed on sub_4F27A0 (read-only, fightMgr+32 only)");
}

// DIAGNOSTIC (2026-09-25), read-only: the camera stays on after a clash the Prince wins. The mode
// setter sub_7EA8A0 (X360 sub_827071C8) turns it on for mode 2; the turn-offs are in the AI goal's
// event handler sub_8290A0 (X360 sub_82742D28): events 0xD/0x10/0x11/0x27/0x1A/0x42/0x41 broadcast 0
// only when goal+1908 is set, and most of them only while the goal's state (goal+60 -> +8) is 8 or 9.
// Log every event a goal receives for 15 s after a clash, with those three values.
static const uintptr_t ADDR_GOAL_EVENT = EXE(0x008290A0);       // 55 8B EC 83 E4 F0 83 EC 44 -> 9 displaced
static uintptr_t g_goalEvtResume = ADDR_GOAL_EVENT + 9;
static uint64_t  g_goalEvtUntil  = 0;

extern "C" void __stdcall GoalEventProbe(uint32_t goal, uint32_t evt) {
    if (GetTickCount64() > g_goalEvtUntil) return;
    uint32_t id = 0, st = 0, stType = 0, cnt = 0;
    uint8_t flag = 0;
    RdU32(evt + 20, &id);
    RdU8(goal + 1908, &flag);
    RdU32(goal + 60, &st);
    if (st) RdU32(st + 8, &stType);
    RdU32(goal + 944, &cnt);
    Log("[cc] GOALEVT goal=%08x event 0x%x | +1908=%u state=%08x type=%u +944=%d", goal, id, flag, st,
        stType, (int)cnt);
}

__declspec(naked) static void GoalEventStub() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+40]      // arg0 = the event (36 + 4)
        push eax
        push ecx                // the goal
        call GoalEventProbe
        popfd
        popad
        push ebp                            // displaced: 55
        mov  ebp, esp                       // displaced: 8B EC
        and  esp, 0FFFFFFF0h                // displaced: 83 E4 F0
        sub  esp, 44h                       // displaced: 83 EC 44
        jmp  dword ptr [g_goalEvtResume]
    }
}

static void InstallGoalEventProbe() {
    static const uint8_t kHead[9] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x44 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_GOAL_EVENT);
    if (memcmp(f, kHead, 9) != 0) { Log("[cc] GOALEVT probe: unexpected bytes at %08x -- not installed", ADDR_GOAL_EVENT); return; }
    DWORD old = 0;
    if (!VirtualProtect(f, 9, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&GoalEventStub) - (ADDR_GOAL_EVENT + 5));
    f[5] = f[6] = f[7] = f[8] = 0x90;
    VirtualProtect(f, 9, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] GOALEVT probe installed on sub_8290A0 (read-only, 15 s after each clash)");
}

// [D14] ELIKA'S JOIN TELEPORT -- console's Epilogue gate, restored.  Always on; cfg
//      `cc_keep_pc_elika_join` restores PC's.
//      When Elika's fight record is created, the fight update (PC sub_8173A0, X360 sub_82732C90)
//      teleports her beside the Prince if she is far away -- dist > 8, or dist > 5 with more than 0.2
//      of height between them, or no line of sight (sub_8AF330 / sub_82359628) -- and sets
//      FM[+2160] (X360 +2976), which makes the join (sub_82CE50 / sub_82746B88) send her DuelEvent 45.
//      Console adds one gate PC dropped, on that branch only:
//          if (!FM[2978] || (dist > 5 && |dz| > 0.2) || lineBlocked)  teleport
//      FM[2978] is set at fight start (sub_82730F88) when the world carries a DLCWorldComponent
//      (sub_8247A870(world, 0xB98B6142)) -- the Epilogue. So in the Epilogue a knocked-down Elika left
//      where the scene put her is NOT pulled to the Prince for being far away on open ground. PC has
//      no FM[2978]; "the world has a DLCWorldComponent" is "the current world is DLCWorld".
//      Patch A (0x817593, the dist > 8 compare) keeps the line-of-sight result (al, v15); patch B
//      (0x8175E3, the new-record branch) applies console's gate and, when it says no, goes to
//      0x817706 with the return value still 1, as console's loc_827330A0 does.
static const uintptr_t ADDR_JOIN_DIST8   = EXE(0x00817593);   // comiss xmm0,[D31158]; ja 0x8175A4 (9 bytes)
static const uintptr_t ADDR_JOIN_NEWREC  = EXE(0x008175E3);   // jnz loc_8176B1 (0F 85 C8 00 00 00)
static uintptr_t g_join81759C = EXE(0x0081759C), g_join8175A4 = EXE(0x008175A4), g_join8175E9 = EXE(0x008175E9);
static uintptr_t g_join8176B1 = EXE(0x008176B1), g_join817706 = EXE(0x00817706);
static uint8_t   g_joinLos = 0;
static const float kJoinEight = 8.0f;
static bool      g_joinGate = true;

static bool IsDlcWorld() {
    __try {
        uint32_t mgr = *reinterpret_cast<uint32_t*>(EXE(0x00F382E8));          // world manager
        if (!mgr) return false;
        uint32_t* h = *reinterpret_cast<uint32_t**>(mgr + 64);           // current-world handle
        return h && !IsBadReadPtr(h, 16) && h[3] == 0x60AE0000u;         // DLCWorld
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

extern "C" int __stdcall ElikaJoinGate(float dist, float dz) {
    const bool height = dist > 5.0f && fabsf(dz) > 0.2f;
    const bool los = g_joinLos != 0;
    const bool dlc = IsDlcWorld();
    const bool skip = g_joinGate && dlc && !height && !los;
    Log("[elika] [D14] join teleport: dist %.2f dz %.2f height %d lineBlocked %d epilogue %d -> %s", dist, dz,
        (int)height, (int)los, (int)dlc, skip ? "SKIPPED (console: Epilogue, far on open ground)" : "teleport (as console)");
    return skip ? 1 : 0;
}

__declspec(naked) static void JoinDist8Stub() {
    __asm {
        mov  byte ptr [g_joinLos], al       // v15: sub_8AF330 said the line is blocked
        comiss xmm0, dword ptr [kJoinEight] // displaced: comiss xmm0, ds:dword_D31158 (8.0)
        ja   to_a4                          // displaced: ja 0x8175A4
        jmp  dword ptr [g_join81759C]
    to_a4:
        jmp  dword ptr [g_join8175A4]
    }
}

__declspec(naked) static void JoinNewRecStub() {
    __asm {
        jz   not_new                        // flags from `cmp byte [esp+1Ah], 0` (v28)
        push eax                            // eax/ecx/edx carry the clock into 0x8176B1
        push ecx
        push edx
        mov  eax, [esp+12+58h]              // dz  (var_108)
        push eax
        mov  eax, [esp+16+70h]              // dist (var_F0)
        push eax
        call ElikaJoinGate
        test eax, eax
        pop  edx
        pop  ecx
        pop  eax
        jnz  skip
        jmp  dword ptr [g_join8176B1]
    skip:
        jmp  dword ptr [g_join817706]
    not_new:
        jmp  dword ptr [g_join8175E9]
    }
}

static void InstallElikaJoinGate() {
    static const uint8_t kA[9] = { 0x0F, 0x2F, 0x05, 0x58, 0x11, 0xD3, 0x00, 0x77, 0x08 };
    static const uint8_t kAGog[9] = { 0x0F, 0x2F, 0x05, 0x58, 0x12, 0xD3, 0x00, 0x77, 0x08 };
    static const uint8_t kB[6] = { 0x0F, 0x85, 0xC8, 0x00, 0x00, 0x00 };
    uint8_t* a = reinterpret_cast<uint8_t*>(ADDR_JOIN_DIST8);
    uint8_t* b = reinterpret_cast<uint8_t*>(ADDR_JOIN_NEWREC);
    if (memcmp(a, exe::Pick(kA, kAGog), 9) != 0 || memcmp(b, kB, 6) != 0) {
        Log("[elika] [D14] sub_8173A0 bytes not as expected -- join gate not installed");
        return;
    }
    DWORD old = 0;
    if (VirtualProtect(a, 9, PAGE_EXECUTE_READWRITE, &old)) {
        a[0] = 0xE9;
        *reinterpret_cast<int32_t*>(a + 1) =
            static_cast<int32_t>(reinterpret_cast<uintptr_t>(&JoinDist8Stub) - (ADDR_JOIN_DIST8 + 5));
        a[5] = a[6] = a[7] = a[8] = 0x90;
        VirtualProtect(a, 9, old, &old);
    }
    if (VirtualProtect(b, 6, PAGE_EXECUTE_READWRITE, &old)) {
        b[0] = 0xE9;
        *reinterpret_cast<int32_t*>(b + 1) =
            static_cast<int32_t>(reinterpret_cast<uintptr_t>(&JoinNewRecStub) - (ADDR_JOIN_NEWREC + 5));
        b[5] = 0x90;
        VirtualProtect(b, 6, old, &old);
    }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[elika] [D14] Elika join teleport: console's Epilogue gate installed (sub_8173A0 0x817593 / 0x8175E3)");
}

// DIAGNOSTIC (2026-09-25), read-only: every camera switch, sub_A4C970(camera, force) (cdecl) -- the
// sink CameraExecution (vt slot 13, sub_A4E6E0) activates its holder's camera through. Logged for 2 s
// after each clash with the game clock, which SETPOS also prints: equal clocks = the same frame, so
// the instant-clash "teleport back" can be placed before, on or after the clash camera's cut.
static const uintptr_t ADDR_CAM_SWITCH = EXE(0x00A4C970);        // 56 B9 14 55 F4 00 -> 6 displaced
static uintptr_t g_camSwResume = ADDR_CAM_SWITCH + 6;
static uint64_t  g_camSwUntil = 0;
static int       g_camSwLogged = 0;

// The object's uid, through the registry slot its +4 indexes (sub_5137B0 / sub_513680: manager
// dword_E483B0, page table at +112, 16-byte slots {obj, ?, flags, uid}).
static uint32_t ObjUid(uint32_t obj) {
    __try {
        uint32_t packed = 0, pages = 0, page = 0, uid = 0;
        if (!obj || !RdU32(obj + 4, &packed)) return 0;
        const uint32_t idx = (packed & 0xE3FFFFFFu) - 1;
        if (idx == 0xFFFFFFFFu || !RdU32(EXE(0x00E483B0) + 112, &pages) || !pages) return 0;
        if (!RdU32(pages + 12 * (idx >> 14), &page) || !page) return 0;
        return RdU32(page + 16 * (idx & 0x3FFF) + 12, &uid) ? uid : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

static uint32_t g_camSwLastCam = 0, g_camSwLastCur = 0;
// Heuristic call chain: stack dwords inside the game's .text that follow a call instruction.
static int StackChain(uint32_t esp, uint32_t* out, int max) {
    int n = 0;
    __try {
        for (int i = 0; i < 160 && n < max; ++i) {
            const uint32_t v = *reinterpret_cast<const uint32_t*>(esp + 4 * i);
            if (v < 0x00401000 || v > 0x00B10000) continue;
            const uint8_t* c = reinterpret_cast<const uint8_t*>(v);
            if (c[-5] == 0xE8 || (c[-2] == 0xFF && (c[-1] & 0x38) == 0x10) || (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10) ||
                (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10))
                out[n++] = v;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}

extern "C" void __stdcall CamSwitchProbe(uint32_t cam, uint32_t force, uint32_t ret, uint32_t esp) {
    if (!g_camSwUntil || GetTickCount64() > g_camSwUntil || g_camSwLogged >= 90) return;
    uint64_t clk = 0;
    uint32_t mgr = 0, ref = 0, cur = 0, fl = 0;
    __try {
        clk = *reinterpret_cast<volatile uint64_t*>(EXE(0x00F33318));
        RdU32(EXE(0x00F38298), &mgr);
        if (mgr && RdU32(mgr + 76, &ref) && ref && RdU32(ref + 8, &fl) && (fl & 0x10000000u)) RdU32(ref, &cur);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    const uint32_t camUid = ObjUid(cam), curUid = ObjUid(cur);
    const bool early = GetTickCount64() - g_spT0 < 200;                 // unfolded while the thrash runs
    if (!early && camUid == g_camSwLastCam && curUid == g_camSwLastCur) return;   // the same request again
    g_camSwLastCam = camUid; g_camSwLastCur = curUid;
    ++g_camSwLogged;
    uint32_t ch[10] = {0};
    const int nch = StackChain(esp, ch, 10);
    char chain[160] = ""; int len = 0;
    for (int i = 0; i < nch && len < 140; ++i) len += _snprintf_s(chain + len, sizeof chain - len, _TRUNCATE, " %06x", ch[i]);
    Log("[cc] CAMSWITCH t=+%4llums clk=%llu -> camera uid %08x%s force=%u | current uid %08x%s caller=%08x chain:%s",
        GetTickCount64() - g_spT0, clk, camUid,
        (camUid == 0xd2420507u || camUid == 0xd2420508u) ? " (CLASH INST cam)" : "", force & 0xFF, curUid,
        (curUid == 0xd2420507u || curUid == 0xd2420508u) ? " (CLASH INST cam)" : "", ret, chain);
}

// [D13] THE CLASH CAMERA'S CUT, FINISHED IN THE FRAME IT IS ASKED FOR.  Always on;
//      cfg `cc_keep_late_clash_cut` restores PC's timing.
//      The clash start shot (INST d2420507/d2420508, DEF e935c064/e935c065) is entered through a
//      CutCameraTransition. The rule asks for it (CameraExecution slot 13, sub_A4E6E0 -> sub_A4C970)
//      in the same frame the complex attack snaps the pair together and DuelEvent 59 spaces the
//      Prince from the wall -- but PC's camera manager has already run that frame, so the transition
//      only updates (sub_A5E840 -> sub_9CF130 -> sub_9637F0: update the shot, copy its pose, switch)
//      on the NEXT frame, and the teleport frame is drawn from the old camera (measured: request at
//      clk N, the transition's own switch at clk N+500 = one frame later). Console shows the shot on
//      that frame. The transition's activation (sub_9D15A0) would finish a cut on the spot if its
//      data's byte +324 were clear; the clash cut's is set, so it waits. When a CameraExecution starts
//      a transition into one of those four shots, its finish (sub_9CF130) is run there and then, and the
//      render pose is published again (sub_A5EF70), because the manager publishes before it updates.
static const uintptr_t ADDR_TRANSITION_FINISH = EXE(0x009CF130); // __thiscall(transition), retn
static const uintptr_t ADDR_CAM_PUBLISH = EXE(0x00A5EF70);       // cdecl(): current camera pose -> render globals
static bool     g_sameFrameCut = true;
static uint8_t* g_camSwTramp = nullptr;                     // 56 B9 14 55 F4 00 + jmp 0xA4C976

static bool ClashStartShot(uint32_t uid) {
    return uid == 0xd2420507u || uid == 0xd2420508u || uid == 0xe935c064u || uid == 0xe935c065u;
}
static uint32_t CurrentCamera() {
    uint32_t mgr = 0, ref = 0, cur = 0, fl = 0;
    if (RdU32(EXE(0x00F38298), &mgr) && mgr && RdU32(mgr + 76, &ref) && ref && RdU32(ref + 8, &fl) && (fl & 0x10000000u))
        RdU32(ref, &cur);
    return cur;
}

extern "C" void __stdcall CamSwitchPost(uint32_t cam, uint32_t force, uint32_t ret) {
    if (!g_sameFrameCut || (force & 0xFF) || ret != EXE(0x00A4E6FA)) return;
    if (!g_camSwUntil || GetTickCount64() > g_camSwUntil) return;
    const uint32_t uid = ObjUid(cam);
    if (!ClashStartShot(uid)) return;
    const uint32_t tr = CurrentCamera();
    if (!tr || tr == cam) return;                           // no transition was started
    // The transition must be heading for this very shot: its destination ref at +320.
    uint32_t dref = 0, dfl = 0, dst = 0;
    if (!RdU32(tr + 320, &dref) || !dref || !RdU32(dref + 8, &dfl) || !(dfl & 0x10000000u) ||
        !RdU32(dref, &dst) || dst != cam) return;
    // sub_9D15A0 (the transition's activation) ends with `if (!this[324] && sub_970340(this))
    // sub_9CF130(this)` -- a cut whose data has +324 clear finishes on the spot. The clash cut's data
    // has it set, so it waits for the manager's next pass. sub_9CF130 is that finish: the cut's pose
    // update (vt+140 -> sub_9637F0, which updates the shot and copies its pose) and, while the
    // transition is current, sub_A4C970(shot, 1).
    __try { reinterpret_cast<void (__thiscall*)(uint32_t)>(ADDR_TRANSITION_FINISH)(tr); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[cc] [D13] transition %08x finish FAULTED", tr); return; }
    const uint32_t now = CurrentCamera();
    // The frame's render pose was published BEFORE this: sub_A5EF70 (the manager's pass) copies the
    // current camera's +16 / +32 / +52 into xmmword_F45590 / xmmword_F455A0 / dword_ECE7AC and only
    // then updates the camera. Publish again now that the shot is current and posed, so this frame is
    // drawn from it. Its trailing sub_A5E840(current) is a no-op: the cut already updated the shot this
    // frame, and sub_A0A770 lets a camera through once per frame.
    if (now == cam) {
        __try { reinterpret_cast<int (__cdecl*)()>(ADDR_CAM_PUBLISH)(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[cc] [D13] re-publish FAULTED"); }
    }
    uint64_t clk = 0;
    __try { clk = *reinterpret_cast<volatile uint64_t*>(EXE(0x00F33318)); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    Log("[cc] [D13] clash shot %08x: transition %08x run in the same frame (clk=%llu) -> current %08x%s",
        uid, tr, clk, ObjUid(now), now == cam ? " (the shot)" : " (transition still running)");
}

__declspec(naked) static void CamSwitchStub() {
    __asm {
        pushad
        pushfd
        lea  eax, [esp+36]      // the caller's stack, from the return address up
        push eax
        mov  eax, [esp+40]      // return address (36 + one push)
        push eax
        mov  eax, [esp+52]      // arg1: force  (36 + 8 + two pushes)
        push eax
        mov  eax, [esp+52]      // arg0: camera (36 + 4 + three pushes)
        push eax
        call CamSwitchProbe
        popfd
        popad
        push dword ptr [esp+8]  // force
        push dword ptr [esp+8]  // camera (4 + one push)
        call dword ptr [g_camSwTramp]   // the original sub_A4C970 (cdecl)
        add  esp, 8
        pushad
        pushfd
        mov  eax, [esp+36]      // return address
        push eax
        mov  eax, [esp+48]      // force  (36 + 8 + one push)
        push eax
        mov  eax, [esp+48]      // camera (36 + 4 + two pushes)
        push eax
        call CamSwitchPost
        popfd
        popad
        ret
    }
}

static void InstallCamSwitchProbe() {
    static const uint8_t kHead[6] = { 0x56, 0xB9, 0x14, 0x55, 0xF4, 0x00 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_CAM_SWITCH);
    if (memcmp(f, kHead, 6) != 0) { Log("[cc] CAMSWITCH probe: unexpected bytes at %08x -- not installed", ADDR_CAM_SWITCH); return; }
    g_camSwTramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_camSwTramp) return;
    memcpy(g_camSwTramp, kHead, 6);
    g_camSwTramp[6] = 0xE9;
    *reinterpret_cast<int32_t*>(g_camSwTramp + 7) =
        static_cast<int32_t>((ADDR_CAM_SWITCH + 6) - (reinterpret_cast<uintptr_t>(g_camSwTramp) + 11));
    DWORD old = 0;
    if (!VirtualProtect(f, 6, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&CamSwitchStub) - (ADDR_CAM_SWITCH + 5));
    f[5] = 0x90;
    VirtualProtect(f, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] CAMSWITCH probe installed on sub_A4C970 (3 s after each clash, repeats folded); [D13] same-frame clash cut %s",
        g_sameFrameCut ? "ON" : "OFF (cc_keep_late_clash_cut)");
}

// DIAGNOSTIC (2026-09-25), read-only: the DLC clash cameras are CameraRules selected purely by the
// character graph being in [150, 159, 144/160/161/260/300] (the complex-attack states), so a camera
// stuck on the clash means a graph that never left one. Log every graph state set on either duellist
// for 15 s after a clash. sub_6BBF90 = __thiscall(graphMgr, entity+196, a, b, c), retn 10h.
static const uintptr_t ADDR_SET_GRAPH = EXE(0x006BBF90);        // 83 EC 18 56 57 8B F9 -> 7 displaced
static uintptr_t g_setGraphResume = ADDR_SET_GRAPH + 7;
static uint32_t  g_graphEntA = 0, g_graphEntB = 0;

extern "C" void __stdcall SetGraphProbe(uint32_t channel, int a, int b, int c, uint32_t ret) {
    if (GetTickCount64() > g_goalEvtUntil) return;
    const uint32_t ent = channel - ENT_GRAPH_CHANNEL;
    if (ent != g_graphEntA && ent != g_graphEntB) return;
    Log("[cc] GRAPHSET %s ent=%08x [%d, %d, %d]  caller=%08x", ent == g_graphEntA ? "attacker" : "defender",
        ent, a, b, c, ret);
}

__declspec(naked) static void SetGraphStub() {
    __asm {
        pushad
        pushfd
        push dword ptr [esp+36]     // return address
        push dword ptr [esp+56]     // c    (40+12, +4 for the push above)
        push dword ptr [esp+56]     // b
        push dword ptr [esp+56]     // a
        push dword ptr [esp+56]     // channel
        call SetGraphProbe
        popfd
        popad
        sub  esp, 18h               // displaced: 83 EC 18
        push esi                    // displaced: 56
        push edi                    // displaced: 57
        mov  edi, ecx               // displaced: 8B F9
        jmp  dword ptr [g_setGraphResume]
    }
}

static void InstallSetGraphProbe() {
    static const uint8_t kHead[7] = { 0x83, 0xEC, 0x18, 0x56, 0x57, 0x8B, 0xF9 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_SET_GRAPH);
    if (memcmp(f, kHead, 7) != 0) { Log("[cc] GRAPHSET probe: unexpected bytes at %08x -- not installed", ADDR_SET_GRAPH); return; }
    DWORD old = 0;
    if (!VirtualProtect(f, 7, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&SetGraphStub) - (ADDR_SET_GRAPH + 5));
    f[5] = f[6] = 0x90;
    VirtualProtect(f, 7, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] GRAPHSET probe installed on sub_6BBF90 (read-only, duellists, 15 s after each clash)");
}

// DIAGNOSTIC (2026-09-25), read-only: the player's clash picks the DEFENDER camera book ("Clash
// Defender" e9308071, from [150,312,*]) instead of "Clash Instigator" (e9308072, from [150,311,*]).
// Both books open with a PopStateRuleCondition, whose evaluate sub_6D1850 is
//     cur = graphMgr->current[ch] (sub_6A2E50), prev = graphMgr->previous[ch] (sub_6A2E70)
//     return prev.path(node+0x50) ~ from(+0x0C) && cur.path ~ to(+0x24)      (309 = any)
// Log every evaluation whose "from" names 311/312, with the channel's real prev/cur paths.
static const uintptr_t ADDR_POPSTATE_EVAL = EXE(0x006D1850);    // 53 56 8B F1 8B 46 08 -> 7 displaced
static uint8_t* g_popStateTramp = nullptr;

static void DescInts(uint32_t desc, int* out) {             // {vt, arr@+4, packed@+8}, up to 3
    out[0] = out[1] = out[2] = -2;
    uint32_t arr = 0, n = 0;
    if (!RdU32(desc + 4, &arr) || !RdU32(desc + 8, &n) || !arr) return;
    n &= 0x3FFF;
    for (uint32_t i = 0; i < n && i < 3; ++i) RdU32(arr + 4 * i, reinterpret_cast<uint32_t*>(&out[i]));
}

extern "C" void __stdcall PopStateProbe(uint32_t cond, int result) {
    if (GetTickCount64() > g_goalEvtUntil) return;
    int from[3], to[3];
    DescInts(cond + 0x0C, from);
    if (from[1] != 311 && from[1] != 312) return;
    DescInts(cond + 0x24, to);
    uint32_t ch = 0, mgr = 0, cur = 0, prev = 0;
    RdU32(cond + 8, &ch);
    RdU32(EXE(0x00F37F28), &mgr);
    int pc[3] = {-2,-2,-2}, pp[3] = {-2,-2,-2};
    if (mgr && ch < 3) {
        uint32_t curArr = 0, prevArr = 0;
        RdU32(mgr + 264, &curArr); RdU32(mgr + 272, &prevArr);
        if (curArr) RdU32(curArr + 4 * ch, &cur);
        if (prevArr) RdU32(prevArr + 4 * ch, &prev);
        if (cur) DescInts(cur + 0x50, pc);
        if (prev) DescInts(prev + 0x50, pp);
    }
    static uint32_t lastCond = 0; static int lastKey = -1;
    const int key = result | (pp[1] << 1) ^ (pc[2] << 12);
    if (cond == lastCond && key == lastKey) return;
    lastCond = cond; lastKey = key;
    Log("[cc] POPSTATE cond=%08x ch=%u from[%d %d %d] to[%d %d %d] | prev[%d %d %d] cur[%d %d %d] -> %d",
        cond, ch, from[0], from[1], from[2], to[0], to[1], to[2], pp[0], pp[1], pp[2], pc[0], pc[1], pc[2],
        result);
}

__declspec(naked) static void PopStateStub() {
    __asm {
        push ecx                    // the condition
        push dword ptr [esp+8]      // arg0
        mov  eax, g_popStateTramp
        call eax                    // the original, ecx still the condition; pops 4
        movzx eax, al
        pop  ecx
        push eax                    // keep the answer
        push eax                    // result
        push ecx                    // cond
        call PopStateProbe          // pops 8
        pop  eax
        ret  4
    }
}

static void InstallPopStateProbe() {
    static const uint8_t kHead[7] = { 0x53, 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x08 };
    uint8_t* f = reinterpret_cast<uint8_t*>(ADDR_POPSTATE_EVAL);
    if (memcmp(f, kHead, 7) != 0) { Log("[cc] POPSTATE probe: unexpected bytes at %08x -- not installed", ADDR_POPSTATE_EVAL); return; }
    g_popStateTramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_popStateTramp) return;
    memcpy(g_popStateTramp, kHead, 7);
    g_popStateTramp[7] = 0xE9;
    *reinterpret_cast<int32_t*>(g_popStateTramp + 8) =
        static_cast<int32_t>((ADDR_POPSTATE_EVAL + 7) - (reinterpret_cast<uintptr_t>(g_popStateTramp) + 12));
    DWORD old = 0;
    if (!VirtualProtect(f, 7, PAGE_EXECUTE_READWRITE, &old)) return;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&PopStateStub) - (ADDR_POPSTATE_EVAL + 5));
    f[5] = f[6] = 0x90;
    VirtualProtect(f, 7, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] POPSTATE probe installed on sub_6D1850 (read-only, conditions from 311/312, 15 s after a clash)");
}

static void Clash() {
    g_playWindowUntil = GetTickCount64() + 1500;   // catch the native clash play too
    g_goalEvtUntil    = GetTickCount64() + 15000;
    g_graphEntA = s.attackerEnt; g_graphEntB = s.defenderEnt;
    g_spAtt = s.attackerEnt; g_spDef = s.defenderEnt;       // SETPOS probe window
    g_spT0 = GetTickCount64(); g_spUntil = g_spT0 + 600; g_spLogged = 0;
    g_camSwUntil = g_spT0 + 3000; g_camSwLogged = 0; g_camSwLastCam = g_camSwLastCur = 0;
    if (g_lwUntil) g_lwUntil = GetTickCount64() + 1500;   // SETLAYER window: until clash + 1.5 s
    g_corrN = 0;
    g_playLogged = 0;
    PreClashDump();     // BEFORE anything below can move either actor
    {   uint32_t la = 0xFF, fa = 0, ld = 0xFF, fd = 0;
        CollLayer(s.attackerEnt, &la, &fa); CollLayer(s.defenderEnt, &ld, &fd);
        Log("[cc] LAYER pre-clash attacker layer=%u (filter %08x) | defender layer=%u (filter %08x)", la, fa, ld, fd); }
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
    DumpAttackData(obj);

    // Node 25 is NOT entered here: console reaches it from the complex attack's result state
    // (see THE POST-CLASH STUN) -- CaResultProbe arms it, StunArmedTick starts it.
    { float d2 = -1.0f; PairDistSq(&d2); ClashTraceArm(d2 >= 0.0f ? sqrtf(d2) : -1.0f); }
    {   // same frame, after everything Clash() does: did the calls themselves move anyone?
        float a[4] = {0,0,0,0}, d[4] = {0,0,0,0};
        __try { EntityPos(s.attackerEnt, a); EntityPos(s.defenderEnt, d); }
        __except (EXCEPTION_EXECUTE_HANDLER) { }
        float oa[3], od[3];
        EntityOwnPos(s.attackerEnt, oa); EntityOwnPos(s.defenderEnt, od);
        Log("[cc] PRE-CLASH: after Clash() returned  entity gap %.2f | holds att=%08x def=%08x | "
            "OWN att=(%.2f %.2f) def=(%.2f %.2f)", PreGap(a, d), EntityHold(s.attackerEnt),
            EntityHold(s.defenderEnt), oa[0], oa[1], od[0], od[1]);
    }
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

static bool BindAndValidate(uint32_t instigatorEnt) {
    const uint32_t mgr = FightManager();
    if (!mgr) return GateFail("no fight manager", 0, 0);
    g_chargeInstigatorEnt = instigatorEnt;                  // [D3] = slot 110's `+0x459 = 1`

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
    // [D6] +0x348 on both = a pack at all; +0x34C on both = that pack IsA DuelPackAddon. fightMgr+0xBA2
    // is still skipped.
    const uint32_t packA = RecPack(recA), packB = RecPack(recB);
    if (!packA || !packB) return GateFail("DuelPack (record+0x248, X360 +0x348)", packA, packB);
    if (!IsDuelPackAddon(packA)) return GateFail("recA+0x34C: Prince's pack is not a DuelPackAddon", packA, PackVt(packA));
    if (!IsDuelPackAddon(packB)) return GateFail("recB+0x34C: pack is not a DuelPackAddon", packB, PackVt(packB));

    const bool aIsPlayer = Instigator(recA);                // [D3] controller vt[+444] = slot 111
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
    g_preN = 0;                 // new move: restart the pre-clash ring
    PreClashSample();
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

    if (!Instigator(s.recA)) return true;                   // [D3] slot 111, as sub_827EDCB8 reads it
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

    if (!Instigator(s.recA)) return;                        // [D3] slot 111, as sub_827FD370 reads it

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
    PreClashSample();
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
        if (Instigator(s.recA) && mgr) {                    // [D3] slot 111, as sub_827FD638 reads it
            __try { Broadcast1(mgr + FM_CAMERA, 1); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        Log("[cc] SPRINT: %.2f < TriggerClashDistance %.2f -- clash (sub_827FD638)", sqrtf(d2), trig);
        Clash();
        s.done = 1;
    }

    // [D3] slot 111 again: console reads the mash button INSIDE this branch (sub_8277A268 on the
    // global input object), so the whole mash block is the instigator's, not "the player's".
    if (Instigator(s.recA)) {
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
        if (Instigator(s.recA) && s.deadline != s.timerStart) {   // [D3] slot 111 (sub_827E8AB8)
            const uint64_t ref = s.freezeRef ? s.freezeRef : GetTickCount64();
            expired = (ref >= s.deadline);
        }
        s.windowLapsed = expired ? 1 : 0;
        if (expired) {
            const float p = ActionProgressRec(s.recA);
            s.wasEarly = (p < 0.5f) ? 1 : 0;
            s.lapsedSince = SafetyMs();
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
    s.phaseStart = SafetyMs();
    switch (p) {
        case PH_START:  StartEnter();  break;
        case PH_SPRINT: SprintEnter(); break;
        case PH_RTW:    RtWEnter();    break;
        default: break;
    }
}

// Ticked while the fight manager holds our move as RUNNING ([D1]).
static void Step() {
    const uint64_t now = SafetyMs();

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
        RdU32(EXE(0x00F33318), &lo);
        RdU32(EXE(0x00F3331C), &hi);
        const uint64_t clock = (static_cast<uint64_t>(hi) << 32) | lo;
        if (clock != g_lastStepClock) {
            g_lastStepClock = clock;
            g_pressTaken = false;
            Step();
            if (!g_pressTaken) TakePress();                          // [D2]
        }
    }
    const bool done = HookIsDone();                                  // sub_827E3CA0
    // [D1] slot 6 is the guard of the fight manager's done transition (+0xDA8, loc_7C89C0): the frame it
    // answers true, the move's HSM exits BEFORE the transition's action (sub_7E8500, DuelEvent 70) lets
    // the duels into the complex attack.
    if (done && self == g_moveObj && !s.hsmExited) {
        if (s.phase == PH_SPRINT) SprintExit();                      // sub_827E8AA8
        RootExit();                                                  // sub_827E89B0
        s.hsmExited = 1;
        s.phase = PH_IDLE;                                           // nothing left to tick
        Log("[cc] move %08x done: HSM exits run on the done transition, before sub_7E8500's DuelEvent 70",
            self);
    }
    return done;
}
static void __fastcall MoveSlot7_End(uint32_t self, uint32_t) {
    const Phase ph = s.phase;
    const uint32_t mashes = s.mashes;
    HookEnd();                                                       // sub_827E3D58
    if (!s.hsmExited) {                                              // ended without a done transition
        if (ph == PH_SPRINT) SprintExit();                           // the machine's teardown
        RootExit();
    }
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
    if (!g_host || !g_host->CfgHas || !g_host->CfgHas("DLC_LOG")) return;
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
    if (dir != 0) {
        // DIAGNOSTIC (2026-09-22): what sub_7E0370 (X360 sub_826DE730) judged. It compares the stick
        // the brain last handed the controller (vt slot 103 sub_7C9650 -> ctrl+296 vector, +328
        // magnitude) with the entity's basis (ctrl+4 -> matrix rows 1 and 2); 1 = more than 135 deg
        // from facing. "No charge after New Game from a loaded save" returns 1 on every press.
        uint32_t ctrl = 0, cent = 0; float v[4] = {0,0,0,0}, mag = 0, f[3] = {0,0,0};
        RdU32(rec + REC_CONTROLLER, &ctrl);
        if (ctrl) {
            for (int i = 0; i < 4; ++i) RdF32(ctrl + 296 + 4 * i, &v[i]);
            RdF32(ctrl + 328, &mag); RdU32(ctrl + 4, &cent);
        }
        float m[16] = {0};
        if (cent) {
            uint32_t mp = 0; RdU32(cent + 80, &mp);
            for (int i = 0; i < 12; ++i) RdF32(cent + 16 + 4 * i, &m[i]);     // unaffected by +80 here
            f[0] = m[4]; f[1] = m[5]; f[2] = m[6];
            Log("[cc] slot109 direction detail: ctrl=%08x stick=(%.2f %.2f %.2f) mag=%.2f | ent=%08x "
                "(ctrl+4, player ent %08x) +80=%08x fwd=(%.2f %.2f %.2f) side=(%.2f %.2f %.2f)", ctrl,
                v[0], v[1], v[2], mag, cent, ent, mp, f[0], f[1], f[2], m[8], m[9], m[10]);
        }
        return GateNo("slot109: direction %u (console needs 0)", dir);
    }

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
static bool StartChargeMove(uint32_t instigatorEnt) {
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
    if (!BindAndValidate(instigatorEnt)) {
        memset(&s, 0, sizeof(s));
        g_chargeInstigatorEnt = 0;                          // [D3] the charge never started
        return false;
    }
    { float t[4];                                         // for the teleport detector
      if (EntityPos(s.attackerEnt, t)) memcpy(g_bindPosAtt, t, 12);
      if (EntityPos(s.defenderEnt, t)) memcpy(g_bindPosDef, t, 12); }
    LayerWatchArm(s.attackerEnt, s.defenderEnt);            // SETLAYER probe window opens at the bind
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
    g_movePendingT = SafetyMs();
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
static const uint32_t ADDR_DUEL_RESUME_ENTER = EXE(0x007CEDF0);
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
    RemovePlayProbe();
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
// =============================================================================================
// [D7] The enemy's charge decision -- X360 sub_82739E20's charge branch, run inside PC sub_81E7C0.
// =============================================================================================
static const uintptr_t ADDR_AI_APPROACH_JA  = EXE(0x0081E8B3);   // `ja loc_81EAAE` (0F 87 rel32)
static const uintptr_t ADDR_AI_APPROACH_RET = EXE(0x0081EAAE);   // sub_81E7C0's `return 0`
static const uintptr_t ADDR_GOAL_START      = EXE(0x008143E0);   // X360 sub_8272ECF0 (goal start)
static const uintptr_t ADDR_SHARED_RNG      = EXE(0x00F3336C);   // X360 dword_82E33D70; state at +4
static const uintptr_t ADDR_GAME_CLOCK      = EXE(0x00F33320);   // qword, 30000/s, stops while paused
static const uint32_t  GOAL_ENTITY   = 20;                  // goal+20 (sub_81E7C0 / sub_82739E20)
static const uint32_t  FM_DIFFICULTY = 0x880;               // the rating, 0..4 (sub_7DBE10 `imul 88h`)
// GoDuelDataAddon: fixed[5] GoalDifficultySettingsAddon at +4, 52 bytes each (X360 ctor sub_82714250).
static const uint32_t  GDDA_ROWS = 4, GDSA_STRIDE = 52;
static const uint32_t  GDSA_MINDIST = 8, GDSA_DELAY = 12;                          // Val1, Val2
static const uint32_t  GDSA_P1 = 16, GDSA_P3 = 24, GDSA_P5 = 32, GDSA_P6 = 36;     // Val3/5/7/8
static uintptr_t g_aiApproachRet   = ADDR_AI_APPROACH_RET;
static uintptr_t g_goalStartResume = ADDR_GOAL_START + 6;

static uint32_t GameClock() { uint32_t v = 0; RdU32(ADDR_GAME_CLOCK, &v); return v; }

static AiChargeState* AiState(uint32_t goal, bool create) {
    AiChargeState* freeSlot = nullptr;
    for (auto& e : g_aiCharge) {
        if (e.goal == goal) return &e;
        if (!e.goal && !freeSlot) freeSlot = &e;
    }
    if (!create) return nullptr;
    if (!freeSlot) freeSlot = &g_aiCharge[0];               // eight live enemy goals never happens
    memset(freeSlot, 0, sizeof(*freeSlot));
    freeSlot->goal = goal;
    freeSlot->start = freeSlot->deadline = GameClock();     // idle, as sub_8272ECF0 leaves it
    return freeSlot;
}

// The difficulty row, or 0. Console: *(GoDuelData + 96) + 52 * fightMgr[3000].
static uint32_t AiChargeRow(uint32_t goal, uint32_t* addonOut) {
    if (addonOut) *addonOut = 0;
    uint32_t ent = 0;
    if (!RdU32(goal + GOAL_ENTITY, &ent) || !ent || !g_host->GetDuelDataAddon) return 0;
    const uint32_t addon = g_host->GetDuelDataAddon(ent);
    if (addonOut) *addonOut = addon;
    if (!addon) return 0;
    uint32_t diff = 0;
    const uint32_t mgr = FightManager();
    if (!mgr || !RdU32(mgr + FM_DIFFICULTY, &diff) || diff > 4) return 0;
    const uint32_t row = addon + GDDA_ROWS + GDSA_STRIDE * diff;
    return IsBadReadPtr(reinterpret_cast<void*>(row), GDSA_STRIDE) ? 0 : row;
}

// X360 sub_82742D28 case 70: event 72, "roll for the charge". `reason` is event+0x1C.
static void AiChargeEvent72(uint32_t goal, AiChargeState* st, uint32_t reason) {
    const uint32_t row = AiChargeRow(goal, nullptr);
    if (!row) return;                                       // console: if (!*(GoDuelData + 96)) break
    float p = 0.0f;                                         // flt_820008B8
    switch (reason) {
        case 0:  p = 1.0f; break;                           // flt_820008C8
        case 1:  RdF32(row + GDSA_P1, &p); break;
        case 3:  RdF32(row + GDSA_P3, &p); break;
        case 5:  RdF32(row + GDSA_P5, &p); break;
        case 6:  RdF32(row + GDSA_P6, &p); break;
        default: p = 0.0f; break;                           // reasons 2 and 4 never arm
    }
    uint32_t rng = 0, state = 0;
    if (!RdU32(ADDR_SHARED_RNG, &rng) || !rng || !RdU32(rng + 4, &state)) return;
    state = state * 0x19660Du + 0x3C6EF35Fu;                // the game's own LCG, inlined as console
    WrU32(rng + 4, state);
    const float r = static_cast<float>(state & 0x0FFFFFFFu) * 3.7252903e-09f;   // flt_8200D5F4, 2^-28
    ++st->rolls;
    if (r > p) return;                                      // `bgt def_82742DC4`
    float delay = 0.0f;
    RdF32(row + GDSA_DELAY, &delay);
    const uint32_t now = GameClock();
    st->start    = now;
    st->deadline = now + static_cast<uint32_t>(static_cast<int64_t>(30000.0f * delay));
    st->armed    = 1;
    Log("[cc] [D7] goal %08x: charge ARMED (event 72 reason %u, roll %.3f <= p %.3f after %u roll(s); "
        "re-arm delay %.2f s) -- sub_82742D28 case 70", goal, reason, r, p, st->rolls, delay);
    st->rolls = 0;
}

// Event 72 reason 6: the block. X360 sub_8270A648 (PC twin sub_7D33A0, "should the enemy block?") ends
//     if (FM+2864 == 1 || FM.pairDist^2 < GoDuelData+32 ^2) {
//         if (sub_826CE620(...)) { if (goal+20) send event 72, reason 6;  return 1; }
//     }
// PC's twin has the same branch without the event: `call sub_7CD3D0; test al,al; jnz 0x7D33C7` at
// 0x7D343E. The stub makes that call and, on a block with a live entity, rolls the charge with reason
// 6 (p = row Val8) before returning 1 exactly where PC does.
static const uintptr_t ADDR_BLOCK_CLOSE   = EXE(0x007D343E);   // call sub_7CD3D0 (9 bytes with test/jnz)
static const uintptr_t ADDR_SUB_7CD3D0    = EXE(0x007CD3D0);
static uintptr_t g_blockReturn1 = EXE(0x007D33C7);             // mov al,1; pop esi; retn
static uintptr_t g_blockNo      = EXE(0x007D3447);             // the original fall-through
static uintptr_t g_sub7CD3D0    = ADDR_SUB_7CD3D0;

extern "C" void __stdcall AiBlockReason6(uint32_t goal) {
    __try {
        uint32_t ent = 0;
        if (!goal || !RdU32(goal + 20, &ent) || !ent) return;   // console: if (*(a1 + 20)) send
        AiChargeEvent72(goal, AiState(goal, true), 6);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

__declspec(naked) void BlockCloseStub() {
    __asm {
        call [g_sub7CD3D0]          // displaced: thiscall(fightMgr in ecx, entity pushed), retn 4
        test al, al
        jz   no
        pushad
        push esi                    // the goal (sub_7D33A0's this)
        call AiBlockReason6
        popad
        jmp  [g_blockReturn1]
    no:
        jmp  [g_blockNo]
    }
}

static void InstallBlockReason6() {
    static const uint8_t want[9] = { 0xE8, 0x8D, 0x9F, 0xFF, 0xFF, 0x84, 0xC0, 0x75, 0x80 };
    static const uint8_t wantGog[9] = { 0xE8, 0x4D, 0xA0, 0xFF, 0xFF, 0x84, 0xC0, 0x75, 0x80 };
    uint8_t* a = reinterpret_cast<uint8_t*>(ADDR_BLOCK_CLOSE);
    if (memcmp(a, exe::Pick(want, wantGog), 9) != 0) {
        Log("[cc] [D7] sub_7D33A0 bytes not as expected -- event 72 reason 6 (block) not installed");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(a, 9, PAGE_EXECUTE_READWRITE, &old)) return;
    a[0] = 0xE9;
    *reinterpret_cast<int32_t*>(a + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&BlockCloseStub) - (ADDR_BLOCK_CLOSE + 5));
    a[5] = a[6] = a[7] = a[8] = 0x90;
    VirtualProtect(a, 9, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] [D7] event 72 reason 6 (the block, X360 sub_8270A648) installed at 0x7D343E");
}

// X360 sub_82746980's StartWithClash tail, at the front of its PC twin sub_82CD30 (the join).
static const uintptr_t ADDR_FM_JOIN = EXE(0x0082CD30);
static uintptr_t g_joinResume = ADDR_FM_JOIN + 10;
static volatile uint32_t g_swcPendingEnt = 0;               // the enemy that joined with StartWithClash
static uint64_t g_swcJoinMs = 0;                            // DIAG: when he joined (GetTickCount64)
enum : uint32_t { FM_JOIN_REC = 672 };                      // X360 FM+944

extern "C" void __stdcall AiJoinStartWithClash(uint32_t mgr) {
    __try {
        uint8_t* b = (g_host && g_host->size >= sizeof(ChargeClashHost)) ? g_host->fmDlcBytes : nullptr;
        if (!b || !b[3]) return;
        uint32_t ref = 0, ent = 0, fl = 0;
        if (RdU32(mgr + FM_JOIN_REC, &ref) && ref && RdU32(ref + 8, &fl) && (fl & 0x10000000u))
            RdU32(ref, &ent);
        if (!ent) return;                                   // console: no event, and the byte stays set
        b[3] = 0;
        g_swcPendingEnt = ent;
        g_swcJoinMs = GetTickCount64();
        Log("[cc] [D7] StartWithClash: enemy %08x joins -> event 72 reason 0 (charge armed on his first "
            "approach tick) -- X360 sub_82746980", ent);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

__declspec(naked) static void AiJoinStub() {
    __asm {
        pushad
        pushfd
        push ecx
        call AiJoinStartWithClash
        popfd
        popad
        push ebx                                // displaced: 53
        push esi                                // displaced: 56
        mov  esi, ecx                           // displaced: 8B F1
        mov  eax, [esi+7A4h]                    // displaced: 8B 86 A4 07 00 00
        jmp  dword ptr [g_joinResume]
    }
}

// Event 72 reason 0 is delivered at the approach-link call (chain call at 0x8244E2, PC sub_81E7C0 <-
// X360 sub_82739E20), the first point where the joined enemy's goal is in hand, every tick, before the
// gates. Console's case 70, reason 0, does two things (sub_82742D28):
//     goal+1264 timer = now .. now + 0 s, pause 0      -- the approach timer, expired at once
//     roll p = 1.0 -> armed (+1911), +1912 timer = now .. now + Delay
// The first was missing at first: PC's join starts the same timer (goal+0x4F0) at 3 s, and the charge
// branch sits behind it (SWC-PROBE 2026-10-01: branch reached 3000 ms after the join).
static const uintptr_t ADDR_APPROACH_CALL = EXE(0x008244E2);     // E8 D9 A2 FF FF  call sub_81E7C0
static uintptr_t g_approachFn = EXE(0x0081E7C0);
enum : uint32_t { GOAL_APPROACH_TIMER = 0x4F0 };            // X360 +1264: {start, end, pause} qwords
static const uintptr_t ADDR_TIMER_CLOCK = EXE(0x00F33318);       // the clock sub_402F30 compares with

extern "C" void __stdcall SwcDeliver(uint32_t goal) {
    const uint32_t pend = g_swcPendingEnt;
    if (!pend || !goal) return;
    __try {
        uint32_t ent = 0;
        if (!RdU32(goal + GOAL_ENTITY, &ent) || ent != pend) return;
        g_swcPendingEnt = 0;
        uint32_t lo = 0, hi = 0;
        RdU32(ADDR_TIMER_CLOCK, &lo); RdU32(ADDR_TIMER_CLOCK + 4, &hi);
        WrU32(goal + GOAL_APPROACH_TIMER,      lo); WrU32(goal + GOAL_APPROACH_TIMER + 4,  hi);   // start
        WrU32(goal + GOAL_APPROACH_TIMER + 8,  lo); WrU32(goal + GOAL_APPROACH_TIMER + 12, hi);   // end
        WrU32(goal + GOAL_APPROACH_TIMER + 16, 0);  WrU32(goal + GOAL_APPROACH_TIMER + 20, 0);    // pause
        AiChargeEvent72(goal, AiState(goal, true), 0);      // p = 1.0
        Log("[cc] [D7] StartWithClash delivered to goal %08x %llu ms after the join: approach timer "
            "expired + charge armed -- X360 sub_82742D28 case 70 reason 0", goal, GetTickCount64() - g_swcJoinMs);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

__declspec(naked) static void SwcDeliverStub() {
    __asm {
        pushad
        pushfd
        push ecx
        call SwcDeliver
        popfd
        popad
        jmp  dword ptr [g_approachFn]
    }
}

// X360 sub_82739E20's charge branch. Reached from PC sub_81E7C0 only on the path where console
// runs it: slot 188 false, the +1264 timer expired, sub_7C89E0(FM) true, and the pair out of the
// goal's engage range.
extern "C" void __stdcall AiChargeBranch(uint32_t goal) {
    if (!g_host || !g_enemyCharge || !goal) return;
    __try {
        uint32_t addon = 0;
        const uint32_t row = AiChargeRow(goal, &addon);
        if (!addon || !row) return;                         // console: if (!*(GoDuelData + 96)) end
        AiChargeState* st = AiState(goal, true);
        uint32_t ent = 0;
        RdU32(goal + GOAL_ENTITY, &ent);
        const uint32_t mgr = FightManager();
        float minDist = 0.0f, delay = 0.0f, d2 = 0.0f;
        RdF32(row + GDSA_MINDIST, &minDist);
        RdF32(row + GDSA_DELAY, &delay);
        const bool haveD2 = PairDistSq(&d2);

        const uint32_t rec = (mgr && ent) ? GetRecord(mgr, ent, 0) : 0;
        float floorDist = minDist;
        if (g_noInstantEnemyClash && rec) {                 // [D11]
            const float trig = TriggerClashDist(RecPack(rec));
            if (trig > floorDist) floorDist = trig;
        }
        bool mayCharge = false;
        if (st->armed && haveD2 && d2 > floorDist * floorDist) {
            g_gateWhy[0] = 0;
            mayCharge = rec && Slot109MayCharge(mgr, rec, ent);   // controller slot 109
        }
        const uint32_t now = GameClock();
        if (!mayCharge) {
            if (st->deadline == st->start) {                // the timer is idle: start it
                st->start    = now;
                st->deadline = now + static_cast<uint32_t>(static_cast<int64_t>(30000.0f * delay));
            } else if (static_cast<int32_t>(now - st->deadline) >= 0 && ent) {
                AiChargeEvent72(goal, st, 5);               // event 72, reason 5
            }
            return;
        }

        // The path check. Console aims at fightMgr+64 -- duellist A, the same entity PC sub_81E7C0's
        // own path check uses (sub_7CCEC0) -- and charges when the probe does NOT hit, or when the two
        // positions coincide.
        const uint32_t target = DuellistA();
        if (!target) return;
        alignas(16) static float selfPos[4], tgtPos[4], dir[4];
        alignas(16) static uint8_t pathBuf[512];
        memcpy(selfPos, EntityPosPtr(ent, selfPos), 16);
        memcpy(tgtPos,  EntityPosPtr(target, tgtPos), 16);
        for (int i = 0; i < 4; ++i) dir[i] = tgtPos[i] - selfPos[i];
        bool hit = false;
        if (!VecNearZero(dir, 0.0005f)) {
            uint32_t ent116 = 0;
            RdU32(ent + 116, &ent116);
            PathBufCtor(pathBuf);
            hit = PathHit(mgr, ent116, selfPos, dir, VecLength(dir), DuelRadius(target), pathBuf, 14);
            PathBufDtor(pathBuf);
        }
        if (hit) return;                                    // console: nothing, stays armed

        // One move object at a time here (see [D7]).
        uint32_t pending = 0, pendingType = 0, running = 0;
        if (mgr) {
            RdU32(mgr + FM_PENDING_MOVE, &pending);
            RdU32(mgr + FM_PENDING_TYPE, &pendingType);
            RdU32(mgr + FM_RUNNING_MOVE, &running);
        }
        if (g_moveObj || pending || pendingType || running) return;

        Log("[cc] [D7] goal %08x (enemy %08x): armed, dist %.2f > %s %.2f, slot 109 yes, path "
            "clear -> slot 110 -> StartMove(16) -- sub_82739E20", goal, ent, sqrtf(d2),
            floorDist > minDist ? "[D11] TriggerClashDistance" : "MinDist", floorDist);
        StartChargeMove(ent);                               // X360 slot 110, sub_826EC6B0
        st->start = st->deadline = now;                     // console resets the timer...
        st->armed = 0;                                      // ...and disarms, whatever StartMove did
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[cc] [D7] AiChargeBranch(goal %08x) FAULTED %08X", goal, GetExceptionCode());
    }
}

// Called by shapeshift.dll when the FINISH of a move that played the Hunter's rise begins (see its [D17]): every
// goal's charge state is disarmed and its timer is started now for the goal's row Delay, so the released Hunter
// first rolls one delay after FINISH began, not on the first tick after a timer that ran out while he was parked
// in the move.
extern "C" __declspec(dllexport) void __cdecl CcStartEnemyCharge() {
    const uint32_t now = GameClock();
    for (auto& e : g_aiCharge) {
        if (!e.goal) continue;
        float delay = 0.0f;
        if (const uint32_t row = AiChargeRow(e.goal, nullptr)) RdF32(row + GDSA_DELAY, &delay);
        e.armed = 0;
        e.rolls = 0;
        e.start = now;
        e.deadline = now + static_cast<uint32_t>(static_cast<int64_t>(30000.0f * delay));
    }
}

// X360 sub_8272ECF0 clears goal+1911 and the +1912 timer when the goal starts; PC sub_8143E0.
extern "C" void __stdcall AiGoalStart(uint32_t goal) {
    AiChargeState* st = AiState(goal, false);
    if (st) memset(st, 0, sizeof(*st));
}

__declspec(naked) static void AiApproachChargeStub() {
    __asm {
        pushad
        pushfd
        push esi                                // the goal, `this` throughout sub_81E7C0
        call AiChargeBranch
        popfd
        popad
        jmp  dword ptr [g_aiApproachRet]        // loc_81EAAE, console's `return 0` after the branch
    }
}

__declspec(naked) static void AiGoalStartStub() {
    __asm {
        pushad
        pushfd
        push ecx
        call AiGoalStart
        popfd
        popad
        push ebp                                // displaced: 55
        mov  ebp, esp                           // displaced: 8B EC
        and  esp, 0FFFFFFF0h                    // displaced: 83 E4 F0
        jmp  dword ptr [g_goalStartResume]
    }
}

// [D15] The charge timer restarts whenever the enemy acts in melee. Console's approach link sub_82739E20 and
// its pending-action helper sub_8270A498 write the goal's +1912/+1920/+1928 timer (start = end = now, pause
// 0 -- "idle") at three places: when the in-range branch hands the enemy an action (0x8273A588, 0x8273A5E4,
// both of which also set goal+1056) and when sub_8270A498 finishes the pending action (0x8270A5F4). PC's goal
// has no such timer (those writes were cut out with it), so the port's timer only ever restarted at the
// goal start and after a charge. During a long melee it therefore expired, and the first approach tick out
// of engage range after it rolled reason 5 at once; a successful roll armed the charge and the next tick
// charged -- the Ballroom Part 3 King charging the instant a combo ends. Console's timer is idle again at
// the end of every melee action, so the delay (row.Delay, 2.5 s) has to run out before the first roll.
//   PC sub_81E7C0 loc_81EA68  `mov byte ptr [esi+420h],1`  (X360 sub_82739E20 +1056 = 1, both paths)
//   PC sub_7EF960 0x7EFA49    `mov byte ptr [esi+5E8h],0`  (X360 sub_8270A498 tail)
extern "C" void __stdcall AiTimerReset(uint32_t goal) {
    if (!goal) return;
    AiChargeState* st = AiState(goal, true);
    st->start = st->deadline = GameClock();
}

static const uintptr_t ADDR_TIMER_RESET_A = EXE(0x0081EA6C);
static const uintptr_t ADDR_TIMER_RESET_B = EXE(0x007EFA49);
static uintptr_t g_timerResumeA = EXE(0x0081EA73);
static uintptr_t g_timerResumeB = EXE(0x007EFA50);

__declspec(naked) static void TimerResetStubA() {
    __asm {
        pushad
        pushfd
        push esi                                // the goal
        call AiTimerReset
        popfd
        popad
        mov  byte ptr [esi+420h], 1             // displaced: C6 86 20 04 00 00 01
        jmp  dword ptr [g_timerResumeA]
    }
}

__declspec(naked) static void TimerResetStubB() {
    __asm {
        pushad
        pushfd
        push esi
        call AiTimerReset
        popfd
        popad
        mov  byte ptr [esi+5E8h], 0             // displaced: C6 86 E8 05 00 00 00
        jmp  dword ptr [g_timerResumeB]
    }
}

// [D16] THE APPROACH-TIMER SETTER ALSO RESTARTS THE CHARGE TIMER.  Always on; cfg `cc_keep_no_approach_reset`.
//      X360 sub_826CB388(goal, seconds) is "give the approach timer (+1264) `seconds` unless it has more
//      left". Its body ends, inside the same `if`, with the charge fields PC's goal does not have:
//          +0x778 = +0x780 = now, +0x788 = 0, armed (+1911) = 0          (0x826CB420..0x826CB434)
//      The charge timer is left idle and the charge branch restarts it with row Delay on its next tick.
//      12 callers on X360, 12 on PC's twin sub_7CB560:
//          sub_826F1850 / sub_7E39B0      sub_8270A498 / sub_7EF960      sub_82719C18 / sub_8062B0
//          sub_8272ECF0 / sub_8143E0      sub_82742D28 x8 / sub_8290A0 x8 (goal events)
//      The goal events the King receives during a combo (hit reactions, Elika's hits, the combo end) all
//      go through it, so on console the charge timer is always fresh when the combo is over: the first
//      roll comes a full delay later and the Prince has the window to charge first. PC's sub_7CB560 only
//      moved the approach timer, which nothing in the charge check reads again after the first approach.
//      The hook runs the original as a normal call and, if it restarted the timer (start qword changed),
//      applies the console's tail.
static uintptr_t g_approachTrampoline = 0;           // displaced head of sub_7CB560 + jmp back

extern "C" void __stdcall AiApproachTimerSet(uint32_t goal, float /*seconds*/) {
    if (!goal) return;
    AiChargeState* st = AiState(goal, true);
    st->start = st->deadline = GameClock();                  // idle, as console leaves it
    st->armed = 0;
}

__declspec(naked) static void ApproachTimerHook() {
    __asm {
        // thiscall(ecx = goal, float seconds on the stack); the caller pops it (retn 4)
        push ecx
        mov  eax, [ecx+4F0h]
        mov  edx, [ecx+4F4h]
        push edx
        push eax
        push dword ptr [esp+16]                 // the float argument, again
        call dword ptr [g_approachTrampoline]   // original body; pops that copy
        pop  eax
        pop  edx
        pop  ecx
        cmp  eax, [ecx+4F0h]
        jne  restarted
        cmp  edx, [ecx+4F4h]
        je   done
    restarted:
        push dword ptr [esp+4]                  // seconds
        push ecx                                // goal
        call AiApproachTimerSet
    done:
        retn 4
    }
}

static void InstallApproachReset() {
    static const uint8_t head[6] = { 0x8B, 0x81, 0x00, 0x05, 0x00, 0x00 };      // mov eax,[ecx+500h]
    static const uint8_t next    = 0x56;                                         // push esi
    uint8_t* a = reinterpret_cast<uint8_t*>(EXE(0x007CB560));
    if (memcmp(a, head, 6) != 0 || a[6] != next) { Log("[cc] [D16] sub_7CB560 bytes not as expected -- not installed"); return; }
    uint8_t* tr = static_cast<uint8_t*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tr) return;
    memcpy(tr, head, 6);
    tr[6] = 0xE9;
    *reinterpret_cast<int32_t*>(tr + 7) = static_cast<int32_t>(EXE(0x007CB566) - (reinterpret_cast<uintptr_t>(tr) + 11));
    g_approachTrampoline = reinterpret_cast<uintptr_t>(tr);
    DWORD old = 0;
    if (!VirtualProtect(a, 6, PAGE_EXECUTE_READWRITE, &old)) return;
    a[0] = 0xE9;
    *reinterpret_cast<int32_t*>(a + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ApproachTimerHook) - (EXE(0x007CB560) + 5));
    a[5] = 0x90;
    VirtualProtect(a, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] [D16] approach-timer setter hooked (X360 sub_826CB388 / PC sub_7CB560): it now disarms and restarts the charge");
}

static void InstallTimerReset(uintptr_t at, const uint8_t (&want)[7], void* stub, const char* what) {
    uint8_t* a = reinterpret_cast<uint8_t*>(at);
    if (memcmp(a, want, 7) != 0) { Log("[cc] [D15] %s bytes not as expected -- timer reset NOT installed", what); return; }
    DWORD old = 0;
    if (!VirtualProtect(a, 7, PAGE_EXECUTE_READWRITE, &old)) return;
    a[0] = 0xE9;
    *reinterpret_cast<int32_t*>(a + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(stub) - (at + 5));
    a[5] = a[6] = 0x90;
    VirtualProtect(a, 7, old, &old);
    Log("[cc] [D15] charge-timer reset installed at %08x (%s)", static_cast<unsigned>(at), what);
}

static void InstallAiChargeHooks() {
    // 0x81E8B3: 0F 87 <rel32 to 0x81EAAE>
    uint8_t* ja = reinterpret_cast<uint8_t*>(ADDR_AI_APPROACH_JA);
    const int32_t wantRel = static_cast<int32_t>(ADDR_AI_APPROACH_RET - (ADDR_AI_APPROACH_JA + 6));
    if (ja[0] != 0x0F || ja[1] != 0x87 || *reinterpret_cast<int32_t*>(ja + 2) != wantRel) {
        Log("[cc] [D7] sub_81E7C0 `ja` at %08x is not the expected bytes -- enemy charge NOT installed",
            ADDR_AI_APPROACH_JA);
        return;
    }
    static const uint8_t kGoalStart[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };
    uint8_t* gs = reinterpret_cast<uint8_t*>(ADDR_GOAL_START);
    if (memcmp(gs, kGoalStart, 6) != 0) {
        Log("[cc] [D7] sub_8143E0 prologue is not the expected bytes -- enemy charge NOT installed");
        return;
    }
    DWORD old = 0;
    if (VirtualProtect(gs, 6, PAGE_EXECUTE_READWRITE, &old)) {
        gs[0] = 0xE9;
        *reinterpret_cast<int32_t*>(gs + 1) =
            static_cast<int32_t>(reinterpret_cast<uintptr_t>(&AiGoalStartStub) - (ADDR_GOAL_START + 5));
        gs[5] = 0x90;
        VirtualProtect(gs, 6, old, &old);
    }
    if (VirtualProtect(ja, 6, PAGE_EXECUTE_READWRITE, &old)) {
        *reinterpret_cast<int32_t*>(ja + 2) = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(&AiApproachChargeStub) - (ADDR_AI_APPROACH_JA + 6));
        VirtualProtect(ja, 6, old, &old);
    }
    static const uint8_t kJoin[10] = { 0x53, 0x56, 0x8B, 0xF1, 0x8B, 0x86, 0xA4, 0x07, 0x00, 0x00 };
    uint8_t* jn = reinterpret_cast<uint8_t*>(ADDR_FM_JOIN);
    if (memcmp(jn, kJoin, 10) != 0) {
        Log("[cc] [D7] sub_82CD30 prologue is not the expected bytes -- StartWithClash charge NOT installed");
    } else if (VirtualProtect(jn, 10, PAGE_EXECUTE_READWRITE, &old)) {
        jn[0] = 0xE9;
        *reinterpret_cast<int32_t*>(jn + 1) =
            static_cast<int32_t>(reinterpret_cast<uintptr_t>(&AiJoinStub) - (ADDR_FM_JOIN + 5));
        memset(jn + 5, 0x90, 5);
        VirtualProtect(jn, 10, old, &old);
        Log("[cc] [D7] StartWithClash join hook installed at sub_82CD30 (X360 sub_82746980)");
    }
    static const uint8_t kApproach[5] = { 0xE8, 0xD9, 0xA2, 0xFF, 0xFF };
    uint8_t* ap = reinterpret_cast<uint8_t*>(ADDR_APPROACH_CALL);
    if (memcmp(ap, kApproach, 5) == 0 && VirtualProtect(ap, 5, PAGE_EXECUTE_READWRITE, &old)) {
        *reinterpret_cast<int32_t*>(ap + 1) =
            static_cast<int32_t>(reinterpret_cast<uintptr_t>(&SwcDeliverStub) - (ADDR_APPROACH_CALL + 5));
        VirtualProtect(ap, 5, old, &old);
        Log("[cc] [D7] StartWithClash delivery on the approach-link call at %08x", ADDR_APPROACH_CALL);
    }
    if (!(g_host && g_host->CfgHas && g_host->CfgHas("cc_keep_no_approach_reset"))) InstallApproachReset();
    if (!g_keepNoTimerReset) {
        static const uint8_t wantA[7] = { 0xC6, 0x86, 0x20, 0x04, 0x00, 0x00, 0x01 };
        static const uint8_t wantB[7] = { 0xC6, 0x86, 0xE8, 0x05, 0x00, 0x00, 0x00 };
        InstallTimerReset(ADDR_TIMER_RESET_A, wantA, reinterpret_cast<void*>(&TimerResetStubA), "sub_81E7C0 goal+1056 = 1");
        InstallTimerReset(ADDR_TIMER_RESET_B, wantB, reinterpret_cast<void*>(&TimerResetStubB), "sub_7EF960 tail");
    }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] [D7] enemy charge installed: sub_81E7C0 `ja` %08x -> charge branch, sub_8143E0 -> reset "
        "(X360 sub_82739E20 / sub_8272ECF0)", ADDR_AI_APPROACH_JA);
}

// [D8] DuelEvent 59: console's spacing lookup and solver (see the Deviations block).
static const uintptr_t ADDR_C59_EXTRA_CALL = EXE(0x00733EFF);   // sub_733CF0 case 59: call sub_7DEF80
static const uintptr_t ADDR_C59_SLOT_LOAD  = EXE(0x00733F10);   // mov edx, [edx+1FCh]  (8B 92 FC 01 00 00)
static const uintptr_t ADDR_CA_SPACING     = EXE(0x007DEF80);   // __thiscall(fightMgr) -> st0 (X360 sub_826EB7E8)
static const uintptr_t ADDR_PC_SOLVER      = EXE(0x007E08F0);   // vt[0x1FC], __thiscall(this, out, clr, flag), retn 0Ch
static const uintptr_t ADDR_SLOT_PROBE     = EXE(0x007D7D00);   // __thiscall(this-104, st, a3, f, idx, range), retn 14h
static const uintptr_t ADDR_ENT_RADIUS     = EXE(0x007D54D0);   // __thiscall(fightMgr, ent) -> st0 (X360 sub_826DB8D8)
static const uintptr_t ADDR_ENT_MATRIX     = EXE(0x0097A110);   // __thiscall(ent[+0x50]) -> matrix
static const uintptr_t ADDR_CA_DESC        = EXE(0x00E8264C);   // -> the ComplexAttack class descriptor
static float g_c59Extra = 0.0f;
static bool  g_c59Flag  = false;
static bool  g_noClashRoom = false;   // cfg cc_no_clash_room: clash flag forced clear (A/B test)

// X360 sub_826EB7E8(fightMgr, &flag): the extra spacing for the current complex attack's type, and
// flag = (type == 6). PC's sub_7DEF80 is the same lookup without the flag, so the flag is read here off
// the same object sub_7DEF80 resolves (fightMgr+0x4F0 -> vt[5] -> IsA ComplexAttack -> +0x70 type).
static int CurrentCaType(uint32_t fm) {
    __try {
        uint32_t ref = 0, vt = 0, fn = 0, desc = 0, want = 0;
        if (!RdU32(fm + 0x4F0, &ref) || !ref || !RdU32(ref, &vt) || !RdU32(vt + 20, &fn)) return -1;
        const uint32_t obj = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(fn)(ref);
        if (!obj || !RdU32(obj, &vt) || !RdU32(vt + 20, &fn)) return -1;
        desc = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(fn)(obj);
        if (!desc || !RdU32(ADDR_CA_DESC, &want) || !want) return -1;
        const uint16_t lo = *reinterpret_cast<uint16_t*>(desc + 100), hi = *reinterpret_cast<uint16_t*>(desc + 102);
        if (lo < *reinterpret_cast<uint16_t*>(want + 100) || hi > *reinterpret_cast<uint16_t*>(want + 102)) return -1;
        uint32_t type = 0;
        return RdU32(obj + 0x70, &type) ? static_cast<int>(type) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

// Replaces `call sub_7DEF80` in case 59. Console passes the extra as its own argument (f2) and the
// clearance as 1.25*radius alone (f1), so this stashes the extra and the flag and returns 0 for the fadd.
static float __fastcall Case59Spacing(uint32_t fm, uint32_t /*edx*/) {
    g_c59Extra = reinterpret_cast<float (__thiscall*)(uint32_t)>(ADDR_CA_SPACING)(fm);
    g_c59Flag  = !g_noClashRoom && CurrentCaType(fm) == 6;
    return 0.0f;
}

// [D8b] The slot's ORIGINAL hit, which console keeps and PC overwrites.
//      Console's positioning slot is 96 bytes: after a ledge (kind 1) or wall (kind 2) hit, the cast
//      (X360 sub_8273BB28) copies the hit's point/normal into +64/+80, then sub_82733C10 scans up to 5
//      units along that ledge/wall from it and, if it finds something, REWRITES +16/+32 with that and
//      sets +52. Console's probe (sub_826DF640) copies all of it, and its solver (sub_826EDED8) measures
//      against +64/+80 -- the original hit -- whenever +52 is set. PC's slot is 64 bytes: its cast
//      (sub_821D00) runs the same scan (sub_818420) straight over +16/+32 and keeps no original, and its
//      solver always uses +16. So a clash next to a ledge was measured against a point scanned along
//      the ledge (log: 32.92,-154.74, 3.9 units ahead) and the Prince was pushed back 4 units, which
//      console never does. The two calls to sub_818420 in sub_821D00 now go through a recorder that
//      remembers {rewritten point -> original point, normal}, and Case59Solve puts the original back
//      when +52 is set, as console's solver does.
static const uintptr_t ADDR_EDGE_SCAN = EXE(0x00818420);        // __thiscall(ecx, a1..a8), retn 20h
static const uintptr_t ADDR_EDGE_SCAN_CALL1 = EXE(0x00821F23);  // sub_821D00, kind-1 branch
static const uintptr_t ADDR_EDGE_SCAN_CALL2 = EXE(0x00821FD9);  // sub_821D00, kind-2 branch
struct EdgeOrig { float now[4], pos[4], nrm[4]; };
static EdgeOrig g_edgeOrig[128];
static volatile LONG g_edgeOrigN = 0;

static char __fastcall EdgeScanRecorder(uint32_t self, uint32_t /*edx*/, int a1, int a2, int a3, int a4,
                                        float a5, int a6, int a7, int a8) {
    float op[4] = {0,0,0,0}, on[4] = {0,0,0,0};
    __try { memcpy(op, reinterpret_cast<void*>(a6), 16); memcpy(on, reinterpret_cast<void*>(a7), 16); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    typedef char (__thiscall* ScanFn)(uint32_t, int, int, int, int, float, int, int, int);
    const char r = reinterpret_cast<ScanFn>(ADDR_EDGE_SCAN)(self, a1, a2, a3, a4, a5, a6, a7, a8);
    if (r) {
        EdgeOrig& e = g_edgeOrig[static_cast<unsigned>(InterlockedIncrement(&g_edgeOrigN)) & 127];
        __try { memcpy(e.now, reinterpret_cast<void*>(a6), 16); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        memcpy(e.pos, op, 16); memcpy(e.nrm, on, 16);
    }
    return r;
}

// Console's choice for a probed slot: +52 set -> the original hit (+64/+80), else +16/+32.
static bool EdgeOriginal(const uint8_t* st, const float** hit, const float** nrm) {
    if (!st[52]) return false;
    const float* now = reinterpret_cast<const float*>(st + 16);
    for (int i = 0; i < 128; ++i) {
        const EdgeOrig& e = g_edgeOrig[i];
        if (memcmp(e.now, now, 16) == 0) { *hit = e.pos; *nrm = e.nrm; return true; }
    }
    return false;
}

static void InstallEdgeScanRecorder() {
    const uintptr_t sites[2] = { ADDR_EDGE_SCAN_CALL1, ADDR_EDGE_SCAN_CALL2 };
    for (uintptr_t at : sites) {
        uint8_t* p = reinterpret_cast<uint8_t*>(at);
        if (p[0] != 0xE8 || *reinterpret_cast<int32_t*>(p + 1) != static_cast<int32_t>(ADDR_EDGE_SCAN - (at + 5))) {
            Log("[cc] [D8b] %08x is not `call sub_818420` -- recorder not installed", at);
            return;
        }
    }
    for (uintptr_t at : sites) {
        uint8_t* p = reinterpret_cast<uint8_t*>(at);
        DWORD old = 0;
        if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) continue;
        *reinterpret_cast<int32_t*>(p + 1) =
            static_cast<int32_t>(reinterpret_cast<uintptr_t>(&EdgeScanRecorder) - (at + 5));
        VirtualProtect(p, 5, old, &old);
    }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] [D8b] sub_821D00's two sub_818420 calls record the slot's original hit (console +64/+80)");
}

static inline float Dot4(const float* a, const float* b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2] + a[3]*b[3]; }
static inline float Len4(const float* a) { return sqrtf(Dot4(a, a)); }

// X360 sub_826EDED8 (vtable +0x220), called from case 0x3B as solver(&p, 1.25*radius, extra, flag).
//   radius = FM->Radius(ent); clr = max(a3, radius); probes = flag ? 0..7 : 2..6
//   per probe i:  slot hit within clr        -> pen = clr - |n.accum| - |n.(pos-hit)|, accum += pen*n
//                 i == 0 and a3+extra > radius, slot 0 hit within a3+extra
//                                            -> dir = normalize(pos-hit)
//                                               pen = (a3+extra) - |(pos-hit).accum| - |pos-hit|
//                                               accum += pen*dir
//   moved -> out = pos + accum
// The first test is PC's sub_7E08F0 line for line. The second, and the flag, are what PC dropped: with
// them, a clash (type 6) keeps the Prince a3+extra clear of whatever slot 0 -- straight ahead, the way
// the complex attack travels -- hits, so the pair lands where its animation has room.
static char __fastcall Case59Solve(uint32_t self, uint32_t /*edx*/, float* out, float a3, int /*pcFlag*/) {
    typedef char (__thiscall* ProbeFn)(uint32_t, void*, uint32_t, float, int, float);
    const ProbeFn probe = reinterpret_cast<ProbeFn>(ADDR_SLOT_PROBE);
    const float extra = g_c59Extra;
    const bool  flag  = g_c59Flag;
    g_c59Extra = 0.0f; g_c59Flag = false;

    uint32_t vt = 0, fn = 0;
    if (!RdU32(self, &vt) || !RdU32(vt + 0x1FC, &fn)) return 0;
    if (fn != ADDR_PC_SOLVER)                               // not the solver this replicates: PC's call, as before
        return reinterpret_cast<char (__thiscall*)(uint32_t, float*, float, int)>(fn)(self, out, a3, 0);

    uint32_t ent = 0, fm = 0, hold = 0, slotArg = 0;
    RdU32(self + 4, &ent); RdU32(EXE(0x00F38130), &fm); RdU32(self + 20, &slotArg);
    if (!ent || !fm) return 0;
    const float radius = reinterpret_cast<float (__thiscall*)(uint32_t, uint32_t)>(ADDR_ENT_RADIUS)(fm, ent);
    const float clr = a3 < radius ? radius : a3;
    RdU32(ent + 0x50, &hold);
    const uint32_t m = hold ? reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(ADDR_ENT_MATRIX)(hold) : ent + 16;
    float pos[4];
    memcpy(pos, reinterpret_cast<const void*>(m + 0x30), 16);
    pos[3] = 0.0f;                                          // xmmword_D2FFB0 = {0,0,0,~0}: w cleared

    float accum[4] = {0, 0, 0, 0};
    bool moved = false;
    const float ext = a3 + extra;
    const unsigned first = flag ? 0u : 2u, end = flag ? 8u : 7u;
    __declspec(align(16)) uint8_t st[128];
    for (unsigned i = first; i < end; ++i) {
        memset(st, 0, sizeof st);
        if (probe(self - 104, st, slotArg, 0.0f, static_cast<int>(i), clr - radius)) {
            const float* hit = reinterpret_cast<const float*>(st + 16);
            const float* n   = reinterpret_cast<const float*>(st + 32);
            EdgeOriginal(st, &hit, &n);
            const float rel[4] = { pos[0]-hit[0], pos[1]-hit[1], pos[2]-hit[2], pos[3]-hit[3] };
            const float a = Dot4(n, accum), d = Dot4(n, rel);
            const float an[4] = { n[0]*a, n[1]*a, n[2]*a, n[3]*a }, dn[4] = { n[0]*d, n[1]*d, n[2]*d, n[3]*d };
            const float pen = clr - Len4(an) - Len4(dn);
            if (pen > 0.0005f) { for (int k = 0; k < 4; ++k) accum[k] += n[k] * pen; moved = true; }
        }
        if (ext > radius && i == 0) {
            memset(st, 0, sizeof st);
            if (probe(self - 104, st, slotArg, 0.0f, 0, ext - radius)) {
                const float* hit = reinterpret_cast<const float*>(st + 16);
                const float* unusedN = nullptr;
                const bool orig = EdgeOriginal(st, &hit, &unusedN);
                const float rel[4] = { pos[0]-hit[0], pos[1]-hit[1], pos[2]-hit[2], pos[3]-hit[3] };
                const float l2 = Dot4(rel, rel);
                if (l2 > 0.0f) {
                    const float inv = 1.0f / sqrtf(l2);
                    const float dir[4] = { rel[0]*inv, rel[1]*inv, rel[2]*inv, rel[3]*inv };
                    const float p = Dot4(rel, accum);
                    const float dp[4] = { dir[0]*p, dir[1]*p, dir[2]*p, dir[3]*p };
                    const float pen = ext - Len4(dp) - sqrtf(l2);
                    if (pen > 0.0005f) { for (int k = 0; k < 4; ++k) accum[k] += dir[k] * pen; moved = true; }
                    Log("[cc] [D8] case 59 clash probe: slot0 %s hit (%.2f %.2f %.2f) at %.2f, need %.2f "
                        "(1.25r %.2f + extra %.2f) -> push %.2f", orig ? "ORIGINAL" : st[52] ? "rewritten(no record)" : "",
                        hit[0], hit[1], hit[2], sqrtf(l2), ext, a3, extra, pen > 0.0005f ? pen : 0.0f);
                }
            }
        }
    }
    if (flag)
        Log("[cc] [D8] case 59 (clash): ent %08x at (%.2f %.2f) radius %.2f 1.25r %.2f extra %.2f probes 0..7 -> %s "
            "(%.2f %.2f)", ent, pos[0], pos[1], radius, a3, extra, moved ? "MOVED" : "stays",
            pos[0] + accum[0], pos[1] + accum[1]);
    if (moved) for (int k = 0; k < 4; ++k) out[k] = pos[k] + accum[k];
    return moved ? 1 : 0;
}

static void InstallCase59Clearance() {
    uint8_t* c = reinterpret_cast<uint8_t*>(ADDR_C59_EXTRA_CALL);
    uint8_t* s = reinterpret_cast<uint8_t*>(ADDR_C59_SLOT_LOAD);
    const int32_t rel = static_cast<int32_t>(ADDR_CA_SPACING - (ADDR_C59_EXTRA_CALL + 5));
    static const uint8_t kLoad[6] = { 0x8B, 0x92, 0xFC, 0x01, 0x00, 0x00 };
    if (c[0] != 0xE8 || *reinterpret_cast<int32_t*>(c + 1) != rel || memcmp(s, kLoad, 6) != 0) {
        Log("[cc] [D8] case 59 bytes at %08x/%08x not as expected -- not patched", ADDR_C59_EXTRA_CALL, ADDR_C59_SLOT_LOAD);
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(c, 0x20, PAGE_EXECUTE_READWRITE, &old)) return;
    *reinterpret_cast<int32_t*>(c + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Case59Spacing) - (ADDR_C59_EXTRA_CALL + 5));
    s[0] = 0xBA;                                            // mov edx, Case59Solve
    *reinterpret_cast<uint32_t*>(s + 1) = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&Case59Solve));
    s[5] = 0x90;
    VirtualProtect(c, 0x20, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] [D8] DuelEvent 59 -> X360 sub_8277C3F0 case 0x3B: sub_826EB7E8 (extra + clash flag) and "
        "sub_826EDED8's solver replace sub_7DEF80-folded-in and sub_7E08F0");
}

// [D9] Complex-attack enter: SetLayerTime(0) between the play and the snap (see the Deviations block).
static const uintptr_t ADDR_CA_ENTER_PLAY = EXE(0x00802965);    // sub_8028C0: call sub_7FCE90
static const uintptr_t ADDR_PLAY_ACTION   = EXE(0x007FCE90);    // __thiscall(rec, action, 0, 0), retn 0Ch
static const uintptr_t ADDR_ACTION_PLAYER = EXE(0x00A11BE0);    // __thiscall(holder) -> player (X360 sub_82261588)
static const uintptr_t ADDR_SET_LAYER_T   = EXE(0x00A57C40);    // __thiscall(player, float t, layer, a4, a5), retn 10h

extern "C" void __stdcall CaEnterSetLayerTime(uint32_t rec) {
    __try {
        uint32_t holder = 0, vt = 0, fn = 0;
        if (!RdU32(rec + 72, &holder) || !holder || !RdU32(holder, &vt) || !RdU32(vt + 100, &fn) || !fn) return;
        const uint32_t obj = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(fn)(holder);  // slot 25
        if (!obj) return;
        const uint32_t player = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(ADDR_ACTION_PLAYER)(obj);
        if (!player) return;
        reinterpret_cast<void (__thiscall*)(uint32_t, float, int, int, int)>(ADDR_SET_LAYER_T)(
            player, 0.0f, 0, 1, 1);                    // X360: sub_822BB5E8(player, 0, 1, 1, 0.0)
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// Entry: ecx = record, [esp] = return, [esp+4..12] = the three play arguments.
__declspec(naked) static void CaEnterPlayStub() {
    __asm {
        push ecx                    // keep the record
        push dword ptr [esp+16]     // a2
        push dword ptr [esp+16]     // a1
        push dword ptr [esp+16]     // a0
        mov  eax, ADDR_PLAY_ACTION
        call eax                    // sub_7FCE90, ecx still the record; pops 12
        call CaEnterSetLayerTime    // the saved record is its stdcall argument; pops 4
        ret  12
    }
}

static void InstallCaEnterSetLayerTime() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_CA_ENTER_PLAY);
    const int32_t rel = static_cast<int32_t>(ADDR_PLAY_ACTION - (ADDR_CA_ENTER_PLAY + 5));
    if (p[0] != 0xE8 || *reinterpret_cast<int32_t*>(p + 1) != rel) {
        Log("[cc] [D9] %08x is not `call sub_7FCE90` -- not patched", ADDR_CA_ENTER_PLAY);
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    *reinterpret_cast<int32_t*>(p + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&CaEnterPlayStub) - (ADDR_CA_ENTER_PLAY + 5));
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] [D9] complex-attack enter restarts the new action at t=0 before the snap, as X360 "
        "sub_82720520 (sub_8028C0 play -> + sub_A57C40(player, 0.0, 0, 1, 1))");
}

// [D12] sub_7EA8A0: console's `|| duel+828 == 0` (see the Deviations block).
static const uintptr_t ADDR_MODESET_BR   = EXE(0x007EA933);      // 8B C7 83 E8 01  mov eax,edi / sub eax,1
static const uintptr_t ADDR_MODESET_NP   = EXE(0x007EAA03);      // the non-player branch
static const uintptr_t ADDR_MODESET_BACK = EXE(0x007EA938);      // jz loc_7EA9DF (flags from the sub)
static uintptr_t g_modeSetNP = ADDR_MODESET_NP, g_modeSetBack = ADDR_MODESET_BACK;

__declspec(naked) static void ModeSetNullStub() {
    __asm {
        cmp  dword ptr [esi+2D4h], 0     // duel+828, the ComplexAttackResponse (esi = duel+104)
        jne  have
        jmp  dword ptr [g_modeSetNP]
    have:
        mov  eax, edi                    // displaced: 8B C7
        sub  eax, 1                      // displaced: 83 E8 01
        jmp  dword ptr [g_modeSetBack]
    }
}

static void InstallModeSetNullCheck() {
    static const uint8_t kHead[5] = { 0x8B, 0xC7, 0x83, 0xE8, 0x01 };
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_MODESET_BR);
    if (memcmp(p, kHead, 5) != 0) { Log("[cc] [D12] unexpected bytes at %08x -- not patched", ADDR_MODESET_BR); return; }
    DWORD old = 0;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    p[0] = 0xE9;
    *reinterpret_cast<int32_t*>(p + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ModeSetNullStub) - (ADDR_MODESET_BR + 5));
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[cc] [D12] sub_7EA8A0: null ComplexAttackResponse takes the non-player branch, as X360 sub_827071C8");
}

extern "C" __declspec(dllexport) bool ChargeClashInit(const ChargeClashHost* host) {
    if (!host || host->abiVersion != CHARGECLASH_ABI_VERSION ||
        host->size < sizeof(ChargeClashHost)) {
        return false;
    }
    g_host = host;
    memset(&s, 0, sizeof(s));
    Log("[cc] chargeclash.dll init (ABI %u). ComplexCharge registered as fight-manager move 16 -- "
        "X360 port, build 2026-09-13f", host->abiVersion);
    InstallDuelResumeHook();
    InstallPlayProbe();
    InstallSetPosProbe();
    InstallCorrSetupProbe();
    InstallSetLayerProbe();
    InstallCaResultHook();
    InstallResultExitHook();
    InstallResultGuardHook();
    InstallCamBroadcastProbe();
    InstallGoalEventProbe();
    if (host->CfgHas && host->CfgHas("cc_keep_late_clash_cut")) g_sameFrameCut = false;
    InstallCamSwitchProbe();
    if (host->CfgHas && host->CfgHas("cc_keep_pc_elika_join")) g_joinGate = false;
    InstallElikaJoinGate();
    if (!(host->CfgHas && host->CfgHas("cc_keep_pc_case59"))) InstallEdgeScanRecorder();
    InstallSetGraphProbe();
    InstallPopStateProbe();
    if (host->CfgHas && host->CfgHas("cc_no_clash_room")) {
        g_noClashRoom = true;
        Log("[cc] [D8] cc_no_clash_room: the clash's forward room check is OFF (probes 2..6, no extra) -- A/B test");
    }
    if (!(host->CfgHas && host->CfgHas("cc_keep_pc_case59"))) InstallCase59Clearance();
    InstallModeSetNullCheck();
    if (!(host->CfgHas && host->CfgHas("cc_keep_pc_ca_enter"))) InstallCaEnterSetLayerTime();
    g_enemyCharge = !(host->CfgHas && host->CfgHas("cc_no_enemy_charge"));
    g_noInstantEnemyClash = host->CfgHas && host->CfgHas("cc_no_instant_enemy_clash");
    g_keepNoTimerReset = host->CfgHas && host->CfgHas("cc_keep_no_timer_reset");
    if (g_noInstantEnemyClash) Log("[cc] [D11] cc_no_instant_enemy_clash: enemy charges start outside TriggerClashDistance");
    if (g_enemyCharge) { InstallAiChargeHooks(); InstallBlockReason6(); }
    else Log("[cc] [D7] enemy charge off (cfg cc_no_enemy_charge set)");
    return true;
}

extern "C" __declspec(dllexport) void ChargeClashTick(void) {
    if (!g_host) return;
    g_pressTaken = false;

    // The stun outlives the move: the charge ends at the clash and the defender stays stunned for
    // StunnedDurationSec afterwards, so this cannot live in Step() (which only runs while the fight
    // manager holds our move as RUNNING).
    StunArmedTick();
    StunTick();
    ClashTraceTick();

    if (g_moveObj) {
        const uint32_t mgr = FightManager();
        uint32_t pending = 0, running = 0;
        if (mgr) { RdU32(mgr + FM_PENDING_MOVE, &pending); RdU32(mgr + FM_RUNNING_MOVE, &running); }
        if (running == g_moveObj) {
            return;         // ticked from slot 6, inside the fight manager's update (see MoveSlot6_Done)
        } else if (pending == g_moveObj) {
            if (SafetyMs() - g_movePendingT > 5000) {                        // [D5]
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
    const bool pressed = TakePress();

    uint32_t prince = 0, enemy = 0;
    if (!g_host->GetDuellists(&prince, &enemy) || !prince) {
        if (pressed) {
            static uint64_t last = 0;
            if (GetTickCount64() - last > 2000) {
                last = GetTickCount64();
                Log("[cc] jump press seen but the host cannot name the local player yet");
            }
        }
        return;
    }

    if (pressed) {
        if (!ConsoleChargeGate(prince)) {                  // X360 sub_827C1968 / sub_826DDF20
            Trace("gate: no -- %s", g_gateWhy);
            Log("[cc] jump press: no charge -- %s (the game's own jump/vault proceeds)", g_gateWhy);
            return;
        }
        Trace("gate: PASSED -> StartMove(16)");
        Log("[cc] jump press -> sub_827C1968 gate passed -> slot 110 -> StartMove(16) "
            "(instigator=%08x, duellists=%08x/%08x)", prince, DuellistA(), DuellistB());
        StartChargeMove(prince);
        return;
    }
    // The enemy's charge is not decided here: see [D7], it runs inside the goal's own update.
}

extern "C" __declspec(dllexport) void ChargeClashShutdown(void) {
    RemoveDuelResumeHook();
    g_host = nullptr;
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_DETACH) ChargeClashShutdown();
    return TRUE;
}
