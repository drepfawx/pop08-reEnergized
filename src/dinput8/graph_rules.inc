static void ChargeDumpPacks() {
    static bool done = false;
    if (done || g_duelPackN == 0) return;
    done = true;
    for (int i = 0; i < g_duelPackN; ++i) {
        uint32_t pack = reinterpret_cast<uint32_t>(g_duelPacks[i]);
        uint32_t atkArr = 0, atkPacked = 0;
        ChargeReadU32(pack + CHARGE_BASE + CA_Attacks, &atkArr);
        ChargeReadU32(pack + CHARGE_BASE + CA_Attacks + 4, &atkPacked);
        Log("[charge] pack#%d %08x: InputTimerLimit=%.3f StunnedDuration=%.3f "
            "TriggerClashDist=%.3f MinSprintDist=%.3f MinSprintSlow=%.3f MinSprintTime=%.3f "
            "QuickStepDist=%.3f Attacks=%08x n=%u",
            i, pack,
            ChargeScalar(pack, CA_InputTimerLimit, -1.0f),
            ChargeScalar(pack, CA_StunnedDuration, -1.0f),
            ChargeScalar(pack, CA_TriggerClashDist, -1.0f),
            ChargeScalar(pack, CA_MinSprintDist, -1.0f),
            ChargeScalar(pack, CA_MinSprintSlow, -1.0f),
            ChargeScalar(pack, CA_MinSprintTime, -1.0f),
            ChargeScalar(pack, CA_QuickStepDist, -1.0f),
            atkArr, atkPacked & 0x3FFF);
        // resolve every transition's default action, so a bad offset shows at once
        static const uint32_t kAll[] = {
            CA_AttIntro, CA_AttIntro_Back, CA_AttIntro_Left, CA_AttIntro_Right,
            CA_AttIntro_Weak, CA_AttIntro_BackW, CA_AttIntro_LeftW, CA_AttIntro_RightW,
            CA_AttRTW_Left, CA_AttRTW_Right, CA_AttRTW_LeftW, CA_AttRTW_RightW,
            CA_DefIntro, CA_DefIntro_Weak, CA_DefRTW, CA_AttackerCharge, CA_DefWaitCharge
        };
        int ok = 0;
        for (int k = 0; k < static_cast<int>(_countof(kAll)); ++k) {
            uint32_t a = 0;
            if (ChargeReadU32(pack + CHARGE_BASE + kAll[k] + DA_DEFAULT, &a) && a) ++ok;
        }
        Log("[charge]   %d/%d transitions carry a default action", ok,
            static_cast<int>(_countof(kAll)));
        // Diagnostic: raw 36-byte DuelAction descriptors for three transitions
        static const uint32_t kProbe[3] = { CA_AttIntro, CA_AttackerCharge, CA_DefIntro };
        static const char* kProbeName[3] = { "AttackerIntroTransition", "AttackerCharge",
                                             "DefenderIntroTransition" };
        for (int q = 0; q < 3; ++q) {
            uint32_t fld = pack + CHARGE_BASE + kProbe[q];
            if (IsBadReadPtr(reinterpret_cast<void*>(fld), 36)) continue;
            uint32_t* w = reinterpret_cast<uint32_t*>(fld);
            Log("[charge]   %s field@%08x: %08x %08x %08x %08x %08x %08x %08x %08x %08x",
                kProbeName[q], fld, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8]);
            uint32_t v = w[2];                       // +8, the "default action"
            if (v && !IsBadReadPtr(reinterpret_cast<void*>(v), 16)) {
                uint32_t* r = reinterpret_cast<uint32_t*>(v);
                Log("[charge]     +8 -> %08x READABLE: [%08x %08x %08x %08x]%s%s",
                    v, r[0], r[1], r[2], r[3],
                    (r[0] >= 0x00C00000u && r[0] <= 0x00F50000u) ? "  <== looks like an OBJECT" : "",
                    (r[2] & 0x10000000u) ? "  <== ref RESOLVED bit set" : "");
            } else {
                Log("[charge]     +8 -> %08x NOT READABLE -- this is a UID/handle, not a pointer", v);
            }
        }
    }
}

// DLCGraphAddon::ApplyToTarget, ported from PS3 sub_A41DF0 (slot 13 of the parent DLCAddon):
//
//     graph = sub_A39480(this);                 // resolve the Ref at this+12
//     if (graph) {
//         arr = *(u32*)(this + 16);
//         end = arr + ((*(u32*)(this + 20) >> 16) & 0xFFFC);      // PS3 packing: byte length
//         for (p = arr; p != end; p += 4)
//             sub_A35C50(graph + 84, p, 0);     // push_back(*(u32*)p)
//     }
//
//  * sub_A39480 resolves this+12 as a Ref (ref[2] & 0x10000000, object at ref[0]); the object it
//    returns is the Graph itself.
//  * Graph (c8842ad8) is identical on both platforms (PS3 desc 0x148cc80, PC 0xEC1E00, 96 bytes):
//        +8  RulesLibraryBook  (embedded GraphRuleBook 4a77cefe)
//        +84 Variables         (DArray of e66a2c80)
//        +92 Enabled
//  * sub_A35C50 is a DArray push_back; written out here with PC packing (count = packed & 0x3FFF,
//    capacity = (packed >> 14) & 0x3FFF) and EngineAlloc, so the engine can free the buffer.
enum : uint32_t { GRAPH_VARIABLES = 84, DGA_GRAPHREF = 12, DGA_VARS = 16, DGA_VARSPACKED = 20 };

// The packed word keeps flags in bits 28-31 (e.g. 0x70018006 = count 6, capacity 6, flags 0x7).
// PS3's push_back preserves them (`v6[1] = v9 & 0x3FFFF | (count << 18)`); so do we.
static bool DlcGraphArrayAppend(uint32_t container, uint32_t value) {
    uint32_t arr = 0, packed = 0;
    if (!ChargeReadU32(container, &arr) || !ChargeReadU32(container + 4, &packed)) return false;
    const uint32_t flags = packed & 0xF0000000u;      // keep them, whatever they mean
    uint32_t count = packed & 0x3FFF;
    uint32_t cap   = (packed >> 14) & 0x3FFF;
    if (count > cap || count > 4096) {
        Log("[dlc] GraphAddon: refusing to append -- implausible DArray at %08x "
            "(ptr=%08x count=%u cap=%u)", container, arr, count, cap);
        return false;
    }
    if (count + 1 > cap) {
        uint32_t newCap = cap ? (cap + 4) : 4;
        if (newCap > 0x3FFF) return false;
        void* buf = EngineAlloc(newCap * 4);
        if (!buf) { Log("[dlc] GraphAddon: EngineAlloc(%u) failed", newCap * 4); return false; }
        memset(buf, 0, newCap * 4);
        if (arr && count) {
            if (IsBadReadPtr(reinterpret_cast<void*>(arr), count * 4)) return false;
            memcpy(buf, reinterpret_cast<void*>(arr), count * 4);
        }
        arr = reinterpret_cast<uint32_t>(buf);
        cap = newCap;
        *reinterpret_cast<uint32_t*>(container) = arr;
    }
    *reinterpret_cast<uint32_t*>(arr + 4 * count) = value;
    *reinterpret_cast<uint32_t*>(container + 4) = flags | (count + 1) | (cap << 14);
    return true;
}

// The five DLCGraphAddons (DataPC_DLCWorld.forge, typehash 68587bf5):
//
//   addon uid   name           Book uid  -> resolves to            Graph uid  vars
//   ab5d411f    (unnamed)      ab5d411b  -> "DLC_Audio_Book"       da22e3a4    3
//   c2da006f    Voices_Graph   c2da0070  -> (unnamed rule book)    0d4bc26a    2
//   d2b90002    (unnamed)      b3244018  -> (unnamed rule book)    6fab4001    0
//   e2fd8089    (unnamed)      e2fd808a  -> (unnamed rule book)    14a38039    0
//   e6128005    (unnamed)      e2de000f  -> "DLCAchievementBook"   20bbc006    0
//
// The Graphs are retail resources the DLC patches. b3244018 leads to Combat_DLC (b324401b), whose
// children include SprintAttack (e306a99a) and SprintAttack_Enemy (0168ee22).
//
// The Book half of ApplyToTarget: merge the addon's rules into the target Graph's embedded
// RulesLibraryBook (+8; its first dword is the embedded book's vptr 0xD8AA08).
//
// GraphRuleBook (4a77cefe, 76 bytes):
//     +0x20 RulesHandle    array of IGraphRule
//     +0x28 RulesFastLoad  array of IGraphRule
//     +0x30 PortalLoadUnitHandle          +0x34 LoadRulesOnDemand
// IGraphRule (9dac16cd, 32 bytes, parent ManagedObject):
//     +0x08 Conditions[]   +0x10 Executions[]   +0x18 DynamicGraph (Ref<Graph>)
//     +0x1C bitfield: Exclusive / DisableRuleOnExecute /
//           InvalidateConditionTestOnExecutionFailure / Enabled / RuntimeEnabled / Evaluated
// DLC rule classes add no fields: AudioRule (479e9608), FXRule (a70e1036), GenericRule (e2a0c8be).
// Bit index = descriptor offset word >> 21: Exclusive 0x1c, DisableRuleOnExecute 0x20001c,
// InvalidateConditionTestOnExecutionFailure 0x40001c, Enabled 0x60001c, RuntimeEnabled 0x80001c,
// Evaluated 0xe0001c -> bits 0,1,2,3,4,7.
enum : uint32_t {
    GRB_RULESHANDLE = 0x20, GRB_RULESFASTLOAD = 0x28, GRB_RULESEVAL = 0x38, GRAPH_BOOK = 8,
    RULE_BITS = 0x1C, RULE_BIT_ENABLED = 3, RULE_BIT_RUNTIME = 4
};
// DLC_FORCE_RULES: force RuntimeEnabled on every merged rule
static bool g_forceRuleRuntime = false;
// Books nest: Evaluate calls slot 12 on every element, which is Evaluate again on a book, and each
// nested book runs its own LoadRulesOnDemand when reached
static const uint32_t VT_GRAPHRULEBOOK = EXE(0x00D8AA08);

static void DlcGraphDumpBook(const char* what, uint32_t book) {
    if (!book || IsBadReadPtr(reinterpret_cast<void*>(book), 76)) {
        Log("[dlc]   %s: book %08x unreadable", what, book); return;
    }
    uint32_t vt = 0; ChargeReadU32(book, &vt);
    // a runtime book has three arrays: +32 RulesHandle, +40 RulesFastLoad and +56 (not in the schema);
    // Evaluate walks +32 and +56
    for (int a = 0; a < 3; ++a) {
        uint32_t off = (a == 0) ? GRB_RULESHANDLE : (a == 1) ? GRB_RULESFASTLOAD : GRB_RULESEVAL;
        uint32_t arr = 0, packed = 0;
        ChargeReadU32(book + off, &arr);
        ChargeReadU32(book + off + 4, &packed);
        uint32_t n = packed & 0x3FFF;
        Log("[dlc]   %s book=%08x vt=%08x  %s: ptr=%08x packed=%08x count=%u cap=%u",
            what, book, vt,
            (a == 0) ? "RulesHandle  " : (a == 1) ? "RulesFastLoad" : "EvalList(+56)",
            arr, packed, n, (packed >> 14) & 0x3FFF);
        for (uint32_t k = 0; k < n && k < 8; ++k) {
            uint32_t e = 0;
            if (!arr || !ChargeReadU32(arr + 4 * k, &e) || !e) break;
            // elements are handles; the rule is *handle
            uint32_t obj = 0, fl = 0, uid = 0, bits = 0;
            ChargeReadU32(e, &obj); ChargeReadU32(e + 8, &fl); ChargeReadU32(e + 12, &uid);
            if (obj) ChargeReadU32(obj + RULE_BITS, &bits);
            char lbl[64]; wsprintfA(lbl, "     %s[%u] obj", a ? "fast" : "rule", k);
            Log("[dlc]     %s[%u] handle=%08x obj=%08x flags=%08x uid=%08x  bits=%08x "
                "Enabled=%u RuntimeEnabled=%u Exclusive=%u",
                a ? "fast" : "rule", k, e, obj, fl, uid, bits,
                (bits >> RULE_BIT_ENABLED) & 1, (bits >> RULE_BIT_RUNTIME) & 1, bits & 1);
            if (obj) ChargeLogClass(lbl, obj);
        }
    }
}

// The rule evaluation chain (PC exe):
//
//     IGraphRule::Evaluate          sub_97B0D0    slot 12 on AudioRule/FXRule/GenericRule
//     GraphRuleBook::Evaluate       sub_9BA8F0    slot 12 on GraphRuleBook
//     IGraphRule::PrepareConditions sub_964190 -> condition slot 9,  per element
//     IGraphRule::TestConditions    sub_9641E0 -> condition slot 11, ANDed
//     IGraphRule::Execute           sub_970C00 -> execution slot 13, per element
//     slot 19                       sub_9032C0 = `return 1` on GenericRule and GraphRuleBook
//
// sub_97B0D0:
//     if (!(byte[0x1C] & 0x10) || !(byte[0x1C] & 8))     // RuntimeEnabled and Enabled
//         { byte[0x1C] &= ~0x20; byte[0x1D] = 0; return 0; }
//     PrepareConditions(this, ctx);
//     if (shutdown) { if (byte[0x1D]) OnExit(this); byte[0x1C] &= ~0x20; byte[0x1D]=0; return 0; }
//     ok = vtable[19](this, ctx) && TestConditions(this, ctx);
//     if (ok)  byte[0x1D] ? sub_964000(this) : sub_970C00(this);   // Continue vs Execute
//     else if (byte[0x1D]) sub_964110(this);                       // OnExit
//     byte[0x1C] |= 0x20;  byte[0x1D] = ok;
//
//  1. GraphRuleBook is an IGraphRule (descriptor 0xEC2280, parent 0x9DAC16CD); sub_9BA8F0 runs
//     sub_97B0D0 on the book first and walks its children only if that passes, so a book with
//     Enabled/RuntimeEnabled clear hides its whole subtree.
//  2. Only byte +0x1C is the bitfield; byte +0x1D is the "passed last time" edge flag.
//  3. A rule with no Conditions always passes (sub_9641E0 returns 1 on an empty array).
// sub_9BA8F0 walks +56 then +32, twice: non-Exclusive elements first, then Exclusive.
//
// The DLC's sprint prompt: DLC_Sprint_Rule (GenericRule e2fd809a) carries one TutorialExecution
// (502cb383) whose embedded TutorialMenuInfo (5af7c612, +88) holds DLC_TUT_SPRINT /
// DLC_TUT_SPRINT_EXIT. TutorialExecution::Execute (vtable 0xD680B0 slot 13 = sub_7C16F0):
//     h = sub_AB99D0(0xE1E14BD8);  if (!h) return;
//     handler = *(h + 116);       if (!handler) return;
//     sub_7BC370(handler, this + 88);          // TutorialMenuHandler::QueueTutorial
// sub_7BC370's gates (0x7BC3C1..0x7BC3F1):
//     arg_0 (the TutorialMenuInfo) non-null
//     handler+12 is a resolved Ref with a non-null object
//     *(BYTE*)(*(DWORD*)0x00F37F64 + 0x385) != 0        (901, "tutorials on")
//     a version/date comparison on sub_AB99D0(0xDD11B1BA)
// The probe reports each gate.

static const uintptr_t ADDR_RULE_EVALUATE = EXE(0x0097B0D0);   // 56 8B F1 8A 46 1C   6 displaced
static const uintptr_t ADDR_RULE_EXECUTE  = EXE(0x00970C00);   // 83 EC 0C 53 55      5 displaced
static const uintptr_t ADDR_TUT_QUEUE     = EXE(0x007BC370);   // 51 53 55 8B E9      5 displaced
static uintptr_t g_resumeRuleEval = ADDR_RULE_EVALUATE + 6;
static uintptr_t g_resumeRuleExec = ADDR_RULE_EXECUTE  + 5;
static uintptr_t g_resumeTutQueue = ADDR_TUT_QUEUE     + 5;


// Every object reachable from a merged DLC book goes into this open-addressed table, so the probes
// can test "ours?" in O(1) and stay silent otherwise.
struct RuleWatch {
    uint32_t obj, uid, vt, evals, execs;
    uint8_t  depth, isBook, logged, pad;
};
static RuleWatch      g_rw[4096];
static volatile LONG  g_rwCount       = 0;
static volatile LONG  g_ruleEvalTotal = 0;   // every rule in the game, not just ours
static volatile LONG  g_ruleExecTotal = 0;
static uint32_t       g_rwRoots[32];
static int            g_rwRootN  = 0;
static int            g_rwBudget = 0;
static uint32_t       g_sprintPromptRule = 0;    // DLC_Sprint_Rule, uid e2fd809a

static int RuleWatchSlot(uint32_t obj) {
    uint32_t h = (obj >> 4) * 2654435761u;
    for (uint32_t i = 0; i < 64; ++i) {
        int sl = static_cast<int>((h + i) & 4095u);
        if (g_rw[sl].obj == obj || g_rw[sl].obj == 0) return sl;
    }
    return -1;
}

static bool RuleWatchAdd(uint32_t obj, uint32_t uid, int depth) {
    if (!obj || IsBadReadPtr(reinterpret_cast<void*>(obj), 32)) return false;
    int sl = RuleWatchSlot(obj);
    if (sl < 0 || g_rw[sl].obj == obj) return false;
    uint32_t vt = 0;
    ChargeReadU32(obj, &vt);
    g_rw[sl].uid = uid; g_rw[sl].vt = vt;
    g_rw[sl].evals = 0; g_rw[sl].execs = 0;
    g_rw[sl].depth  = static_cast<uint8_t>(depth);
    g_rw[sl].isBook = (vt == VT_GRAPHRULEBOOK) ? 1 : 0;
    g_rw[sl].logged = 0;
    g_rw[sl].obj    = obj;                 // published last: the probes read obj first
    InterlockedIncrement(&g_rwCount);
    if (uid == 0xE2FD809Au && !g_sprintPromptRule) {
        g_sprintPromptRule = obj;
        Log("[rules] DLC_Sprint_Rule located: obj=%08x vt=%08x depth=%d -- its TutorialExecution "
            "is the sprint prompt (DLC_TUT_SPRINT)", obj, vt, depth);
    }
    return true;
}

// re-run on every diag beat (nested books stream in later); the budget stops cycles
static void RuleWatchWalk(uint32_t book, int depth) {
    if (--g_rwBudget < 0 || depth > 6) return;
    if (!book || IsBadReadPtr(reinterpret_cast<void*>(book), 76)) return;
    uint32_t vt = 0;
    if (!ChargeReadU32(book, &vt) || vt != VT_GRAPHRULEBOOK) return;
    for (int a = 0; a < 2; ++a) {
        uint32_t off = a ? GRB_RULESFASTLOAD : GRB_RULESHANDLE;
        uint32_t arr = 0, packed = 0;
        ChargeReadU32(book + off, &arr);
        ChargeReadU32(book + off + 4, &packed);
        uint32_t n = packed & 0x3FFF;
        if (!arr || n > 4096 || IsBadReadPtr(reinterpret_cast<void*>(arr), 4 * n)) continue;
        for (uint32_t k = 0; k < n; ++k) {
            uint32_t h = 0, obj = 0, uid = 0;
            if (!ChargeReadU32(arr + 4 * k, &h) || !h) continue;
            if (IsBadReadPtr(reinterpret_cast<void*>(h), 16)) continue;
            ChargeReadU32(h, &obj);
            ChargeReadU32(h + 12, &uid);
            if (!obj) continue;
            RuleWatchAdd(obj, uid, depth + 1);
            RuleWatchWalk(obj, depth + 1);
        }
    }
}

static uint8_t g_rwRootClash[32];   // root is a level-bundle clash book

static void RuleWatchAddRoot(uint32_t book, const char* what) {
    if (!book) return;
    for (int i = 0; i < g_rwRootN; ++i) if (g_rwRoots[i] == book) return;
    if (g_rwRootN >= 32) return;
    g_rwRootClash[g_rwRootN] = (strcmp(what, "clash book") == 0) ? 1 : 0;
    g_rwRoots[g_rwRootN++] = book;
    Log("[rules] watch root #%d: %s book=%08x", g_rwRootN - 1, what, book);
}

// The roots are also the clash books' merge destinations. The clash books live in level bundles,
// which a save load rebuilds; merging into a stale root closed a rule cycle (stack overflow in
// sub_9DE690). Clash roots are dropped at every DLC session start, all roots on a world change.
static void RuleWatchDropRoots(bool clashOnly) {
    int w = 0;
    for (int i = 0; i < g_rwRootN; ++i) {
        if (clashOnly && !g_rwRootClash[i]) {
            g_rwRoots[w] = g_rwRoots[i];
            g_rwRootClash[w] = g_rwRootClash[i];
            ++w;
        }
    }
    const int dropped = g_rwRootN - w;
    g_rwRootN = w;
    if (dropped)
        Log("[rules] dropped %d watch root(s) (%s)", dropped,
            clashOnly ? "clash books, new DLC session" : "world change");
}

// true when `target` is `from` or reachable from it through RulesHandle / RulesFastLoad; running out
// of budget counts as reachable
static bool RuleReaches(uint32_t from, uint32_t target, int depth, int* budget) {
    if (!from || !target) return false;
    if (from == target) return true;
    if (--*budget < 0) return true;
    if (depth > 12) return false;
    uint32_t vt = 0;
    if (IsBadReadPtr(reinterpret_cast<void*>(from), 76) || !ChargeReadU32(from, &vt) ||
        vt != VT_GRAPHRULEBOOK)
        return false;
    for (int a = 0; a < 2; ++a) {
        uint32_t off = a ? GRB_RULESFASTLOAD : GRB_RULESHANDLE;
        uint32_t arr = 0, packed = 0;
        ChargeReadU32(from + off, &arr);
        ChargeReadU32(from + off + 4, &packed);
        uint32_t n = packed & 0x3FFF;
        if (!arr || n > 4096 || IsBadReadPtr(reinterpret_cast<void*>(arr), 4 * n)) continue;
        for (uint32_t k = 0; k < n; ++k) {
            uint32_t h = 0, obj = 0;
            if (!ChargeReadU32(arr + 4 * k, &h) || !h || IsBadReadPtr(reinterpret_cast<void*>(h), 4)) continue;
            ChargeReadU32(h, &obj);
            if (obj && RuleReaches(obj, target, depth + 1, budget)) return true;
        }
    }
    return false;
}

extern "C" void __cdecl RuleEvalProbe(uint32_t self, uint32_t ctx, uint32_t ret) {
    InterlockedIncrement(&g_ruleEvalTotal);
    if (!g_rwCount || !self) return;
    int sl = RuleWatchSlot(self);
    if (sl < 0 || g_rw[sl].obj != self) return;
    ++g_rw[sl].evals;
    if (!g_rw[sl].logged) {
        g_rw[sl].logged = 1;
        uint32_t bits = 0;
        ChargeReadU32(self + RULE_BITS, &bits);
        Log("[rules] EVAL#1 obj=%08x uid=%08x %-13s depth=%u bits=%08x En=%u Rt=%u Excl=%u "
            "ctx=%08x caller=%08x", self, g_rw[sl].uid,
            g_rw[sl].isBook ? "GraphRuleBook" : "rule", g_rw[sl].depth, bits,
            (bits >> 3) & 1u, (bits >> 4) & 1u, bits & 1u, ctx, ret);
    }
}

extern "C" void __cdecl RuleExecProbe(uint32_t self, uint32_t ret) {
    InterlockedIncrement(&g_ruleExecTotal);
    if (!g_rwCount || !self) return;
    int sl = RuleWatchSlot(self);
    if (sl < 0 || g_rw[sl].obj != self) return;
    ++g_rw[sl].execs;
    if (g_rw[sl].execs <= 3)
        Log("[rules] *** EXECUTE *** obj=%08x uid=%08x -- a DLC rule FIRED (caller=%08x, #%u)",
            self, g_rw[sl].uid, ret, g_rw[sl].execs);
}

extern "C" void __cdecl TutQueueProbe(uint32_t handler, uint32_t info, uint32_t ret) {
    static int shown = 0;
    if (shown >= 40) return;
    ++shown;
    uint32_t refp = 0, refObj = 0, refFlags = 0, cur = 0, queued = 0;
    if (handler && !IsBadReadPtr(reinterpret_cast<void*>(handler), 96)) {
        ChargeReadU32(handler + 12, &refp);
        ChargeReadU32(handler + 84, &cur);
        ChargeReadU32(handler + 88, &queued);
    }
    if (refp && !IsBadReadPtr(reinterpret_cast<void*>(refp), 16)) {
        ChargeReadU32(refp, &refObj);
        ChargeReadU32(refp + 8, &refFlags);
    }
    unsigned tutOn = 0xFFu;
    uint32_t glob = 0;
    if (!IsBadReadPtr(reinterpret_cast<void*>(EXE(0x00F37F64)), 4)) {
        glob = *reinterpret_cast<uint32_t*>(EXE(0x00F37F64));
        if (glob && !IsBadReadPtr(reinterpret_cast<void*>(glob + 0x385), 1))
            tutOn = *reinterpret_cast<uint8_t*>(glob + 0x385);
    }
    Log("[tut] QueueTutorial handler=%08x info=%08x | clipRef=%08x obj=%08x flags=%08x %s | "
        "tutorialsEnabled(*F37F64+901)=%u | current=%08x queued=%08x | caller=%08x",
        handler, info, refp, refObj, refFlags,
        (refFlags & 0x10000000) ? "RESOLVED" : "UNRESOLVED", tutOn, cur, queued, ret);
}

__declspec(naked) void RuleEvalHook() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+36]          // return address
        push eax
        mov  eax, [esp+44]          // arg_0 = evaluation context (orig [esp+4])
        push eax
        push ecx                    // this = the rule / book
        call RuleEvalProbe
        add  esp, 12
        popfd
        popad
        push esi                    // displaced
        mov  esi, ecx               // displaced
        mov  al, [esi+1Ch]          // displaced
        jmp  [g_resumeRuleEval]
    }
}

__declspec(naked) void RuleExecHook() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+36]          // return address
        push eax
        push ecx                    // this = the rule whose executions are about to run
        call RuleExecProbe
        add  esp, 8
        popfd
        popad
        sub  esp, 0Ch               // displaced
        push ebx                    // displaced
        push ebp                    // displaced
        jmp  [g_resumeRuleExec]
    }
}

__declspec(naked) void TutQueueHook() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+36]          // return address
        push eax
        mov  eax, [esp+44]          // arg_0 = TutorialMenuInfo*
        push eax
        push ecx                    // this = TutorialMenuHandler
        call TutQueueProbe
        add  esp, 12
        popfd
        popad
        push ecx                    // displaced
        push ebx                    // displaced
        push ebp                    // displaced
        mov  ebp, ecx               // displaced
        jmp  [g_resumeTutQueue]
    }
}

// Diagnostic: the ComplexAttack state machine's dispatcher, caught at runtime.
//
//   duel+0x17C8  ComplexAttack root   delegate +0x1810 (vtable[4], two fns)
//                                       enter sub_812E00   exit sub_7E9DE0
//   duel+0x1830  child 1              delegate +0x1878   enter sub_8028C0
//                                     delegate +0x1898 (vtable[3], one fn) + sub_929090
//                                       update sub_802A40
//   duel+0x18E8  child 2              delegate +0x1930   enter sub_802C70
//   duel+0x1950  transition           vtable[1](duel+0x17C8, 0x10, duel+0x1968), guard sub_7CF7B0
//
// The delegates are duel-relative and invoked through sub_58EF20 / sub_58EF00
// (`ecx = adj + owner; jmp fn`), so the caller can only be found at runtime: the hooks log their
// return address. Read-only.

// self is duel+104 (sub_7EA8A0's object), so the duel is self - 104.
//
// Optional filter (DLC_EXCLUSIVE, off): refuse other assignments to the Prince's ActionComponent
// during the sprint. Not a port: on console the exclusivity comes from CGST 311/312, which PS3's
// charge enter sets and nothing else:
//     sub_83B908(graphMgr, attacker + 180, 150, 311, 313);
//     sub_83B908(graphMgr, defender + 180, 150, 312, 313);
//     if (fightMgr[2716] < trig*trig) { sub_8D3818(state); state[8] = 1; return; }
//     sub_A24D68(*(attacker + 0x340), intro,       0, 0, g);
//     sub_A24D68(*(defender + 0x340), pack + 2272, 0, 0, g);
// Off (DLC_BLOCK_SLAP): refusing Duel::EnterSlapping is not console behaviour and broke the fight

static void PatchRuleProbes() {
    static const uint8_t wantEval[6] = { 0x56,0x8B,0xF1,0x8A,0x46,0x1C };
    static const uint8_t wantExec[5] = { 0x83,0xEC,0x0C,0x53,0x55 };
    static const uint8_t wantTut[5]  = { 0x51,0x53,0x55,0x8B,0xE9 };
    PatchOne(ADDR_RULE_EVALUATE, wantEval, 6, &RuleEvalHook, "IGraphRule::Evaluate");
    PatchOne(ADDR_RULE_EXECUTE,  wantExec, 5, &RuleExecHook, "IGraphRule::Execute");
    PatchOne(ADDR_TUT_QUEUE,     wantTut,  5, &TutQueueHook, "TutorialMenuHandler::QueueTutorial");
}

static void RuleWatchTick() {
    static uint64_t last = 0;
    if (GetTickCount64() - last < 5000) return;
    last = GetTickCount64();
    if (!g_rwRootN) return;
    g_rwBudget = 20000;
    for (int i = 0; i < g_rwRootN; ++i) RuleWatchWalk(g_rwRoots[i], 0);

    // only log when something moved
    static LONG lastN = -1, lastEvalTotal = -1;
    static uint32_t lastOurEvals = 0xFFFFFFFFu, lastOurExecs = 0xFFFFFFFFu;
    uint32_t ourEvals = 0, ourExecs = 0, seen = 0, everEval = 0;
    for (int i = 0; i < 4096; ++i) {
        if (!g_rw[i].obj) continue;
        ++seen; ourEvals += g_rw[i].evals; ourExecs += g_rw[i].execs;
        if (g_rw[i].evals) ++everEval;
    }
    if (static_cast<LONG>(seen) == lastN && ourEvals == lastOurEvals && ourExecs == lastOurExecs &&
        g_ruleEvalTotal == lastEvalTotal)
        return;
    lastN = static_cast<LONG>(seen); lastOurEvals = ourEvals; lastOurExecs = ourExecs;
    lastEvalTotal = g_ruleEvalTotal;
    Log("[rules] watch: %u DLC object(s) tracked, %u of them evaluated at least once; "
        "our evals=%u execs=%u | engine-wide evals=%ld execs=%ld",
        seen, everEval, ourEvals, ourExecs, g_ruleEvalTotal, g_ruleExecTotal);

    // Diagnostic, read-only: the rule-book on-demand loader. GraphRuleBook::Evaluate (sub_9BA8F0)
    // requests its PortalLoadUnit once (book+64 latch) through sub_9B7FA0(*0xF0E82C, ...): enqueued
    // when ctx+40 is set, otherwise appended to the pending DArray (12-byte {uid, a3, a4}, sub_97F820).
    // Watches CombatFX Rules (PLU 828d057e). Logged on change.
    {
        uint32_t ctx = 0;
        ChargeReadU32(EXE(0x00F0E82C), &ctx);
        if (ctx && !IsBadReadPtr(reinterpret_cast<void*>(ctx), 52)) {
            uint32_t arr = 0, packed = 0, arch = 0;
            // deferred DArray at ctx+0x2C/+0x30 (sub_9B7FA0: lea ecx,[ebx+2Ch]; drained by sub_9BC140)
            ChargeReadU32(ctx + 44, &arr);
            ChargeReadU32(ctx + 48, &packed);
            ChargeReadU32(ctx + 8, &arch);
            const uint8_t en = *reinterpret_cast<uint8_t*>(ctx + 40);
            const uint32_t n = packed & 0x3FFF;
            char uids[200] = { 0 };
            int len = 0;
            for (uint32_t k = 0; k < n && k < 12 && arr && len < 180; ++k) {
                uint32_t u = 0;
                ChargeReadU32(arr + 12 * k, &u);
                int w = _snprintf_s(uids + len, sizeof(uids) - len, _TRUNCATE, " %08x", u);
                if (w > 0) len += w;
            }
            static uint32_t lastN = 0xFFFFFFFFu, lastArch = 0xFFFFFFFFu;
            static uint8_t  lastEn = 0xFF;
            if (n != lastN || en != lastEn || arch != lastArch) {
                Log("[ondemand] ctx=%08x enabled(+40)=%u archive(+8)=%u pending=%u:%s",
                    ctx, en, arch, n, len ? uids : " (none)");
                lastN = n; lastEn = en; lastArch = arch;
            }
        }
    }

    static int fullDumps = 0;
    if (fullDumps < 4 && seen) {
        ++fullDumps;
        for (int i = 0; i < 4096; ++i) {
            if (!g_rw[i].obj) continue;
            uint32_t bits = 0;
            ChargeReadU32(g_rw[i].obj + RULE_BITS, &bits);
            Log("[rules]    %08x uid=%08x %-13s d=%u bits=%02x En=%u Rt=%u evals=%u execs=%u",
                g_rw[i].obj, g_rw[i].uid, g_rw[i].isBook ? "GraphRuleBook" : "rule",
                g_rw[i].depth, bits & 0xFFu, (bits >> 3) & 1u, (bits >> 4) & 1u,
                g_rw[i].evals, g_rw[i].execs);
        }
    }
}

static bool DlcGraphMergeBook(uint32_t addon, uint32_t graph) {
    uint32_t bookp = 0, bookFlags = 0, srcBook = 0;
    ChargeReadU32(addon + 8, &bookp);
    if (bookp) { ChargeReadU32(bookp + 8, &bookFlags); ChargeReadU32(bookp, &srcBook); }
    uint32_t dstBook = graph + GRAPH_BOOK;

    // Book is a load-on-demand handle (kind 0x1c: +0 obj, +8 flags, +12 uid), Graph a plain uid
    // (kind 0x12); a null object means the book is not resident. Logs the uid and asks the ref manager
    // for a fresh handle.
    uint32_t bookUid = 0;
    if (bookp) ChargeReadU32(bookp + 12, &bookUid);
    Log("[dlc]   Book ref=%08x flags=%08x obj=%08x uid=%08x %s", bookp, bookFlags, srcBook,
        bookUid, (bookFlags & 0x10000000) ? "RESOLVED" : "unresolved");
    if (!srcBook && bookUid) {
        typedef void* (__thiscall* GetHandleFn2)(void* mgr, uint32_t uid, int flag);
        __try {
            void* h = reinterpret_cast<GetHandleFn2>(ADDR_SUB_513BC0)(
                          reinterpret_cast<void*>(ADDR_DWORD_E483B0), bookUid, 0);
            uint32_t obj = 0, fl = 0;
            if (h) { ChargeReadU32(reinterpret_cast<uint32_t>(h), &obj);
                     ChargeReadU32(reinterpret_cast<uint32_t>(h) + 8, &fl); }
            Log("[dlc]   Book uid %08x: fresh handle=%p obj=%08x flags=%08x %s",
                bookUid, h, obj, fl, obj ? "-- THE OBJECT IS RESIDENT" : "-- not loaded");
            if (obj) srcBook = obj;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc]   Book uid %08x: handle lookup FAULTED", bookUid);
        }
    }
    static int dumps = 0;
    if (srcBook || dumps < 6) {
        ++dumps;
        ChargeLogClass("     Book obj ", srcBook);
        DlcGraphDumpBook("SRC ", srcBook);
        DlcGraphDumpBook("DEST", dstBook);
    }

    if (!srcBook) {
        Log("[dlc]   book merge skipped: source book not resolved and not resident"); return false;
    }
    if (IsBadReadPtr(reinterpret_cast<void*>(srcBook), 76) ||
        IsBadReadPtr(reinterpret_cast<void*>(dstBook), 76)) {
        Log("[dlc]   book merge skipped: a book is unreadable"); return false;
    }
    uint32_t sArr = 0, sPacked = 0, dArr = 0, dPacked = 0;
    ChargeReadU32(srcBook + GRB_RULESHANDLE,     &sArr);
    ChargeReadU32(srcBook + GRB_RULESHANDLE + 4, &sPacked);
    ChargeReadU32(dstBook + GRB_RULESHANDLE,     &dArr);
    ChargeReadU32(dstBook + GRB_RULESHANDLE + 4, &dPacked);
    uint32_t sN = sPacked & 0x3FFF, dN = dPacked & 0x3FFF;
    if (!sN) { Log("[dlc]   book merge skipped: source has no rules"); return false; }
    if (sN > 4096 || dN > 4096 || !sArr) {
        Log("[dlc]   book merge skipped: implausible counts src=%u dst=%u", sN, dN); return false;
    }
    // RulesHandle elements are pointers to 16-byte handles (+0 obj, +8 flags, +12 uid; kind 0x9 =
    // handle array), shared with RulesFastLoad; copying the pointers is the merge. Validate readability,
    // not a vtable.
    for (uint32_t k = 0; k < sN; ++k) {
        uint32_t e = 0;
        if (!ChargeReadU32(sArr + 4 * k, &e) || !e ||
            IsBadReadPtr(reinterpret_cast<void*>(e), 16)) {
            Log("[dlc]   book merge skipped: source handle %u = %08x is not readable", k, e);
            return false;
        }
    }
    int merged = 0;
    for (uint32_t k = 0; k < sN; ++k) {
        uint32_t e = 0;
        if (!ChargeReadU32(sArr + 4 * k, &e) || !e) continue;
        bool dup = false;
        uint32_t cArr = 0, cPacked = 0;
        ChargeReadU32(dstBook + GRB_RULESHANDLE, &cArr);
        ChargeReadU32(dstBook + GRB_RULESHANDLE + 4, &cPacked);
        for (uint32_t j = 0; j < (cPacked & 0x3FFF) && j < 4096; ++j) {
            uint32_t x = 0;
            if (ChargeReadU32(cArr + 4 * j, &x) && x == e) { dup = true; break; }
        }
        if (dup) continue;
        __try {
            if (DlcGraphArrayAppend(dstBook + GRB_RULESHANDLE, e)) {
                ++merged;
                GraphUndoRecord(addon, dstBook + GRB_RULESHANDLE, e, 0);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc]   book merge FAULTED on rule %u", k); break;
        }
        // Enabled (bit 3) is raised on every merged rule and book: nothing authors it clear, and a book
        // without it hides its subtree. RuntimeEnabled is left as authored: the DLC arms it through
        // EnableGraphRuleExecution(2) executions (2 of 96 merged rules start disarmed). Only byte 0 of the
        // dword is the bitfield. DLC_FORCE_RULES forces both.
        uint32_t robj = 0, bits = 0, rvt = 0;
        if (ChargeReadU32(e, &robj) && robj && !IsBadReadPtr(reinterpret_cast<void*>(robj), 32) &&
            ChargeReadU32(robj, &rvt) &&
            ChargeReadU32(robj + RULE_BITS, &bits)) {
            uint32_t want = bits | (1u << RULE_BIT_ENABLED);
            if (g_forceRuleRuntime) want |= (1u << RULE_BIT_RUNTIME);
            if (want != bits) {
                __try { *reinterpret_cast<uint32_t*>(robj + RULE_BITS) = want; }
                __except (EXCEPTION_EXECUTE_HANDLER) {}
                Log("[dlc]     rule %08x bits %08x -> %08x (Enabled%s)",
                    robj, bits, want, g_forceRuleRuntime ? " + RuntimeEnabled (DLC_FORCE_RULES)"
                                                         : "");
            } else if (!(bits & (1u << RULE_BIT_RUNTIME))) {
                Log("[dlc]     rule %08x bits %08x -- RuntimeEnabled is authored OFF, left alone "
                    "for EnableGraphRuleExecution2 to arm", robj, bits);
            }
        }
    }
    uint32_t fPacked = 0;
    ChargeReadU32(dstBook + GRB_RULESHANDLE + 4, &fPacked);
    Log("[dlc]   *** book merge: %d of %u rule(s) added to Graph %08x's RulesLibraryBook, "
        "count %u -> %u ***", merged, sN, graph, dN, fPacked & 0x3FFF);
    // both ends become watch roots: DEST shows whether the retail graph is evaluated, SRC whether the
    // descent reaches our rules
    RuleWatchAddRoot(dstBook, "DEST graph book");
    RuleWatchAddRoot(srcBook, "SRC DLC book");
    g_rwBudget = 20000;
    RuleWatchAdd(dstBook, 0, 0);
    RuleWatchWalk(srcBook, 0);
    return true;
}

static const uintptr_t ADDR_ONDEMAND_CTX = EXE(0x00F0E82C);   // holds the loader context object
static const uintptr_t ADDR_ONDEMAND_REQ_FN = EXE(0x009B7FA0);   // __thiscall(ctx, int** pHandle, a3, a4)
typedef char (__thiscall* OnDemandReqFn)(uint32_t ctx, uint32_t* pHandle, int a3, int a4);

static uint8_t  g_bookAsked[5];
static uint8_t  g_bookTries[5];

// request the level-bundle clash books and merge them into the destination book
static uint8_t  g_clashAsked[_countof(kClashBookUids)]  = {0};
static uint16_t g_clashTries[_countof(kClashBookUids)]  = {0};
static uint8_t  g_clashMerged[_countof(kClashBookUids)] = {0};

static const uint32_t kClashCameraUids[] = {
    // sprint cameras and POI
    0xD2B88E97u, // Player Sprint Front Cam
    0xD2B88EEBu, // POI Sprint Cam Player
    0xD2B88820u, // Enemy Sprint Front Cam
    0xE9308000u, // POI Sprint Cam Enemy
    // clash cameras
    0xD2420507u, // Cam_ComplexClash_INST_01_Start_King_MAX
    0xD2420508u, // Cam_ComplexClash_INST_02_Start_King_MAX
    0xE935C064u, // Cam_ComplexClash_DEF_01_Start_King_MAX
    0xE935C065u, // Cam_ComplexClash_DEF_02_Start_King_MAX
    0xD2B885B2u, // Cam_ComplexClash_INST_03_Win_King_MAX
    0xD2B885B4u, // Cam_ComplexClash_INST_04_Win_King_MAX
    0xE935C066u, // Cam_ComplexClash_DEF_03_Win_King_MAX
    0xE935C067u, // Cam_ComplexClash_DEF_04_Win_King_MAX
    // camera animations
    0xE9990004u, 0xE9990005u, 0xE9990006u, 0xE9990008u, 0xE9990009u, 0xE9990007u,
    0xE9990000u, 0xE9990001u, 0xE999001Fu, 0xE9990003u, 0xE9990002u, 0xE999001Eu,
    0xE9990024u, 0xE9990025u, 0xE9990026u, 0xE9990027u
};
static uint8_t  g_camAsked[_countof(kClashCameraUids)] = {0};
static uint8_t  g_camTries[_countof(kClashCameraUids)] = {0};

static bool g_clashBooksEnabled = true;
// One host for the clash books: DLC01_Fight goes into the FXGraph's book only. Console reaches it
// through the arena's camera zone (PopCameraZone d24204ca, book d24204d4 at +272, child DLC01_Fight
// d24204ce, whose children are Clash Instigator e9308072, Clash Defender e9308071, the two sprint
// CameraRules and three more). PC's zone enter (sub_A3F900 -> sub_9BA3E0) only makes that the zone's
// current book until the next zone replaces it. The graphs are evaluated per character (sub_9249A0
// -> sub_960280 -> sub_958460), so merging into every root made the shared Instigator rule pass in
// one context and fail in the next, re-triggering its SelectiveExecutionSet every frame.
// DLC_MERGE_CLASH_BOOKS restores the merge-everywhere behaviour.
static bool g_clashBooksMerge = false;

static void DlcRequestClashBooks() {
    if (!g_graphBooksEnabled || !g_clashBooksEnabled) return;
    if (g_rwRootN == 0) return;          // the world is not up yet -- do not touch streaming
    uint32_t a = 0, b = 0;
    if (!ChargeLiveDuellists(&a, &b) || !a || !b) return;
    uint32_t ctx = 0;
    if (!ChargeReadU32(static_cast<uint32_t>(ADDR_ONDEMAND_CTX), &ctx) || !ctx) return;
    if (IsBadReadPtr(reinterpret_cast<void*>(ctx), 44)) return;

    typedef void* (__thiscall* GetHandleFnC)(void* mgr, uint32_t uid, int flag);

    // 1. stream the clash and sprint cameras / animations on demand
    for (uint32_t i = 0; i < _countof(kClashCameraUids); ++i) {
        if (g_camAsked[i]) continue;
        uint32_t cuid = kClashCameraUids[i];
        uint32_t hp = 0, cobj = 0;
        __try {
            hp = reinterpret_cast<uint32_t>(reinterpret_cast<GetHandleFnC>(ADDR_SUB_513BC0)(
                     reinterpret_cast<void*>(ADDR_DWORD_E483B0), cuid, 0));
        } __except (EXCEPTION_EXECUTE_HANDLER) { g_camAsked[i] = 1; continue; }
        if (!hp) { g_camAsked[i] = 1; continue; }
        ChargeReadU32(hp, &cobj);
        if (cobj) { g_camAsked[i] = 1; continue; }
        if (++g_camTries[i] > 15) { g_camAsked[i] = 1; continue; }
        uint32_t h = hp;
        char r = 0;
        __try {
            r = reinterpret_cast<OnDemandReqFn>(ADDR_ONDEMAND_REQ_FN)(ctx, &h, 0, 0);
            Log("[clash] camera/anim %08x: on-demand request #%u -> %d", cuid, g_camTries[i], (int)r);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    // 2. request and merge the fight rule books and camera rules
    for (uint32_t i = 0; i < _countof(kClashBookUids); ++i) {
        if (g_clashMerged[i]) continue;
        uint32_t uid = kClashBookUids[i];
        uint32_t hp = 0, obj = 0;
        __try {
            hp = reinterpret_cast<uint32_t>(reinterpret_cast<GetHandleFnC>(ADDR_SUB_513BC0)(
                     reinterpret_cast<void*>(ADDR_DWORD_E483B0), uid, 0));
        } __except (EXCEPTION_EXECUTE_HANDLER) { g_clashMerged[i] = 1; continue; }
        if (!hp) { g_clashMerged[i] = 1; continue; }
        ChargeReadU32(hp, &obj);
        if (!obj) {
            if (g_clashAsked[i] && g_clashTries[i] > 20) {
                if (g_clashTries[i] == 21) {
                    ++g_clashTries[i];
                    Log("[clash] book %08x still not resident after 20 requests -- giving up", uid);
                }
                continue;
            }
            ++g_clashTries[i];
            g_clashAsked[i] = 1;
            char r = 0;
            uint32_t h = hp;
            __try {
                r = reinterpret_cast<OnDemandReqFn>(ADDR_ONDEMAND_REQ_FN)(ctx, &h, 0, 0);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("[clash] book %08x: request FAULTED", uid); continue;
            }
            Log("[clash] book %08x: on-demand request #%u -> %d", uid, g_clashTries[i], (int)r);
            continue;
        }
        // resident: arm the bits on the object
        uint32_t obits = 0;
        if (ChargeReadU32(obj + RULE_BITS, &obits)) {
            uint32_t want = obits | (1u << RULE_BIT_ENABLED) | (1u << RULE_BIT_RUNTIME);
            *reinterpret_cast<uint32_t*>(obj + RULE_BITS) = want;
        }

        if (!g_clashBooksMerge) {
            if (uid == 0xD24204CEu) {
                // the FXGraph's book is the DEST root registered right before the SRC book b3244018
                uint32_t srcHp = 0, srcObj = 0, dst = 0;
                __try {
                    srcHp = reinterpret_cast<uint32_t>(reinterpret_cast<GetHandleFnC>(ADDR_SUB_513BC0)(
                                reinterpret_cast<void*>(ADDR_DWORD_E483B0), 0xB3244018u, 0));
                } __except (EXCEPTION_EXECUTE_HANDLER) { srcHp = 0; }
                if (srcHp) ChargeReadU32(srcHp, &srcObj);
                for (int k = 1; k < g_rwRootN && srcObj; ++k)
                    if (g_rwRoots[k] == srcObj && !g_rwRootClash[k - 1]) { dst = g_rwRoots[k - 1]; break; }
                uint32_t dvt = 0;
                if (!dst || !ChargeReadU32(dst, &dvt) || dvt != VT_GRAPHRULEBOOK) {
                    Log("[clash] DLC01_Fight: FXGraph book not found yet (src b3244018 obj=%08x) -- retry", srcObj);
                    continue;                                   // not marked merged: try again next tick
                }
                bool dup = false;
                uint32_t cArr = 0, cPacked = 0;
                ChargeReadU32(dst + GRB_RULESHANDLE, &cArr);
                ChargeReadU32(dst + GRB_RULESHANDLE + 4, &cPacked);
                for (uint32_t q = 0; q < (cPacked & 0x3FFF) && q < 4096; ++q) {
                    uint32_t x = 0;
                    if (ChargeReadU32(cArr + 4 * q, &x) && (x == hp || x == obj)) { dup = true; break; }
                }
                bool ok = dup;
                if (!dup) {
                    __try { ok = DlcGraphArrayAppend(dst + GRB_RULESHANDLE, hp); }
                    __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
                }
                Log("[clash] *** DLC01_Fight d24204ce (obj=%08x, bits %02x) %s the FXGraph book %08x -- its "
                    "only host; Instigator/Defender ride under it as authored ***", obj, obits & 0xFF,
                    dup ? "already in" : ok ? "appended to" : "FAILED to append to", dst);
                if (!ok) continue;
            } else {
                Log("[clash] *** book %08x resident (obj=%08x, bits %02x) -- not merged: a child of DLC01_Fight ***",
                    uid, obj, obits & 0xFF);
            }
            RuleWatchAddRoot(obj, "clash book");
            g_rwBudget = 20000;
            RuleWatchWalk(obj, 0);
            g_clashMerged[i] = 1;
            continue;
        }

        // merge into every known destination book, then watch it
        int merged = 0;
        for (int k = 0; k < g_rwRootN; ++k) {
            uint32_t dst = g_rwRoots[k];
            uint32_t dvt = 0;
            if (!dst || !ChargeReadU32(dst, &dvt) || dvt != VT_GRAPHRULEBOOK) continue;
            // The book goes in, never its children: GraphRuleBook::Evaluate (sub_9BA8F0) checks the book's own
            // conditions first, which is what separates Clash Instigator ([150,311,*]) from Clash Defender
            // ([150,312,*]); their rules differ only in camera shots.
            {
                // GraphRuleBook only: CameraRule, CameraRuleBook etc. crash Evaluate at [obj+0x1C]
                uint32_t ovt = 0;
                if (!ChargeReadU32(obj, &ovt) || ovt != VT_GRAPHRULEBOOK) {
                    Log("[clash] book uid %08x: obj=%08x vtable=%08x is NOT a GraphRuleBook -- skipping append",
                        uid, obj, ovt);
                    continue;
                }
                bool dup = false;
                uint32_t cArr = 0, cPacked = 0;
                ChargeReadU32(dst + GRB_RULESHANDLE, &cArr);
                ChargeReadU32(dst + GRB_RULESHANDLE + 4, &cPacked);
                for (uint32_t q = 0; q < (cPacked & 0x3FFF) && q < 4096; ++q) {
                    uint32_t x = 0;
                    if (ChargeReadU32(cArr + 4 * q, &x) && (x == hp || x == obj)) { dup = true; break; }
                }
                if (!dup) {
                    int budget = 20000;
                    if (RuleReaches(obj, dst, 0, &budget)) {
                        Log("[clash] book %08x NOT appended to %08x -- it already contains that book "
                            "(the append would close a rule cycle)", uid, dst);
                        continue;
                    }
                    __try { if (DlcGraphArrayAppend(dst + GRB_RULESHANDLE, hp)) ++merged; }
                    __except (EXCEPTION_EXECUTE_HANDLER) {}
                }
                continue;
            }
        }
        Log("[clash] *** book/rule %08x resident (obj=%08x) -- %d rule(s) merged into %d graph book(s) ***",
            uid, obj, merged, g_rwRootN);
        RuleWatchAddRoot(obj, "clash book");
        g_rwBudget = 20000;
        RuleWatchWalk(obj, 0);
        g_clashMerged[i] = 1;
    }
}

static void DlcRequestGraphBooksOnDemand() {
    if (!g_graphBooksEnabled) return;
    // Only while DLCWorld is current and the session is in game. These uids exist only in the DLC
    // forges. Requested from POP0WORLD they sit in the deferred queue (dword_F0E82C+48), which pregame
    // state 1 (sub_6C5960) waits on; requested during the DLC load they become bundle jobs against the
    // wrong archive (archiveIdx=4) that never finish, and the pending-job count (sub_4EDAA0,
    // F312E0+504) holds the loading screen (sub_6CBF40). Re-armed per DLC session.
    static bool s_inDlc = false;
    const bool inDlc = g_sessionInGame && CurrentWorldUid() == WORLD_UID_DLC && WorldReady(WORLD_UID_DLC);
    if (inDlc != s_inDlc) {
        s_inDlc = inDlc;
        if (inDlc) {
            for (uint32_t i = 0; i < _countof(kGraphBookUids); ++i) { g_bookAsked[i] = 0; g_bookTries[i] = 0; }
            for (uint32_t i = 0; i < _countof(kClashBookUids); ++i) {
                g_clashAsked[i] = 0; g_clashTries[i] = 0; g_clashMerged[i] = 0;
            }
            for (uint32_t i = 0; i < _countof(kClashCameraUids); ++i) { g_camAsked[i] = 0; g_camTries[i] = 0; }
            RuleWatchDropRoots(true);   // the level's clash books were rebuilt -- see RuleWatchDropRoots
            Log("[dlc] rule books: DLCWorld is current -- on-demand requests armed");
        } else {
            Log("[dlc] rule books: DLCWorld is not current -- on-demand requests paused");
        }
    }
    if (!inDlc) return;
    DlcRequestClashBooks();
    uint32_t ctx = 0;
    if (!ChargeReadU32(static_cast<uint32_t>(ADDR_ONDEMAND_CTX), &ctx) || !ctx) return;
    if (IsBadReadPtr(reinterpret_cast<void*>(ctx), 44)) return;

    typedef void* (__thiscall* GetHandleFn4)(void* mgr, uint32_t uid, int flag);
    for (uint32_t i = 0; i < _countof(kGraphBookUids); ++i) {
        if (g_bookAsked[i]) continue;
        uint32_t uid = kGraphBookUids[i];
        uint32_t hp = 0, obj = 0, fl = 0;
        __try {
            hp = reinterpret_cast<uint32_t>(reinterpret_cast<GetHandleFn4>(ADDR_SUB_513BC0)(
                     reinterpret_cast<void*>(ADDR_DWORD_E483B0), uid, 0));
        } __except (EXCEPTION_EXECUTE_HANDLER) { g_bookAsked[i] = 1; continue; }
        if (!hp) { g_bookAsked[i] = 1; continue; }
        ChargeReadU32(hp, &obj);
        ChargeReadU32(hp + 8, &fl);
        if (obj) {                                  // already there -- nothing to ask for
            Log("[dlc] rule book %08x already resident (obj=%08x)", uid, obj);
            g_bookAsked[i] = 1; continue;
        }
        // No request: the books are in the DLC world's own bundles and are resident once it loads; a
        // request becomes a bundle job that never finishes and stays counted in F312E0+504.
        g_bookAsked[i] = 1;
        Log("[dlc] rule book %08x not resident -- NOT requesting it (a wrong-archive on-demand request "
            "never completes and blocks the loader)", uid);
        (void)ctx;
    }
}

// Graph addon undo: DLCGraphAddon slots 13 / 15 (X360 sub_821CE7E0 / sub_821969B0). The target
// graphs are base-game graphs that outlive the DLC world. Console:
//     slot 14 sub_821B0000: register the DLC Book with the graph (sub_82444730) + add missing Variables
//     slot 15 sub_821969B0: unregister it (sub_8244BDD8)
//     slot 13 sub_821CE7E0: remove the addon's Variables from Graph+84 (sub_829E80B8)
// We merge the Book's rule handles into RulesLibraryBook (DlcGraphMergeBook) and append Variables, and
// record every value added:
//     15 deactivate -> the merged rules come out
//     13 unapply    -> the Variables come out, and any rules still in
//     14 activate   -> re-armed; the tick merges again
// Deviation: a merge into RulesLibraryBook rather than sub_82444730's registration.
//
// Unregistering first exits the book (X360 sub_8244BDD8, PC inline):
//     if (book+29) sub_823E0CB0(book);   // PC sub_964110: rule vt[21] = exit, then clear its timers
//     book->vt[13]();                     // PC sub_9AC520 on a book: Reset, recursively
// A book's vt[21] (PC sub_96C200) exits every child whose +0x1D is set, running its executions'
// OnExit, which restores what EnableGraphRuleExecution2 switched off in base-game rules. The same
// exit + reset runs on each merged rule before it is removed.
static const uintptr_t ADDR_RULE_EXIT = EXE(0x00964110);         // __thiscall(rule), retn  (X360 sub_823E0CB0)
static bool CodeInImage(uint32_t fn);                       // defined with the quit guards

static void RuleExitAndReset(uint32_t handle, int* exited) {
    uint32_t robj = 0, vt = 0, reset = 0;
    if (!ChargeReadU32(handle, &robj) || !robj || IsBadReadPtr(reinterpret_cast<void*>(robj), 32)) return;
    if (!ChargeReadU32(robj, &vt) || !ChargeReadU32(vt + 13 * 4, &reset) || !CodeInImage(reset)) return;
    __try {
        if (*reinterpret_cast<uint8_t*>(robj + 0x1D)) {        // X360 `if (a2[29])`
            reinterpret_cast<void (__thiscall*)(uint32_t)>(ADDR_RULE_EXIT)(robj);
            ++*exited;
        }
        reinterpret_cast<void (__thiscall*)(uint32_t)>(reset)(robj);   // vt[13]
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] GraphAddon: exit/reset of merged rule %08x FAULTED (%08X)", robj, GetExceptionCode());
    }
}

static void GraphUndoRemove(uint32_t addon, int kindMask, const char* why) {
    int removed = 0, gone = 0, exited = 0;
    for (int i = 0; i < g_graphUndoN; ) {
        const GraphUndo u = g_graphUndo[i];
        if ((addon && u.addon != addon) || !(kindMask & (1 << u.kind))) { ++i; continue; }
        if (u.kind == 0) RuleExitAndReset(u.value, &exited);
        bool ok = false;
        __try {
            uint32_t arr = 0, packed = 0;
            if (ChargeReadU32(u.container, &arr) && ChargeReadU32(u.container + 4, &packed) && arr) {
                uint32_t n = packed & 0x3FFF;
                if (n <= 4096 && !IsBadWritePtr(reinterpret_cast<void*>(arr), n * 4)) {
                    uint32_t* a = reinterpret_cast<uint32_t*>(arr);
                    for (uint32_t j = 0; j < n; ++j) {
                        if (a[j] != u.value) continue;
                        memmove(a + j, a + j + 1, (n - j - 1) * 4);   // keep the order, as sub_829E80B8
                        a[n - 1] = 0;
                        *reinterpret_cast<uint32_t*>(u.container + 4) = (packed & ~0x3FFFu) | (n - 1);
                        ok = true;
                        break;
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
        if (ok) ++removed; else ++gone;
        g_graphUndo[i] = g_graphUndo[--g_graphUndoN];
    }
    if (removed || gone)
        Log("[dlc] GraphAddon %08x %s: %d %s taken out of the retail graph(s), %d live rule(s) exited "
            "first (sub_964110)%s", addon, why, removed,
            kindMask == 1 ? "merged rule(s)" : "value(s)", exited,
            gone ? " (some were no longer there)" : "");
}

static void DlcGraphAddonEvent(int i, int slot) {
    const uint32_t addon = reinterpret_cast<uint32_t>(g_dlcGraphAddons[i]);
    switch (slot) {
    case 15:                                            // sub_821969B0: unregister the book
        GraphUndoRemove(addon, 1, "deactivate (slot 15, sub_821969B0)");
        g_dlcGraphMerged[i] = 0; g_dlcGraphMergeTries[i] = 0;
        break;
    case 13:                                            // sub_821CE7E0: remove the Variables
        GraphUndoRemove(addon, 3, "unapply (slot 13, sub_821CE7E0)");
        g_dlcGraphApplied[i] = 0; g_dlcGraphMerged[i] = 0; g_dlcGraphMergeTries[i] = 0;
        break;
    case 12: case 14:                                   // sub_821AFE98 / sub_821B0000: the tick applies
        g_dlcGraphApplied[i] = 0; g_dlcGraphMerged[i] = 0; g_dlcGraphMergeTries[i] = 0;
        break;
    }
}

// the DLC's graph and duel work belongs to DLCWorld only; the addon objects outlive it
static bool DlcWorldIsLive() {
    return CurrentWorldUid() == WORLD_UID_DLC && WorldReady(WORLD_UID_DLC);
}

static uint64_t g_dgaNextDiag = 0;

static void DlcGraphAddonApplyTick() {
    if (!DlcWorldIsLive()) return;
    bool diag = false;
    if (GetTickCount64() >= g_dgaNextDiag) { g_dgaNextDiag = GetTickCount64() + 5000; diag = true; }
    if (diag && g_dlcGraphAddonN == 0)
        Log("[dlc] GraphAddon diag: no DLCGraphAddon recorded yet");

    for (int i = 0; i < g_dlcGraphAddonN; ++i) {
        if (g_dlcGraphApplied[i]) continue;
        uint32_t addon = reinterpret_cast<uint32_t>(g_dlcGraphAddons[i]);
        if (!addon || IsBadReadPtr(reinterpret_cast<void*>(addon), 24)) {
            if (diag) Log("[dlc] GraphAddon diag #%d: addon %08x unreadable", i, addon);
            continue;
        }

        uint32_t refp = 0, flags = 0, graph = 0;
        uint32_t bookp = 0, bookFlags = 0, book = 0;
        ChargeReadU32(addon + 8, &bookp);
        if (bookp) { ChargeReadU32(bookp + 8, &bookFlags); ChargeReadU32(bookp, &book); }
        ChargeReadU32(addon + DGA_GRAPHREF, &refp);
        if (refp) { ChargeReadU32(refp + 8, &flags); ChargeReadU32(refp, &graph); }
        if (diag) {
            uint32_t vars = 0, packed = 0;
            ChargeReadU32(addon + DGA_VARS, &vars);
            ChargeReadU32(addon + DGA_VARSPACKED, &packed);
            Log("[dlc] GraphAddon diag #%d addon=%08x  Book: ref=%08x flags=%08x obj=%08x %s | "
                "Graph: ref=%08x flags=%08x obj=%08x %s | vars=%08x n=%u",
                i, addon, bookp, bookFlags, book,
                (bookFlags & 0x10000000) ? "RESOLVED" : "unresolved",
                refp, flags, graph,
                (flags & 0x10000000) ? "RESOLVED" : "unresolved",
                vars, packed & 0x3FFF);
            ChargeLogClass("      Book obj ", book);
            ChargeLogClass("      Graph obj", graph);
        }
        if (!refp) continue;
        if (!(flags & 0x10000000)) continue;          // not resolved yet -- retry next tick
        if (!graph) continue;
        if (IsBadReadPtr(reinterpret_cast<void*>(graph), 96)) continue;

        uint32_t vars = 0, packed = 0;
        ChargeReadU32(addon + DGA_VARS, &vars);
        ChargeReadU32(addon + DGA_VARSPACKED, &packed);
        uint32_t n = packed & 0x3FFF;

        uint32_t before = 0, graphBook = 0;
        ChargeReadU32(graph + GRAPH_VARIABLES + 4, &before);
        ChargeReadU32(graph + 8, &graphBook);

        int added = 0;
        for (uint32_t k = 0; k < n && k < 4096; ++k) {
            uint32_t elem = 0;
            if (!vars || !ChargeReadU32(vars + 4 * k, &elem) || !elem) continue;
            // X360 sub_821B0000 appends only Variables Graph+84 does not list
            bool have = false;
            uint32_t gArr = 0, gPacked = 0;
            ChargeReadU32(graph + GRAPH_VARIABLES, &gArr);
            ChargeReadU32(graph + GRAPH_VARIABLES + 4, &gPacked);
            for (uint32_t j = 0; j < (gPacked & 0x3FFF) && j < 4096; ++j) {
                uint32_t x = 0;
                if (ChargeReadU32(gArr + 4 * j, &x) && x == elem) { have = true; break; }
            }
            if (have) continue;
            __try {
                if (DlcGraphArrayAppend(graph + GRAPH_VARIABLES, elem)) {
                    ++added;
                    GraphUndoRecord(addon, graph + GRAPH_VARIABLES, elem, 1);
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("[dlc] GraphAddon: FAULTED appending variable %u", k); break;
            }
        }
        uint32_t after = 0;
        ChargeReadU32(graph + GRAPH_VARIABLES + 4, &after);
        Log("[dlc] DLCGraphAddon %08x APPLIED -> Graph %08x (RulesLibraryBook@+8=%08x): "
            "%d/%u GraphVariable(s) registered into Graph.Variables, count %u -> %u",
            addon, graph, graphBook, added, n, before & 0x3FFF, after & 0x3FFF);
        g_dlcGraphApplied[i] = 1;
    }
    // Variables are added once; the book merge keeps retrying because the books stream in after the
    // addons apply
    for (int i = 0; i < g_dlcGraphAddonN; ++i) {
        if (g_dlcGraphMerged[i]) continue;
        if (!diag) continue;                       // retry on the 5s diag beat, not every frame
        uint32_t addon = reinterpret_cast<uint32_t>(g_dlcGraphAddons[i]);
        if (!addon || IsBadReadPtr(reinterpret_cast<void*>(addon), 24)) continue;
        uint32_t refp = 0, flags = 0, graph = 0;
        ChargeReadU32(addon + DGA_GRAPHREF, &refp);
        if (!refp) continue;
        ChargeReadU32(refp + 8, &flags);
        if (!(flags & 0x10000000)) continue;
        ChargeReadU32(refp, &graph);
        if (!graph || IsBadReadPtr(reinterpret_cast<void*>(graph), 96)) continue;
        if (DlcGraphMergeBook(addon, graph)) g_dlcGraphMerged[i] = 1;
        else if (++g_dlcGraphMergeTries[i] > 40) {
            Log("[dlc] GraphAddon %08x: giving up on the book merge after 40 tries", addon);
            g_dlcGraphMerged[i] = 1;
        }
    }
}

// targets handled, per entity object: a save load or respawn recreates the Prince
static uint32_t g_duelDoneUid[64];
static uint32_t g_duelDoneEnt[64];
static int      g_duelDoneN = 0;
static int      g_duelMiss[16];            // transient-failure log throttle, per addon
static bool     g_duelGripeReset = false;  // set by ResetPerWorldState: re-arm the throttles
static DWORD    g_duelPackReqAt[16] = {0}; // last re-request per addon (DlcSessionWorldReset clears)
// The addon's own reference on its pack. NewDuelPack is filled by an uncounted uid lookup
// (sub_513BC0), so the actor we swap it onto held the only count. A New Game restarts DLCWorld in
// place (DLCWorldComponent slot 14 then 15, transition 11 into the same world) and respawns the
// Prince; the count reaches zero and the pack is destroyed. A deserialized reference slot holds its
// own count, so one is taken per pack handle and released only on a real world change
// (DlcSessionWorldReset).
static uint32_t g_packHeld[16]    = {0};   // pack handle addon a holds a count on
static uint32_t g_packHeldUid[16] = {0};
static int      g_unloadProbeCount  = 0;   // deferred-unload probe budget (DlcSessionWorldReset clears)
