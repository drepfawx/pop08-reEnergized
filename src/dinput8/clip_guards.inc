extern "C" void __cdecl LogNullEntityClip(uint32_t self, uint32_t arr) {
    static int n = 0;
    if (n++ >= 12) return;
    uint32_t vt = (self && !IsBadReadPtr(reinterpret_cast<void*>(self), 4))
                    ? *reinterpret_cast<uint32_t*>(self) : 0;
    Log("[clip] SendEventClip %08x has a NULL Entity ref (+112) -- skipping instead of crashing",
        self);
    Log("[clip]   vtable=%08x  a2(EventInfo DArray @+116)=%08x", vt, arr);
    if (self && !IsBadReadPtr(reinterpret_cast<void*>(self), 136)) {
        uint32_t* q = reinterpret_cast<uint32_t*>(self);
        for (int w = 0; w < 34; w += 4)
            Log("[clip]   +%3d: %08x %08x %08x %08x", w * 4, q[w], q[w+1], q[w+2], q[w+3]);
    }
}

__declspec(naked) void SendEventClipGuard() {
    __asm {
        pushad
        pushfd
        mov  eax, [ecx+0x70]
        test eax, eax
        jnz  ok
        mov  eax, [esp+40]          // a2, the caller's arg_0 (pushad+pushfd = 36, +4 ret)
        push eax
        push ecx
        call LogNullEntityClip
        add  esp, 8
        popfd
        popad
        jmp  [g_resumeSecSkip]
ok:
        popfd
        popad
        mov  eax, [ecx+0x70]                        // displaced
        test dword ptr [eax+8], 0x10000000          // displaced -- must be last, 8B4CFA is jz
        jmp  [g_resumeSecOk]
    }
}

static void PatchSendEventClipGuard() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SEC_CHECK);
    static const uint8_t want[10] = { 0x8B,0x41,0x70, 0xF7,0x40,0x08,0x00,0x00,0x00,0x10 };
    if (memcmp(p, want, 10) != 0) {
        Log("[clip] guard: unexpected bytes at %08x -- not patching", ADDR_SEC_CHECK);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 10, PAGE_EXECUTE_READWRITE, &old)) {
        Log("[clip] guard: VirtualProtect failed: %lu", GetLastError()); return;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&SendEventClipGuard)
                                       - (ADDR_SEC_CHECK + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4);
    for (int i = 5; i < 10; ++i) p[i] = 0x90;
    VirtualProtect(p, 10, old, &old);
    Log("[clip] guard: SendEventClip NULL-Entity check installed at %08x", ADDR_SEC_CHECK);
}

// Diagnostic: sub_8B4C80 entry. __thiscall(this, a2), a2 a DArray (a2[0] element pointers, a2[1]
// packed count); the loop reads +4 and +12 of each element. Logs inputs that would fault it.
// Prologue, 8 bytes, none relative:
//     51              push ecx
//     8B 44 24 08     mov  eax,[esp+8]
//     89 0C 24        mov  [esp],ecx
static const uintptr_t ADDR_CLIPWALK = EXE(0x008B4C80);
static uintptr_t g_resumeClipWalk = ADDR_CLIPWALK + 8;

extern "C" void __cdecl LogClipWalk(uint32_t self, uint32_t a2) {
    static int n = 0;
    uint32_t vt = (self && !IsBadReadPtr(reinterpret_cast<void*>(self), 4))
                    ? *reinterpret_cast<uint32_t*>(self) : 0;
    uint32_t arr = 0, packed = 0, cnt = 0;
    if (a2 && !IsBadReadPtr(reinterpret_cast<void*>(a2), 8)) {
        arr    = *reinterpret_cast<uint32_t*>(a2);
        packed = *reinterpret_cast<uint32_t*>(a2 + 4);
        cnt    = packed & 0x3FFF;
    }
    // a bogus element, a count with no array, or a `this` that is not a SendEventClip
    bool bad = (cnt && !arr) || cnt > 4096 || vt != EXE(0x00D7D580);
    uint32_t elems[6] = {0,0,0,0,0,0};
    int shown = 0;
    if (arr && cnt && !IsBadReadPtr(reinterpret_cast<void*>(arr), (cnt > 6 ? 6 : cnt) * 4)) {
        for (uint32_t i = 0; i < cnt && i < 6; ++i) {
            elems[i] = *reinterpret_cast<uint32_t*>(arr + 4 * i);
            ++shown;
            // an element the loop will dereference at +4 and +12
            if (elems[i] && (elems[i] < 0x00010000u ||
                             IsBadReadPtr(reinterpret_cast<void*>(elems[i]), 16)))
                bad = true;
        }
    } else if (cnt) {
        bad = true;
    }
    if (!bad && n >= 20) return;
    ++n;
    Log("[walk] sub_8B4C80 this=%08x vt=%08x  a2=%08x arr=%08x packed=%08x cnt=%u%s",
        self, vt, a2, arr, packed, cnt, bad ? "   <== BAD" : "");
    for (int i = 0; i < shown; ++i) {
        uint32_t e = elems[i];
        uint32_t evt = (e && !IsBadReadPtr(reinterpret_cast<void*>(e), 4))
                         ? *reinterpret_cast<uint32_t*>(e) : 0;
        uint32_t f4 = 0, f12 = 0;
        if (e && !IsBadReadPtr(reinterpret_cast<void*>(e), 16)) {
            f4  = *reinterpret_cast<uint32_t*>(e + 4);
            f12 = *reinterpret_cast<uint32_t*>(e + 12);
        }
        Log("[walk]    elem[%d]=%08x vt=%08x  +4=%08x +12=%08x%s", i, e, evt, f4, f12,
            (e && (e < 0x00010000u || IsBadReadPtr(reinterpret_cast<void*>(e), 16)))
                ? "   <== unusable" : "");
    }
    if (self && !IsBadReadPtr(reinterpret_cast<void*>(self), 136)) {
        uint32_t* q = reinterpret_cast<uint32_t*>(self);
        Log("[walk]    this+104..+124: %08x %08x %08x %08x %08x %08x",
            q[26], q[27], q[28], q[29], q[30], q[31]);
    }
}

__declspec(naked) void ClipWalkProbe() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+40]          // a2  (orig [esp+4]; pushad+pushfd = 36)
        push eax
        push ecx                    // this
        call LogClipWalk
        add  esp, 8
        popfd
        popad
        push ecx                    // displaced
        mov  eax, [esp+8]           // displaced
        mov  [esp], ecx             // displaced
        jmp  [g_resumeClipWalk]
    }
}

static void PatchClipWalkProbe() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_CLIPWALK);
    static const uint8_t want[8] = { 0x51, 0x8B,0x44,0x24,0x08, 0x89,0x0C,0x24 };
    if (memcmp(p, want, 8) != 0) {
        Log("[walk] probe: unexpected bytes at %08x -- not patching", ADDR_CLIPWALK);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 8, PAGE_EXECUTE_READWRITE, &old)) {
        Log("[walk] probe: VirtualProtect failed: %lu", GetLastError()); return;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ClipWalkProbe)
                                       - (ADDR_CLIPWALK + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4);
    p[5] = 0x90; p[6] = 0x90; p[7] = 0x90;
    VirtualProtect(p, 8, old, &old);
    Log("[walk] probe: sub_8B4C80 entry probe installed at %08x", ADDR_CLIPWALK);
}

// Diagnostic: stack-balance probes on SendEventClip's dispatch. Every engine function on the path
// has a correct arity (sub_86B850 retn 4, sub_5423D0 retn 14h, sub_53B920 retn 8, sub_540DB0
// retn 18h, sub_538360 retn 0Ch, sub_53A4E0 retn 8), so an ESP shift comes from a virtual, i.e. a
// synthesized DLC vtable slot. Each wrapper re-issues the call, logs any ESP difference with the
// target class, and restores ESP; the innermost site fires first.
//   site 1  0x8B4CD8  call sub_86B850(item, arg)        per element
//   site 2  0x86B8E9  call sub_5423D0(target, ...)      slot 5 + reflective field lookup
//   site 3  0x86B8F9  call sub_53B920(list, &ref, 0)    reflective field set
//   site 4  0x86B86B  item->vt[21](&ref)
//   site 5  0x8B4D1D  target->vt[9](a, b, 0)
// DLC_LEAK_PROBE in the config disables it.
static uintptr_t g_resumeLeak4 = EXE(0x0086B86D);
static uintptr_t g_resumeLeak5 = EXE(0x008B4D1F);

static bool LeakIsExec(uint32_t a) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!a || !VirtualQuery(reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(a)), &mbi, sizeof(mbi)))
        return false;
    return mbi.State == MEM_COMMIT &&
           (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                           PAGE_EXECUTE_WRITECOPY)) != 0;
}

static const char* LeakClassName(uint32_t obj, uint32_t* vtOut, uint32_t* slotOut, uint32_t slotOff) {
    *vtOut = 0;
    if (slotOut) *slotOut = 0;
    const char* nm = "?";
    __try {
        if (!obj || IsBadReadPtr(reinterpret_cast<void*>(obj), 4)) return "<bad obj>";
        const uint32_t vt = *reinterpret_cast<uint32_t*>(obj);
        *vtOut = vt;
        if (!vt || IsBadReadPtr(reinterpret_cast<void*>(vt), 0x60)) return "<bad vt>";
        if (slotOut) *slotOut = *reinterpret_cast<uint32_t*>(vt + slotOff);
        const uint32_t fn = *reinterpret_cast<uint32_t*>(vt + 20);
        if (!LeakIsExec(fn)) return "<slot5 not code>";
        const uint32_t desc = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(fn)(obj);
        if (desc && !IsBadReadPtr(reinterpret_cast<void*>(desc + 0x20), 4)) {
            const char* c = *reinterpret_cast<const char**>(desc + 0x20);
            if (c && !IsBadStringPtrA(c, 64)) nm = c;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { nm = "<threw>"; }
    return nm;
}

extern "C" void __cdecl LogStackLeak(uint32_t site, int32_t delta, uint32_t a, uint32_t b) {
    static int n = 0;
    if (n >= 60) return;
    ++n;
    uint32_t vtA = 0, vtB = 0, slot = 0;
    switch (site) {
    case 1: {   // a = item (20-byte EventInfo entry), b = the pushed target
        uint32_t ref = 0;
        if (a && !IsBadReadPtr(reinterpret_cast<void*>(a), 20)) ref = *reinterpret_cast<uint32_t*>(a + 4);
        const char* nR = LeakClassName(ref, &vtA, &slot, 0x54);
        const char* nT = LeakClassName(b, &vtB, nullptr, 0);
        Log("[leak] site 1 sub_86B850: ESP off by %d  item=%08x item+4=%08x vt=%08x class=\"%s\" "
            "slot21=%08x | target=%08x vt=%08x class=\"%s\"", delta, a, ref, vtA, nR, slot, b, vtB, nT);
        break;
    }
    case 2: {   // a = target, b = accessor builder
        const char* nT = LeakClassName(a, &vtA, &slot, 20);
        Log("[leak] site 2 sub_5423D0: ESP off by %d  target=%08x vt=%08x class=\"%s\" slot5=%08x builder=%08x",
            delta, a, vtA, nT, slot, b);
        break;
    }
    case 3: {   // a = accessor list, b = &ref
        uint32_t arr = 0, cnt = 0;
        if (a && !IsBadReadPtr(reinterpret_cast<void*>(a), 8)) {
            arr = *reinterpret_cast<uint32_t*>(a);
            cnt = *reinterpret_cast<uint32_t*>(a + 4) & 0x3FFF;
        }
        Log("[leak] site 3 sub_53B920: ESP off by %d  list=%08x arr=%08x cnt=%u src=%08x",
            delta, a, arr, cnt, b);
        for (uint32_t i = 0; arr && i < cnt && i < 4; ++i) {
            const uint32_t e = arr + 28 * i;
            if (IsBadReadPtr(reinterpret_cast<void*>(e), 28)) break;
            const uint32_t* q = reinterpret_cast<uint32_t*>(e);
            Log("[leak]   entry[%u]: %08x %08x %08x %08x %08x %08x %08x", i, q[0], q[1], q[2], q[3], q[4], q[5], q[6]);
        }
        break;
    }
    case 4:
    case 5: {   // a = object, b = the function called
        const char* nO = LeakClassName(a, &vtA, nullptr, 0);
        Log("[leak] site %u %s: ESP off by %d  obj=%08x vt=%08x class=\"%s\" fn=%08x", site,
            site == 4 ? "item->vt[21]" : "target->vt[9]", delta, a, vtA, nO, b);
        break;
    }
    }
}

static const uintptr_t kExe86B850 = EXE(0x0086B850);
__declspec(naked) void Leak1_86B850() {
    __asm {
        push ebp
        mov  ebp, esp                   // [ebp+4] = 0x8B4CDD, [ebp+8] = arg
        push ecx                        // [ebp-4] = item
        push dword ptr [ebp+8]
        mov  eax, kExe86B850
        call eax
        lea  edx, [ebp-4]
        sub  edx, esp                   // > 0: callee popped too little
        jz   done
        lea  esp, [ebp-4]
        push dword ptr [ebp+8]
        push dword ptr [ebp-4]
        push edx
        push 1
        call LogStackLeak
    done:
        mov  esp, ebp
        pop  ebp
        retn 4
    }
}

static const uintptr_t kExe5423D0 = EXE(0x005423D0);
__declspec(naked) void Leak2_5423D0() {
    __asm {
        push ebp
        mov  ebp, esp                   // 5 args at [ebp+8..+24]
        push ecx                        // [ebp-4] = builder
        push dword ptr [ebp+24]
        push dword ptr [ebp+20]
        push dword ptr [ebp+16]
        push dword ptr [ebp+12]
        push dword ptr [ebp+8]
        mov  eax, kExe5423D0
        call eax
        lea  edx, [ebp-4]
        sub  edx, esp
        jz   done
        lea  esp, [ebp-4]
        push eax
        push dword ptr [ebp-4]
        push dword ptr [ebp+8]
        push edx
        push 2
        call LogStackLeak
        add  esp, 16
        pop  eax
    done:
        mov  esp, ebp
        pop  ebp
        retn 14h
    }
}

static const uintptr_t kExe53B920 = EXE(0x0053B920);
__declspec(naked) void Leak3_53B920() {
    __asm {
        push ebp
        mov  ebp, esp                   // 2 args at [ebp+8], [ebp+12]
        push ecx                        // [ebp-4] = list
        push dword ptr [ebp+12]
        push dword ptr [ebp+8]
        mov  eax, kExe53B920
        call eax
        lea  edx, [ebp-4]
        sub  edx, esp
        jz   done
        lea  esp, [ebp-4]
        push eax
        push dword ptr [ebp+8]
        push dword ptr [ebp-4]
        push edx
        push 3
        call LogStackLeak
        add  esp, 16
        pop  eax
    done:
        mov  esp, ebp
        pop  ebp
        retn 8
    }
}

// replaces 0x86B866 `lea edx,[esp+8] / push edx / call eax` (7 bytes); resumes at 0x86B86D
__declspec(naked) void Leak4_Slot21() {
    __asm {
        lea  edx, [esp+8]               // displaced: &var_14, the out-parameter
        push ebp
        mov  ebp, esp
        push ecx                        // [ebp-4] = obj
        push eax                        // [ebp-8] = fn
        push edx
        call eax
        lea  edx, [ebp-8]
        sub  edx, esp
        jz   done
        lea  esp, [ebp-8]
        push dword ptr [ebp-8]
        push dword ptr [ebp-4]
        push edx
        push 4
        call LogStackLeak
    done:
        mov  esp, ebp
        pop  ebp
        jmp  [g_resumeLeak4]
    }
}

// replaces 0x8B4D17 `mov eax,[edx+24h] / push ecx / mov ecx,ebx / call eax` (8 bytes); resumes at
// 0x8B4D1F. The two earlier pushes (0, eax) are already on the stack.
__declspec(naked) void Leak5_Slot9() {
    __asm {
        mov  eax, [edx+24h]             // displaced
        push ecx                        // displaced -- [esp] a1, [esp+4] a2, [esp+8] a3
        mov  ecx, ebx                   // displaced
        push ebp
        mov  ebp, esp
        push ecx                        // [ebp-4] = obj
        push eax                        // [ebp-8] = fn
        push dword ptr [ebp+12]
        push dword ptr [ebp+8]
        push dword ptr [ebp+4]
        call eax
        lea  edx, [ebp-8]
        sub  edx, esp
        jz   done
        lea  esp, [ebp-8]
        push dword ptr [ebp-8]
        push dword ptr [ebp-4]
        push edx
        push 5
        call LogStackLeak
    done:
        mov  esp, ebp
        pop  ebp
        add  esp, 12                    // a1..a3, as the callee's own cleanup
        jmp  [g_resumeLeak5]
    }
}

static bool LeakPatchCall(uintptr_t site, uintptr_t expectTarget, void* hook) {
    uint8_t* p = reinterpret_cast<uint8_t*>(site);
    int32_t rel = 0;
    memcpy(&rel, p + 1, 4);
    if (p[0] != 0xE8 || site + 5 + rel != expectTarget) {
        Log("[leak] probe: call at %08x is not `call %08x` -- not patching", site, expectTarget);
        return false;
    }
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    const int32_t nrel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
    memcpy(p + 1, &nrel, 4);
    VirtualProtect(p, 5, old, &old);
    return true;
}

static bool LeakPatchJmp(uintptr_t site, const uint8_t* want, size_t n, void* hook) {
    uint8_t* p = reinterpret_cast<uint8_t*>(site);
    if (memcmp(p, want, n) != 0) {
        Log("[leak] probe: unexpected bytes at %08x -- not patching", site);
        return false;
    }
    DWORD old;
    if (!VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    for (size_t i = 5; i < n; ++i) p[i] = 0x90;
    VirtualProtect(p, n, old, &old);
    return true;
}

// DLC per-difficulty weak states: the console's GoDuelData+96 branch.
//
// PC sub_7F0B90 (__thiscall(goal, weakStateType), retn 4) = X360 sub_826FF930 turns a
// WeakStateData record into live combat numbers:
//     goal+1884 = DamageMultiplier      goal+1888 = MinigameFactor
//     goal+1892/1893/1894 = !Disable{SpecialAbilities, ComplexAttacks, ModifierAttacks}
//     Duration -> sub_7EF330(4, dur, 1)
// (defaults 1.0 / 1.0 / 1 / 1 / 1 / 0.0 when no record matches). The builds differ in one line:
//     X360:  addon = *(GoDuelData + 96)                 // DuelDataAddon
//            list  = addon ? addon + 52*difficulty + 44 // GoalDifficultySettingsAddon[diff].WeakStates
//                          : GoDuelData + 100           // GoDuelData.WeakStateData
//     PC  :  list  = GoDuelData + 100
// PC's GoDuelData lacks the field (896 vs 900 bytes, other offsets identical), so DLC enemies keep
// the base game's weak states (damage multiplier, aura use while weak).
// DlcBehaviorAddonDeserialize already reads the GoDuelDataAddon into addon+40 (fixed[5] from +4,
// WeakStates DArray at element +40, matching `52*difficulty + 44`). The mapping is keyed on the
// goal's entity (goal+20, see sub_7F8190 -> sub_7CCC80).
// Mourning King data (difficulty 0..4): Type 1, Duration 3 s, DamageMultiplier
// 100 / 175 / 90 / 45 / 0, MinigameFactor 1 / 0.4 / 0.75 / 1 / 1.
enum : uint32_t {
    WS_GOAL_ENTITY    = 20,    // the goal's entity (sub_7F8190 passes it to sub_7CCC80)
    WS_GOAL_DUELDATA  = 24,    // GoDuelData
    WS_GOAL_DMGMULT   = 1884,  // DamageMultiplier  (X360 +1884 too -- this region does not shift)
    WS_GOAL_MINIGAME  = 1888,  // MinigameFactor
    WS_GOAL_ALLOW     = 1892,  // !DisableSpecialAbilities, then !Complex, then !Modifier
    WS_GD_WEAKSTATES  = 100,   // GoDuelData.WeakStateData DArray {data, packed}, count at +104
    WS_BHV_ADDON      = 40,    // DLCBehaviorAddon.DuelDataAddon
    WS_ADDON_ARRAY    = 4,     // GoDuelDataAddon.DifficultySettings[0]
    WS_GDSA_STRIDE    = 52,    // sizeof(GoalDifficultySettingsAddon)
    WS_GDSA_WEAK      = 40,    // GoalDifficultySettingsAddon.GoalWeakStates DArray
    WS_DIFFICULTY_OFF = 2176,  // *(*0x00F38130 + 0x880) -- proven in sub_7DBE10's `imul 88h`
};
static const uintptr_t ADDR_WEAKSTATE_APPLY  = EXE(0x007F0B90);
static const uintptr_t ADDR_WEAKSTATE_NOTIFY = EXE(0x007EF330);   // __stdcall(type, duration, flag)
static const uintptr_t ADDR_GAME_GLOBALS_PTR = EXE(0x00F38130);

// one row per (DLCBehaviorAddon target, its GoDuelDataAddon); `entity` filled lazily when the
// uid first resolves

// the entity the DuelPack swap ran on; the addon's target uid resolves to a different object
// than the one that fights
struct WeakStateApplied { void* entity; uint8_t* addon; };
static WeakStateApplied g_wsApplied[16];
static int              g_wsAppliedN = 0;

static void WeakStateNoteTarget(void* entity, uint8_t* behaviorAddon) {
    if (!entity || !behaviorAddon || g_wsAppliedN >= 16) return;
    uint8_t* addon = nullptr;
    __try { addon = *reinterpret_cast<uint8_t**>(behaviorAddon + WS_BHV_ADDON); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!addon || IsBadReadPtr(addon, WS_ADDON_ARRAY + 5 * WS_GDSA_STRIDE)) return;
    for (int i = 0; i < g_wsAppliedN; ++i)
        if (g_wsApplied[i].entity == entity && g_wsApplied[i].addon == addon) return;
    g_wsApplied[g_wsAppliedN].entity = entity;
    g_wsApplied[g_wsAppliedN].addon  = addon;
    ++g_wsAppliedN;
    Log("[weak] entity %p carries GoDuelDataAddon %p (from DLCBehaviorAddon %p)",
        entity, addon, behaviorAddon);
}
