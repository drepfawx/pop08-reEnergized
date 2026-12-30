static FxlTrack* FxlSlot(FxlTrack* t, uint32_t obj, bool* fresh) {
    for (int i = 0; i < 64; ++i) if (t[i].obj == obj) { *fresh = false; return &t[i]; }
    for (int i = 0; i < 64; ++i) if (!t[i].obj) { t[i].obj = obj; t[i].last = -1; *fresh = true; return &t[i]; }
    *fresh = true; t[g_fxlLines & 63].obj = obj; t[g_fxlLines & 63].last = -1; return &t[g_fxlLines & 63];
}
static bool FxlIsOp2(uint32_t op) {
    return op && g_fxl_op2Vt && !IsBadReadPtr(reinterpret_cast<void*>(op), 40) &&
           *reinterpret_cast<void***>(op) == g_fxl_op2Vt;
}

static volatile LONG g_fxcGetOp2Pre = 0;
extern "C" void __fastcall FxlOp2GetTarget(uint32_t self, uint32_t, uint32_t* out) {
    reinterpret_cast<void (__thiscall*)(uint32_t, uint32_t*)>(EXE(0x007E2EC0))(self, out);
    InterlockedIncrement(&g_fxcGetOp2Pre);
    __try {
        const int32_t now = (out && *out) ? 1 : 0;
        bool fresh; FxlTrack* s = FxlSlot(g_fxlGet, self, &fresh);
        if (s->last != now && g_fxlLines < 400) {
            ++g_fxlLines;
            Log("[fxloop] GET  op=%08x mode=%u keepRunning=%u -> target %08x (%s) t=%lu",
                self, *reinterpret_cast<uint32_t*>(self + 32), *reinterpret_cast<uint8_t*>(self + 36),
                out ? *out : 0, now ? "entity" : "NULL", GetTickCount());
        }
        s->last = now;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// Diagnostic: counts GetTarget calls on the retail FXPopTargetEntityOperator (0xD6BD30 slot 16)
// and on FXPopTargetEntityOperator2, plus target-instance HasTarget calls (0xD8A3F8 slot 16), and
// logs a [fxcmp] summary at most every 5 s.
static volatile LONG g_fxcGetRetail = 0, g_fxcGetRetailHit = 0, g_fxcGetOp2 = 0;
static volatile LONG g_fxcHasAll = 0, g_fxcHasOp2 = 0;
static DWORD g_fxcLastLog = 0;
static LONG  g_fxcLastSum = -1;
static void FxcSummary() {
    const DWORD now = GetTickCount();
    if (now - g_fxcLastLog < 5000) return;
    const LONG sum = g_fxcGetRetail + g_fxcGetOp2Pre + g_fxcHasAll;
    if (sum == g_fxcLastSum) return;
    g_fxcLastLog = now; g_fxcLastSum = sum;
    Log("[fxcmp] t=%lu GetTarget: retail %ld (with entity %ld), op2 %ld | HasTarget: all %ld, op2 %ld",
        now, g_fxcGetRetail, g_fxcGetRetailHit, g_fxcGetOp2Pre, g_fxcHasAll, g_fxcHasOp2);
}
static FxlTrack g_fxcMode4[64];
static int g_fxcMode4Lines = 0;
static uint32_t g_fxcCallers[24];
static int      g_fxcCallerN = 0;
static void FxcNoteCaller(const char* what, uint32_t ret) {
    for (int i = 0; i < g_fxcCallerN; ++i) if (g_fxcCallers[i] == ret) return;
    if (g_fxcCallerN >= 24) return;
    g_fxcCallers[g_fxcCallerN++] = ret;
    Log("[fxcmp] %s called from %08x", what, ret);
}
extern "C" void __fastcall FxcRetailGetTarget(uint32_t self, uint32_t, uint32_t* out) {
    FxcNoteCaller("GetTarget (retail op slot 16)", reinterpret_cast<uint32_t>(_ReturnAddress()));
    reinterpret_cast<void (__thiscall*)(uint32_t, uint32_t*)>(EXE(0x007E2EC0))(self, out);
    InterlockedIncrement(&g_fxcGetRetail);
    __try {
        const bool hit = out && *out;
        if (hit) InterlockedIncrement(&g_fxcGetRetailHit);
        // mode 4 = the fight's current enemy: log each object's entity <-> NULL flips
        if (*reinterpret_cast<uint32_t*>(self + 32) == 4 && g_fxcMode4Lines < 120) {
            bool fresh; FxlTrack* s = FxlSlot(g_fxcMode4, self, &fresh);
            const int32_t now = hit ? 1 : 0;
            if (s->last != now) {
                ++g_fxcMode4Lines;
                Log("[fxcmp] mode-4 op=%08x vt=%08x byte+36=%u -> %s %08x t=%lu", self,
                    *reinterpret_cast<uint32_t*>(self), *reinterpret_cast<uint8_t*>(self + 36),
                    hit ? "entity" : "NULL", hit ? *out : 0, GetTickCount());
            }
            s->last = now;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    FxcSummary();
}

extern "C" bool __fastcall FxlInstHasTarget(uint32_t self, uint32_t, uint32_t a2) {
    FxcNoteCaller("HasTarget (target instance slot 16)", reinterpret_cast<uint32_t>(_ReturnAddress()));
    const bool r = reinterpret_cast<bool (__thiscall*)(uint32_t, uint32_t)>(EXE(0x0096A8C0))(self, a2);
    InterlockedIncrement(&g_fxcHasAll);
    __try { if (FxlIsOp2(*reinterpret_cast<uint32_t*>(self + 20))) InterlockedIncrement(&g_fxcHasOp2); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    FxcSummary();
    __try {
        const uint32_t op = *reinterpret_cast<uint32_t*>(self + 20);
        if (FxlIsOp2(op)) {
            bool fresh; FxlTrack* s = FxlSlot(g_fxlHas, self, &fresh);
            const int32_t now = r ? 1 : 0;
            if (s->last != now && g_fxlLines < 400) {
                ++g_fxlLines;
                Log("[fxloop] HAS  inst=%08x op=%08x -> %s t=%lu", self, op, r ? "true" : "FALSE", GetTickCount());
            }
            s->last = now;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return r;
}

extern "C" uint32_t __fastcall FxlInstDtor(uint32_t self, uint32_t, uint32_t flags) {
    __try {
        const uint32_t op = *reinterpret_cast<uint32_t*>(self + 20);
        if (FxlIsOp2(op) && g_fxlLines < 400) {
            ++g_fxlLines;
            int32_t last = -1;
            for (int i = 0; i < 64; ++i) if (g_fxlHas[i].obj == self) { last = g_fxlHas[i].last; g_fxlHas[i].obj = 0; }
            Log("[fxloop] DTOR inst=%08x op=%08x (last HasTarget=%d) t=%lu", self, op, last, GetTickCount());
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return reinterpret_cast<uint32_t (__thiscall*)(uint32_t, uint32_t)>(EXE(0x009A41F0))(self, flags);
}

// FXPopTargetEntityOperator2 slot 4, Clone. Port of X360 sub_826E4318 (vtable 0x820562C8).
// The inherited parent clone (PC sub_7DAF20) allocates a plain 36-byte FXPopTargetEntityOperator
// and copies only +32, so every played copy lost the DLC class and KeepRunningWhenNoTarget.
// X360: allocate 40 bytes if dst is null, parent clone into dst, then dst+36 = src+36.
static uint32_t EseAlloc(uint32_t size);
extern "C" uint32_t __fastcall Op2Clone(uint32_t self, uint32_t, uint32_t dest, uint32_t a3) {
    uint32_t v = dest;
    if (!v) {
        v = EseAlloc(40);
        if (v) {
            reinterpret_cast<void* (__thiscall*)(uint32_t)>(EXE(0x009A4820))(v);
            *reinterpret_cast<uint32_t*>(v + 32) = 0;
            *reinterpret_cast<uint8_t*>(v + 36) = 0;
            *reinterpret_cast<void**>(v) = LookupClassVtable(0xE815C799u);
        }
    }
    if (!v) return 0;
    reinterpret_cast<uint32_t (__thiscall*)(uint32_t, uint32_t, uint32_t)>(EXE(0x007DAF20))(self, v, a3);
    *reinterpret_cast<uint8_t*>(v + 36) = *reinterpret_cast<uint8_t*>(self + 36);
    static int n = 0;
    if (n++ < 12)
        Log("[fxloop] CLONE op2 %08x -> %08x mode=%u keepRunning=%u", self, v,
            *reinterpret_cast<uint32_t*>(v + 32), *reinterpret_cast<uint8_t*>(v + 36));
    return v;
}

// Diagnostic: FXExecution::Execute (vtable 0xD89970 slot 13, PC sub_9D17F0 -> sub_9D0D50),
// logged only for FX_DLC_ShapeShifter_Loop (eab670e7). From sub_9D0D50: +0x58 mode (0 target
// object, 1 list, 2 no target, 3 entities matching +0x84), +0x5C target, +0x64 FXCommand (FX
// resource at +0x68), +0x94 spawned instance handle.
static const char* RtClassName(uint32_t obj);
static void FxlHandle(uint32_t h, uint32_t* obj, uint32_t* flags, uint32_t* uid) {
    *obj = *flags = *uid = 0;
    if (!h || IsBadReadPtr(reinterpret_cast<void*>(h), 16)) return;
    *obj = *reinterpret_cast<uint32_t*>(h);
    *flags = *reinterpret_cast<uint32_t*>(h + 8);
    *uid = *reinterpret_cast<uint32_t*>(h + 12);
}
extern "C" uint32_t __fastcall FxlExecExecute(uint32_t self, uint32_t) {
    uint32_t fxObj = 0, fxFl = 0, fxUid = 0;
    __try { FxlHandle(*reinterpret_cast<uint32_t*>(self + 0x68), &fxObj, &fxFl, &fxUid); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    const bool watch = (fxUid == 0xEAB670E7u);
    uint32_t before = 0;
    if (watch) {
        __try {
            const uint32_t mode = *reinterpret_cast<uint32_t*>(self + 0x58);
            const uint32_t tgt  = *reinterpret_cast<uint32_t*>(self + 0x5C);
            before = *reinterpret_cast<uint32_t*>(self + 0x94);
            const uint8_t* d = reinterpret_cast<uint8_t*>(self + 0x84);
            Log("[fxexec] ShapeShifter_Loop EXECUTE exec=%08x mode=%u target=%08x (%s) fx handle obj=%08x flags=%08x "
                "desc=%02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x t=%lu",
                self, mode, tgt, tgt ? RtClassName(tgt) : "-", fxObj, fxFl,
                d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], d[8], d[9], d[10], d[11], d[12], d[13], d[14], d[15],
                GetTickCount());
        } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[fxexec] pre-log faulted"); }
        // The FX resource's entity list as sub_9CFE30 walks it (+12 array, +16 & 0x3FFF count).
        // FXTargetEntity (vtable 0xD8A3F8) holds its operator at +20.
        __try {
            if (fxObj && !IsBadReadPtr(reinterpret_cast<void*>(fxObj), 20)) {
                const uint32_t arr = *reinterpret_cast<uint32_t*>(fxObj + 12);
                const uint32_t cnt = *reinterpret_cast<uint32_t*>(fxObj + 16) & 0x3FFF;
                Log("[fxexec]   FX obj=%08x vt=%08x entities=%u arr=%08x", fxObj,
                    *reinterpret_cast<uint32_t*>(fxObj), cnt, arr);
                for (uint32_t i = 0; i < cnt && i < 24 && arr; ++i) {
                    uint32_t e = *reinterpret_cast<uint32_t*>(arr + 4 * i);
                    if (!e || IsBadReadPtr(reinterpret_cast<void*>(e), 24)) { Log("[fxexec]    [%u] %08x (unreadable)", i, e); continue; }
                    uint32_t w0 = *reinterpret_cast<uint32_t*>(e), w8 = *reinterpret_cast<uint32_t*>(e + 8);
                    uint32_t o = e;
                    if (w0 != EXE(0x00D8A3F8) && (w8 & 0x10000000u) && w0 && !IsBadReadPtr(reinterpret_cast<void*>(w0), 24))
                        o = w0;   // a handle: +0 object, +8 flags
                    const uint32_t vt = *reinterpret_cast<uint32_t*>(o);
                    if (vt == EXE(0x00D8A3F8)) {
                        const uint32_t op = *reinterpret_cast<uint32_t*>(o + 20);
                        uint32_t opVt = 0;
                        if (op && !IsBadReadPtr(reinterpret_cast<void*>(op), 40)) opVt = *reinterpret_cast<uint32_t*>(op);
                        Log("[fxexec]    [%u] %08x -> obj %08x FXTargetEntity operator=%08x vt=%08x %s mode=%u byte+36=%u",
                            i, e, o, op, opVt, FxlIsOp2(op) ? "OP2" : "(not op2)",
                            opVt ? *reinterpret_cast<uint32_t*>(op + 32) : 0, opVt ? *reinterpret_cast<uint8_t*>(op + 36) : 0);
                    } else {
                        Log("[fxexec]    [%u] %08x -> obj %08x vt=%08x %s", i, e, o, vt, RtClassName(o));
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[fxexec] entity walk faulted"); }
    }
    const uint32_t r = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(EXE(0x009D17F0))(self);
    if (watch) {
        __try {
            uint32_t iObj = 0, iFl = 0, iUid = 0;
            const uint32_t h = *reinterpret_cast<uint32_t*>(self + 0x94);
            FxlHandle(h, &iObj, &iFl, &iUid);
            Log("[fxexec] ShapeShifter_Loop result handle %08x (was %08x) -> instance obj=%08x flags=%08x %s",
                h, before, iObj, iFl, (iFl & 0x10000000u) && iObj ? RtClassName(iObj) : "(none)");
        } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[fxexec] post-log faulted"); }
    }
    return r;
}

static void FxLoopTraceInstall(void** op2Vt) {
    if (!op2Vt || g_fxl_op2Vt) return;
    uint32_t* inst = reinterpret_cast<uint32_t*>(EXE(0x00D8A3F8));
    if (reinterpret_cast<uintptr_t>(op2Vt[16]) != EXE(0x007E2EC0) || inst[0] != EXE(0x009A41F0) || inst[16] != EXE(0x0096A8C0)) {
        Log("[fxloop] trace NOT installed: unexpected slots (op2[16]=%p inst[0]=%08x inst[16]=%08x)",
            op2Vt[16], inst[0], inst[16]);
        return;
    }
    g_fxl_op2Vt = op2Vt;
    op2Vt[16] = reinterpret_cast<void*>(&FxlOp2GetTarget);
    DWORD old;
    if (VirtualProtect(inst, 68, PAGE_READWRITE, &old)) {
        inst[0]  = reinterpret_cast<uint32_t>(&FxlInstDtor);
        inst[16] = reinterpret_cast<uint32_t>(&FxlInstHasTarget);
        VirtualProtect(inst, 68, old, &old);
    }
    Log("[fxloop] read-only trace installed: FXPopTargetEntityOperator2 GetTarget + target-instance HasTarget/dtor");
    uint32_t* retailOpVt = reinterpret_cast<uint32_t*>(EXE(0x00D6BD30));
    if (retailOpVt[16] == EXE(0x007E2EC0) && VirtualProtect(retailOpVt + 16, 4, PAGE_READWRITE, &old)) {
        retailOpVt[16] = reinterpret_cast<uint32_t>(&FxcRetailGetTarget);
        VirtualProtect(retailOpVt + 16, 4, old, &old);
        Log("[fxcmp] read-only comparison counters installed (retail + DLC target operators, 5 s summaries)");
    } else {
        Log("[fxcmp] retail operator slot 16 unexpected (%08x) -- counters not installed", retailOpVt[16]);
    }
    uint32_t* execVt = reinterpret_cast<uint32_t*>(EXE(0x00D89970));
    if (execVt[13] == EXE(0x009D17F0) && VirtualProtect(execVt + 13, 4, PAGE_READWRITE, &old)) {
        execVt[13] = reinterpret_cast<uint32_t>(&FxlExecExecute);
        VirtualProtect(execVt + 13, 4, old, &old);
        Log("[fxexec] read-only FXExecution::Execute trace installed (logs FX_DLC_ShapeShifter_Loop only)");
    } else {
        Log("[fxexec] FXExecution slot 13 unexpected (%08x) -- not installed", execVt[13]);
    }
}

// FX instance "no target" test with KeepRunningWhenNoTarget. Port of X360 sub_823FAC48.
//
// PC sub_977ED0 (called only by the FX manager update sub_9B9CC0, which kills the instance when it
// returns true) lacks one call: console asks the operator's slot 18, KeepRunningWhenNoTarget,
// before a null GetTarget marks the instance target-less. PC's operator vtable stops at slot 17.
// Without it, FX_DLC_ShapeShifter_Loop dies when the Warrior is released during the shapeshift.
// Slot 18 on X360: base operator returns 0; FXPopTargetEntityOperator2 returns byte +0x24.
static bool FxOpKeepRunningWhenNoTarget(uint32_t op) {
    void* op2Vt = LookupClassVtable(0xE815C799u);
    return op2Vt && *reinterpret_cast<void**>(op) == op2Vt && *reinterpret_cast<uint8_t*>(op + 36) != 0;
}
static bool FxIsA(uint32_t obj, uintptr_t descCell) {
    const uint32_t d = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(
        (*reinterpret_cast<uint32_t**>(obj))[5])(obj);                     // vt[5] = class descriptor
    uint8_t* want = *reinterpret_cast<uint8_t**>(descCell);
    const uint16_t lo = *reinterpret_cast<uint16_t*>(d + 100), hi = *reinterpret_cast<uint16_t*>(d + 102);
    return lo >= *reinterpret_cast<uint16_t*>(want + 100) && hi <= *reinterpret_cast<uint16_t*>(want + 102);
}
extern "C" int __fastcall FxInstanceNoTarget(uint32_t self, uint32_t /*edx*/) {
    bool allHaveTarget = true;
    const uint32_t count = *reinterpret_cast<uint32_t*>(self + 176) & 0x3FFF;
    const uint32_t arr   = *reinterpret_cast<uint32_t*>(self + 172);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t ent = *reinterpret_cast<uint32_t*>(arr + 32 * i + 4);
        if (!ent || !FxIsA(ent, EXE(0x00EB8830))) continue;                   // FXTargetEntity
        const uint32_t op = *reinterpret_cast<uint32_t*>(ent + 20);
        if (!op || !FxIsA(op, EXE(0x00EB8838))) continue;                     // FXTargetEntityOperator
        const uint32_t* vt = *reinterpret_cast<uint32_t**>(op);
        if (!reinterpret_cast<bool (__thiscall*)(uint32_t)>(vt[17])(op)) continue;
        if (FxOpKeepRunningWhenNoTarget(op)) continue;                   // X360 vt[18]
        uint32_t target = 0;
        reinterpret_cast<void (__thiscall*)(uint32_t, uint32_t*)>(vt[16])(op, &target);
        if (!target) allHaveTarget = false;
    }
    const uint32_t* h = *reinterpret_cast<uint32_t**>(self + 12);
    const bool orphan = (*reinterpret_cast<uint8_t*>(self + 180) & 0x10) &&
                        (!(h[2] & 0x10000000u) || !h[0]);
    return (orphan || !allHaveTarget) ? 1 : 0;
}
static void PatchFxKeepRunning() {
    static const uint8_t want[5] = { 0x83, 0xEC, 0x0C, 0x53, 0x57 };   // sub esp,0Ch; push ebx; push edi
    uint8_t* p = reinterpret_cast<uint8_t*>(EXE(0x00977ED0));
    if (memcmp(p, want, 5) != 0) {
        Log("[fxkeep] unexpected bytes at 00977ED0 -- KeepRunningWhenNoTarget port NOT installed");
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&FxInstanceNoTarget) - (EXE(0x00977ED0) + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, old, &old);
    Log("[fxkeep] sub_977ED0 -> X360 sub_823FAC48 port (FX kept alive while a KeepRunningWhenNoTarget operator has no target)");
}
