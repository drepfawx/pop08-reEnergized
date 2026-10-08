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
    const bool s1 = LeakPatchCall(0x008B4CD8, 0x0086B850, &Leak1_86B850);
    const bool s2 = LeakPatchCall(0x0086B8E9, 0x005423D0, &Leak2_5423D0);
    const bool s3 = LeakPatchCall(0x0086B8F9, 0x0053B920, &Leak3_53B920);
    const bool s4 = LeakPatchJmp(0x0086B866, want4, 7, &Leak4_Slot21);
    const bool s5 = LeakPatchJmp(0x008B4D17, want5, 8, &Leak5_Slot9);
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
static const uintptr_t ADDR_CLIPLIST = 0x00885D10;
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
        if (evt == 0x00D767BCu || evt == 0x00D80808u) { bad = true; break; }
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
        if (evt == 0x00D7D580u)      what = "  SendEventClip";
        else if (evt == 0x00D767BCu) what = "  <== 36-byte node (NOT a clip)";
        else if (evt == 0x00D80808u) what = "  <== 36-byte node (NOT a clip)";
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
