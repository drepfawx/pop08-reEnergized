// A DLCBehaviorAddon targets actor TEMPLATES (the Mourning King's is 8df08066 "ACT_King_Cor"),
// not the spawned entity, so the goal's entity never matches the target uid. The DuelPack does
// carry over: the swapped-in NewDuelPack is inherited by everything spawned from the template, so
// the entity's pack uid (FindCharacterBehavior -> Data -> DuelPack -> +12) identifies the addon.
static uint32_t WeakStateEntityPackUid(void* entity) {
    uint32_t bhv = FindCharacterBehavior(reinterpret_cast<uint32_t>(entity));
    if (!bhv) return 0;
    const BhvDataOff* bd = LookupBhv(g_lastBhvHash);
    if (!bd) return 0;
    uint32_t slot = bhv + bd->off + OFF_CBD_DUELPACK;
    if (IsBadReadPtr(reinterpret_cast<void*>(slot), 4)) return 0;
    uint32_t ref = *reinterpret_cast<uint32_t*>(slot);
    if (!ref || IsBadReadPtr(reinterpret_cast<void*>(ref), 16)) return 0;
    return *reinterpret_cast<uint32_t*>(ref + 12);
}

static uint8_t* WeakStateAddonFor(void* entity) {
    if (!entity) return nullptr;
    for (int i = 0; i < g_wsAppliedN; ++i)
        if (g_wsApplied[i].entity == entity) return g_wsApplied[i].addon;

    uint32_t packUid = 0;
    __try { packUid = WeakStateEntityPackUid(entity); }
    __except (EXCEPTION_EXECUTE_HANDLER) { packUid = 0; }
    if (!packUid) return nullptr;

    for (int a = 0; a < g_bhvAddonN; ++a) {
        uint8_t* o = g_bhvAddons[a];
        if (!o || IsBadReadPtr(o, 48)) continue;
        uint32_t packSlot = *reinterpret_cast<uint32_t*>(o + 36);
        if (!packSlot || IsBadReadPtr(reinterpret_cast<void*>(packSlot), 16)) continue;
        if (*reinterpret_cast<uint32_t*>(packSlot + 12) != packUid) continue;
        uint8_t* addon = *reinterpret_cast<uint8_t**>(o + WS_BHV_ADDON);
        if (!addon || IsBadReadPtr(addon, WS_ADDON_ARRAY + 5 * WS_GDSA_STRIDE)) {
            static int gripe = 0;
            if (gripe++ < 4)
                Log("[weak] entity %p uses pack %08x (addon#%d) but that addon carries no "
                    "GoDuelDataAddon -- base-game weak states kept", entity, packUid, a);
            return nullptr;
        }
        if (g_wsAppliedN < 16) {
            g_wsApplied[g_wsAppliedN].entity = entity;
            g_wsApplied[g_wsAppliedN].addon  = addon;
            ++g_wsAppliedN;
        }
        Log("[weak] entity %p uses DuelPack %08x -> addon#%d GoDuelDataAddon %p",
            entity, packUid, a, addon);
        return addon;
    }
    static int gripe2 = 0;
    if (gripe2++ < 6)
        Log("[weak] entity %p uses DuelPack %08x -- no DLCBehaviorAddon owns that pack",
            entity, packUid);
    return nullptr;
}

// shapeshift.dll host call (ABI 2): the entity's GoDuelDataAddon, for the revert timer.
static uint8_t* __cdecl SsDuelAddonFor(uint32_t entity) {
    return WeakStateAddonFor(reinterpret_cast<void*>(entity));
}

static uint32_t WeakStateDifficulty() {
    uint32_t g = *reinterpret_cast<uint32_t*>(ADDR_GAME_GLOBALS_PTR);
    if (!g || IsBadReadPtr(reinterpret_cast<void*>(g + WS_DIFFICULTY_OFF), 4)) return 0xFFFFFFFFu;
    uint32_t d = *reinterpret_cast<uint32_t*>(g + WS_DIFFICULTY_OFF);
    return (d < 5) ? d : 0xFFFFFFFFu;
}

// Replacement for sub_7F0B90 (X360 sub_826FF930). Only the weak-state list choice differs from
// retail: the addon's per-difficulty list when the entity has one, otherwise GoDuelData+100.
extern "C" void __fastcall DlcWeakStateApply(void* self, void* /*edx*/, int type) {
    uint8_t* goal  = reinterpret_cast<uint8_t*>(self);
    uint8_t* found = nullptr;
    float    dur   = 0.0f;
    __try {
        uint8_t* duelData = *reinterpret_cast<uint8_t**>(goal + WS_GOAL_DUELDATA);
        uint8_t* addon    = WeakStateAddonFor(*reinterpret_cast<void**>(goal + WS_GOAL_ENTITY));
        uint32_t diff     = addon ? WeakStateDifficulty() : 0xFFFFFFFFu;
        uint32_t* list    = nullptr;
        if (addon && diff != 0xFFFFFFFFu)
            list = reinterpret_cast<uint32_t*>(addon + WS_ADDON_ARRAY + WS_GDSA_STRIDE * diff
                                               + WS_GDSA_WEAK);
        else if (duelData)
            list = reinterpret_cast<uint32_t*>(duelData + WS_GD_WEAKSTATES);

        if (list && !IsBadReadPtr(list, 8)) {
            uint32_t** data = reinterpret_cast<uint32_t**>(list[0]);
            uint32_t   n    = list[1] & 0x3FFF;
            if (data && n && n <= 256 && !IsBadReadPtr(data, n * 4)) {
                for (uint32_t i = 0; i < n; ++i) {
                    uint32_t* e = data[i];
                    if (!e || IsBadReadPtr(e, 24)) continue;
                    if (static_cast<int>(e[1]) == type) { found = reinterpret_cast<uint8_t*>(e); break; }
                }
            }
        }

        static int s_calls = 0;
        if (s_calls < 16) {
            ++s_calls;
            void* ent = *reinterpret_cast<void**>(goal + WS_GOAL_ENTITY);
            uint32_t cnt = (list && !IsBadReadPtr(list, 8)) ? (list[1] & 0x3FFF) : 0xFFFFFFFFu;
            Log("[weak] call#%d goal=%p entity=%p type=%d duelData=%p addon=%p diff=%u "
                "listCount=%d", s_calls, goal, ent, type, duelData, addon, diff,
                static_cast<int>(cnt));
            if (list && !IsBadReadPtr(list, 8)) {
                uint32_t** d2 = reinterpret_cast<uint32_t**>(list[0]);
                uint32_t   n2 = list[1] & 0x3FFF;
                for (uint32_t i = 0; d2 && i < n2 && i < 8; ++i) {
                    uint32_t* e2 = d2[i];
                    if (!e2 || IsBadReadPtr(e2, 24)) continue;
                    Log("[weak]    [%u] Type=%d Duration=%.3f DamageMultiplier=%.3f "
                        "Minigame=%.3f disable=%d/%d/%d", i, e2[1],
                        *reinterpret_cast<float*>(e2 + 2), *reinterpret_cast<float*>(e2 + 3),
                        *reinterpret_cast<float*>(e2 + 4),
                        *(reinterpret_cast<uint8_t*>(e2) + 20),
                        *(reinterpret_cast<uint8_t*>(e2) + 21),
                        *(reinterpret_cast<uint8_t*>(e2) + 22));
                }
            }
        }

        *reinterpret_cast<float*>(goal + WS_GOAL_DMGMULT)  = 1.0f;
        *reinterpret_cast<float*>(goal + WS_GOAL_MINIGAME) = 1.0f;
        goal[WS_GOAL_ALLOW]     = 1;
        goal[WS_GOAL_ALLOW + 1] = 1;
        goal[WS_GOAL_ALLOW + 2] = 1;
        if (found) {
            *reinterpret_cast<float*>(goal + WS_GOAL_DMGMULT)  = *reinterpret_cast<float*>(found + 12);
            *reinterpret_cast<float*>(goal + WS_GOAL_MINIGAME) = *reinterpret_cast<float*>(found + 16);
            goal[WS_GOAL_ALLOW]     = (found[20] == 0) ? 1 : 0;
            goal[WS_GOAL_ALLOW + 1] = (found[21] == 0) ? 1 : 0;
            goal[WS_GOAL_ALLOW + 2] = (found[22] == 0) ? 1 : 0;
            dur = *reinterpret_cast<float*>(found + 8);
            if (addon) {
                static uint8_t* s_last = nullptr;
                if (found != s_last) {
                    s_last = found;
                    Log("[weak] DLC weak state type=%d diff=%u: DamageMultiplier=%.3f Minigame=%.3f "
                        "Duration=%.3f allowSpecial=%d allowComplex=%d allowModifier=%d",
                        type, WeakStateDifficulty(),
                        *reinterpret_cast<float*>(found + 12), *reinterpret_cast<float*>(found + 16),
                        dur, goal[WS_GOAL_ALLOW], goal[WS_GOAL_ALLOW + 1], goal[WS_GOAL_ALLOW + 2]);
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[weak] DlcWeakStateApply faulted (goal=%p type=%d) -- weak state left at defaults",
            self, type);
    }
    // sub_7EF330 is __thiscall on the goal (mov esi, ecx). The `push ecx` before the call in retail
    // only reserves the slot the float is stored into.
    typedef void (__thiscall *NpcStateFn)(void* self, int state, float dur, int flag);
    reinterpret_cast<NpcStateFn>(ADDR_WEAKSTATE_NOTIFY)(self, 4, dur, 1);
}

static void PatchDuelWeakStateAddon() {
    // push esi / mov esi,[ecx+18h] / xor edx,edx / xor eax,eax. The first jump target inside the
    // function is +0x20, so the bytes after the jmp can be padded.
    static const uint8_t want[8] = { 0x56, 0x8B, 0x71, 0x18, 0x33, 0xD2, 0x33, 0xC0 };
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_WEAKSTATE_APPLY);
    if (memcmp(p, want, sizeof(want)) != 0) {
        Log("[weak] sub_7F0B90 does not start with the expected bytes -- NOT patching");
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, sizeof(want), PAGE_EXECUTE_READWRITE, &old)) {
        Log("[weak] VirtualProtect failed on sub_7F0B90 -- NOT patching");
        return;
    }
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&DlcWeakStateApply)
                                             - (ADDR_WEAKSTATE_APPLY + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    for (size_t i = 5; i < sizeof(want); ++i) p[i] = 0x90;
    VirtualProtect(p, sizeof(want), old, &old);
    Log("[weak] sub_7F0B90 -> DlcWeakStateApply: DLC per-difficulty weak states restored "
        "(console GoDuelData+96 branch)");
}

static void PatchStackLeakProbes() {
    static const uint8_t want4[7] = { 0x8D,0x54,0x24,0x08, 0x52, 0xFF,0xD0 };
    static const uint8_t want5[8] = { 0x8B,0x42,0x24, 0x51, 0x8B,0xCB, 0xFF,0xD0 };
    const bool s1 = LeakPatchCall(EXE(0x008B4CD8), EXE(0x0086B850), &Leak1_86B850);
    const bool s2 = LeakPatchCall(EXE(0x0086B8E9), EXE(0x005423D0), &Leak2_5423D0);
    const bool s3 = LeakPatchCall(EXE(0x0086B8F9), EXE(0x0053B920), &Leak3_53B920);
    const bool s4 = LeakPatchJmp(EXE(0x0086B866), want4, 7, &Leak4_Slot21);
    const bool s5 = LeakPatchJmp(EXE(0x008B4D17), want5, 8, &Leak5_Slot9);
    Log("[leak] probe: stack-balance probes installed: site1=%d site2=%d site3=%d site4=%d site5=%d",
        s1, s2, s3, s4, s5);
}

// Clip list probe, sub_885D10: the loop that calls sub_87E920 on each clip.
//
// sub_87E920 reads +80..+112 and calls slots 21 and 27, so every element must be a full Clip. A
// 36-byte list node (vtable 0xD767BC / 0xD80808) in the array reaches sub_8B4D50 through slot 21
// and is read as a SendEventClip. This logs any element whose vtable isn't a Clip vtable.
//
// Prologue (7 bytes, no relative operands): 53 55 8B D9 8B 43 14.
static const uintptr_t ADDR_CLIPLIST = EXE(0x00885D10);
static uintptr_t g_resumeClipList = ADDR_CLIPLIST + 7;

extern "C" void __cdecl LogClipList(uint32_t self) {
    static int n = 0;
    if (!self || IsBadReadPtr(reinterpret_cast<void*>(self), 32)) return;
    uint32_t arr = *reinterpret_cast<uint32_t*>(self + 24);
    uint32_t cnt = (*reinterpret_cast<uint32_t*>(self + 28)) & 0x3FFF;
    if (!arr || !cnt || cnt > 512 || IsBadReadPtr(reinterpret_cast<void*>(arr), cnt * 4)) return;

    bool bad = false;
    for (uint32_t i = 0; i < cnt; ++i) {
        uint32_t e = *reinterpret_cast<uint32_t*>(arr + 4 * i);
        if (!e || IsBadReadPtr(reinterpret_cast<void*>(e), 4)) { bad = true; break; }
        uint32_t evt = *reinterpret_cast<uint32_t*>(e);
        if (evt == EXE(0x00D767BC) || evt == EXE(0x00D80808)) { bad = true; break; }
        if (evt < 0x00C00000u || evt > 0x00F50000u)   { bad = true; break; }
    }
    if (!bad && n >= 10) return;
    ++n;
    Log("[list] sub_885D10 this=%08x  clips arr=%08x cnt=%u%s", self, arr, cnt,
        bad ? "   <== CONTAINS A NON-CLIP" : "");
    for (uint32_t i = 0; i < cnt && i < 24; ++i) {
        uint32_t e = *reinterpret_cast<uint32_t*>(arr + 4 * i);
        uint32_t evt = (e && !IsBadReadPtr(reinterpret_cast<void*>(e), 4))
                         ? *reinterpret_cast<uint32_t*>(e) : 0;
        const char* what = "";
        if (evt == EXE(0x00D7D580))      what = "  SendEventClip";
        else if (evt == EXE(0x00D767BC)) what = "  <== 36-byte node (NOT a clip)";
        else if (evt == EXE(0x00D80808)) what = "  <== 36-byte node (NOT a clip)";
        else if (!evt)               what = "  <== unreadable";
        Log("[list]    [%2u] obj=%08x vt=%08x%s", i, e, evt, what);
    }
}

__declspec(naked) void ClipListProbe() {
    __asm {
        pushad
        pushfd
        push ecx                    // this
        call LogClipList
        add  esp, 4
        popfd
        popad
        push ebx                    // displaced
        push ebp                    // displaced
        mov  ebx, ecx               // displaced
        mov  eax, [ebx+0x14]        // displaced
        jmp  [g_resumeClipList]
    }
}

static void PatchClipListProbe() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_CLIPLIST);
    static const uint8_t want[7] = { 0x53, 0x55, 0x8B,0xD9, 0x8B,0x43,0x14 };
    if (memcmp(p, want, 7) != 0) {
        Log("[list] probe: unexpected bytes at %08x -- not patching", ADDR_CLIPLIST);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 7, PAGE_EXECUTE_READWRITE, &old)) {
        Log("[list] probe: VirtualProtect failed: %lu", GetLastError()); return;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ClipListProbe)
                                       - (ADDR_CLIPLIST + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4);
    p[5] = 0x90; p[6] = 0x90;
    VirtualProtect(p, 7, old, &old);
    Log("[list] probe: sub_885D10 clip-list probe installed at %08x", ADDR_CLIPLIST);
}

// ---- DLC_DUEL_PROBE: read-only log of the Mourning King's duel events --------------------------
// sub_8290A0 is the duellist record's event handler (X360 sub_82742D28): __thiscall(record, event),
// event +0x14 type, +0x18 float, +0x1C subtype; record +20 = entity. Each event the MK record
// receives is logged with a few record fields; nothing is written.
static uint8_t* g_mkRecord = nullptr;
static const uintptr_t ADDR_DUEL_EVENT = EXE(0x008290A0);
static uintptr_t g_resumeDuelEvent = EXE(0x008290A6);

extern "C" void __cdecl DuelEventProbe(uint8_t* rec, uint8_t* ev) {
    __try {
        if (!rec || !ev || IsBadReadPtr(rec, 2048) || IsBadReadPtr(ev, 0x20)) return;
        void* entity = *reinterpret_cast<void**>(rec + 20);
        static void* s_mkEntity = nullptr;
        static void* s_otherEntity[8] = {};
        if (entity != s_mkEntity) {
            for (void* o : s_otherEntity) if (o == entity) return;
            if (WeakStateEntityPackUid(entity) != UID_MK_DUELPACK) {
                static int n = 0;
                s_otherEntity[n++ & 7] = entity;
                return;
            }
            s_mkEntity = entity;
            Log("[mkprobe] Mourning King record %p entity %p", rec, entity);
        }
        if (g_mkRecord != rec) {
            g_mkRecord = rec;
        }
        const uint8_t* action = *reinterpret_cast<uint8_t**>(rec + 60);
        const int actionType = action && !IsBadReadPtr(action, 12) ? *reinterpret_cast<const int*>(action + 8) : -1;
        // current/max health: the heal check's own accessor (PC sub_7D35D0): fightMgr->sub_7CCC80(entity, 1)
        // +596 -> vt[2] current, vt[4] max (getters only)
        int hp = -1, hpMax = -1;
        __try {
            typedef uint8_t* (__thiscall* FindDuellistFn)(void* fm, void* ent, int which);
            void* fm = *reinterpret_cast<void**>(EXE(0x00F38130));
            uint8_t* d = fm ? reinterpret_cast<FindDuellistFn>(EXE(0x007CCC80))(fm, entity, 1) : nullptr;
            uint8_t* h = d && !IsBadReadPtr(d + 596, 4) ? *reinterpret_cast<uint8_t**>(d + 596) : nullptr;
            if (h && !IsBadReadPtr(h, 4)) {
                void** vt = *reinterpret_cast<void***>(h);
                hp = reinterpret_cast<int (__thiscall*)(void*)>(vt[2])(h);
                hpMax = reinterpret_cast<int (__thiscall*)(void*)>(vt[4])(h);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        // the reaction the hit-reaction roll picked (PC sub_7EF7E0 writes fightMgr+2048, X360 +2864):
        // 0..3, 2 = switch state (e.g. raise the tentacle aura)
        int reaction = -1;
        __try { const uint8_t* fm = *reinterpret_cast<uint8_t**>(EXE(0x00F38130)); if (fm) reaction = *reinterpret_cast<const int*>(fm + 2048); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
        Log("[mkprobe]   health %d / %d | reaction roll %d", hp, hpMax, reaction);
        // +1580 state, +1584 queued state, +1596 its duration, +1595 queued-lock, +1632.. state timer
        // (start/end ticks), +1884 DamageMultiplier, +1892..1894 abilities/complex/modifier allowed
        const uint32_t* tm = reinterpret_cast<const uint32_t*>(rec + 1632);
        Log("[mkprobe] t=%lu event %d sub %d f=%.3f | state %d queued %d (%.2fs lock %u) timer %u..%u | "
            "action %p type %d step %d | dmg %.1f allow abil %u cx %u mod %u | 1368=%u 1504=%u 1512=%u",
            GetTickCount(), *reinterpret_cast<int*>(ev + 0x14), *reinterpret_cast<int*>(ev + 0x1C),
            *reinterpret_cast<float*>(ev + 0x18), *reinterpret_cast<int*>(rec + 1580),
            *reinterpret_cast<int*>(rec + 1584), *reinterpret_cast<float*>(rec + 1596), rec[1595], tm[0], tm[2],
            action, actionType, *reinterpret_cast<int*>(rec + 944), *reinterpret_cast<float*>(rec + 1884),
            rec[1892], rec[1893], rec[1894], rec[1368], rec[1504], rec[1512]);

        // what holds the aura: the AI object (+948) and the current action object (+1528) with their
        // vtables and first fields, then every record dword that changed since the previous event
        uint8_t* ai  = *reinterpret_cast<uint8_t**>(rec + 948);
        uint8_t* act = *reinterpret_cast<uint8_t**>(rec + 1528);
        auto head = [](const uint8_t* o) -> const uint32_t* {
            static const uint32_t zero[8] = {};
            return o && !IsBadReadPtr(o, 32) ? reinterpret_cast<const uint32_t*>(o) : zero;
        };
        const uint32_t* a = head(ai); const uint32_t* c = head(act);
        Log("[mkprobe]   ai %p: %08X %08X %08X %08X %08X %08X %08X %08X", ai, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
        Log("[mkprobe]   act %p: %08X %08X %08X %08X %08X %08X %08X %08X", act, c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
        static uint32_t s_prev[2048 / 4];
        static uint8_t* s_prevRec = nullptr;
        const uint32_t* cur = reinterpret_cast<const uint32_t*>(rec);
        if (s_prevRec == rec) {
            char line[512]; int k = 0, n = 0;
            for (int w = 0; w < 2048 / 4; ++w) {
                if (cur[w] == s_prev[w]) continue;
                k += sprintf_s(line + k, sizeof(line) - k, " +%u:%X->%X", w * 4, s_prev[w], cur[w]);
                if (++n % 6 == 0 || k > 400) { Log("[mkprobe]   diff%s", line); k = 0; line[0] = 0; }
            }
            if (k) Log("[mkprobe]   diff%s", line);
        }
        memcpy(s_prev, rec, sizeof(s_prev));
        s_prevRec = rec;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

__declspec(naked) void DuelEventProbeHook() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp + 36 + 4]    // the event, past pushfd(4) + pushad(32) + return address
        push eax
        push ecx                    // the record
        call DuelEventProbe
        add  esp, 8
        popfd
        popad
        push ebp                    // displaced
        mov  ebp, esp               // displaced
        and  esp, 0FFFFFFF0h        // displaced
        jmp  [g_resumeDuelEvent]
    }
}

static void PatchDuelEventProbe() {
    static const uint8_t want[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };
    if (memcmp(reinterpret_cast<void*>(ADDR_DUEL_EVENT), want, 6) != 0) {
        Log("[mkprobe] unexpected bytes at %08x -- not patching", ADDR_DUEL_EVENT);
        return;
    }
    PatchJmp(ADDR_DUEL_EVENT, &DuelEventProbeHook, 6, "[mkprobe] sub_8290A0 duel event probe (read-only)");
}

// ---- DLC_DUEL_PROBE: queued-state start checks (sub_7EF4D0, __thiscall(record, state) -> bool) ----
// The AI's transition conditions ask "may queued state N start now?" (answer: queued == N and, if
// the lock byte +1595 is set, yes at once). Logged at entry for the Mourning King record only, when
// the question or the record's state changes; read-only.
static const uintptr_t ADDR_QUEUED_CHECK = EXE(0x007EF4D0);
static uintptr_t g_resumeQueuedCheck = EXE(0x007EF4D5);

extern "C" void __cdecl QueuedCheckProbe(uint8_t* rec, int state) {
    if (!rec || rec != g_mkRecord) return;
    static int s_lastState = -1, s_lastCur = -1, s_lastQ = -1;
    __try {
        const int cur = *reinterpret_cast<int*>(rec + 1580), q = *reinterpret_cast<int*>(rec + 1584);
        if (state == s_lastState && cur == s_lastCur && q == s_lastQ) return;
        s_lastState = state; s_lastCur = cur; s_lastQ = q;
        Log("[mkprobe] t=%lu can-start(%d)? | state %d queued %d lock %u", GetTickCount(), state, cur, q, rec[1595]);
        if (q == 6 || cur == 6) {   // the heal is queued or running: everything its start condition reads
            const uint8_t* gdd = *reinterpret_cast<uint8_t**>(rec + 24);
            const uint32_t fm = *reinterpret_cast<uint32_t*>(EXE(0x00F38130));
            const float pairSq = fm && !IsBadReadPtr(reinterpret_cast<void*>(fm + 1900), 4) ? *reinterpret_cast<float*>(fm + 1900) : -1.0f;
            const uint32_t* t1 = reinterpret_cast<const uint32_t*>(rec + 1696);
            const uint32_t* t2 = reinterpret_cast<const uint32_t*>(rec + 1792);
            if (gdd && !IsBadReadPtr(gdd, 136))
                Log("[mkprobe]   heal gate: GoDuelData %p uid %08X | +116 %.3f +120 %.3f +124 %.3f (min dist) +128 %.3f | "
                    "pair dist %.2f | +1380 %08X | healCD %u..%u abilCD %u..%u now %u",
                    gdd, *reinterpret_cast<const uint32_t*>(gdd + 4), *reinterpret_cast<const float*>(gdd + 116),
                    *reinterpret_cast<const float*>(gdd + 120), *reinterpret_cast<const float*>(gdd + 124),
                    *reinterpret_cast<const float*>(gdd + 128), pairSq >= 0 ? sqrtf(pairSq) : -1.0f,
                    *reinterpret_cast<const uint32_t*>(rec + 1380), t1[0], t1[2], t2[0], t2[2],
                    *reinterpret_cast<const uint32_t*>(EXE(0x00F33318)));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

__declspec(naked) void QueuedCheckProbeHook() {
    __asm {
        pushad
        pushfd
        push dword ptr [esp + 36 + 4]   // the state argument, past pushfd + pushad + return address
        push ecx                        // the record
        call QueuedCheckProbe
        add  esp, 8
        popfd
        popad
        push ebx                        // displaced
        push ebp                        // displaced
        push esi                        // displaced
        mov  esi, ecx                   // displaced
        jmp  [g_resumeQueuedCheck]
    }
}

static void PatchQueuedCheckProbe() {
    static const uint8_t want[5] = { 0x53, 0x55, 0x56, 0x8B, 0xF1 };
    if (memcmp(reinterpret_cast<void*>(ADDR_QUEUED_CHECK), want, 5) != 0) {
        Log("[mkprobe] unexpected bytes at %08x -- queued-check probe not installed", ADDR_QUEUED_CHECK);
        return;
    }
    PatchJmp(ADDR_QUEUED_CHECK, &QueuedCheckProbeHook, 5, "[mkprobe] sub_7EF4D0 queued-state check probe (read-only)");
}
