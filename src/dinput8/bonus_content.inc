static void* CreateDlcChannel(uint8_t* mgr) {
    if (g_dlcChannel) return g_dlcChannel;

    void* chan = EngineAlloc(0xAC);
    if (!chan) { Log("[dlc] channel: EngineAlloc(0xAC) failed"); return nullptr; }
    memset(chan, 0, 0xAC);

    __try {
        reinterpret_cast<StrDupFn>(ADDR_SUB_4048C0)(&g_dlcChanName, "LoadGame.bik");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] channel: name strdup threw"); return nullptr;
    }

    uint16_t a16 = *reinterpret_cast<uint16_t*>(mgr + 0xA8);
    uint16_t a15 = *reinterpret_cast<uint16_t*>(mgr + 0xAA);
    Log("[dlc] channel: mem=%p name=%p(\"%s\") a15=%u a16=%u",
        chan, g_dlcChanName, g_dlcChanName ? g_dlcChanName : "<null>", a15, a16);

    __try {
        reinterpret_cast<ChannelCtorFn>(ADDR_SUB_6E4270)(
            chan, &g_dlcChanName,
            0, 0, 0, 0, 0, 0, 0, 0,
            -1, -1, -1, -1,
            static_cast<int>(a15), static_cast<int>(a16), 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] channel: ctor threw (code %08X)", GetExceptionCode());
        return nullptr;
    }

    uint8_t* c = reinterpret_cast<uint8_t*>(chan);
    Log("[dlc] channel: BUILT vtable=%p  queueA=%p cap=%u  queueB=%p cap=%u  sm@+0x4C",
        *reinterpret_cast<void**>(c),
        *reinterpret_cast<void**>(c + 0x08), *reinterpret_cast<uint32_t*>(c + 0x18),
        *reinterpret_cast<void**>(c + 0x1C), *reinterpret_cast<uint32_t*>(c + 0x2C));
    Log("[dlc] channel: flags +90..97 = %u%u%u%u%u%u%u%u",
        c[0x90], c[0x91], c[0x92], c[0x93], c[0x94], c[0x95], c[0x96], c[0x97]);
    g_dlcChannel = chan;
    return chan;
}

static void PopulateDlcList(void* handler);   // defined with the list helpers, below
static void DumpHandlerBinding(const char* tag, void* h);
static void DumpHandlerRaw(const char* tag, void* h);
static void DumpHandlerEvents(const char* tag, void* h);

// Diagnostic: dump the list widget of whichever menu is on screen, to diff the DLC list
// against Load Game's (same three-column list).
static void* g_lastDumpedHandler = nullptr;
static void LogWorldOptions(const char* when);

// local signatures; the file-scope typedefs come later
typedef void* (__cdecl*    DumpGetChildFn)(void* container, int n);
typedef void* (__thiscall* DumpCastToFn)(void* obj, const void* typeToken);
static const uintptr_t DUMP_SUB_ABF2A0   = EXE(0x00ABF2A0);  // GetChildElement(container, n)
static const uintptr_t DUMP_DWORD_FA08A4 = EXE(0x00FA08A4);  // list widget runtime type token

static int g_dumpCount = 0;

static void DumpCurrentMenuList(uint8_t* mgr) {
    uint8_t* h = *reinterpret_cast<uint8_t**>(mgr + 0x1B8);
    if (!h || IsBadReadPtr(h, 0xA8)) return;
    // dump each screen up to 4 times, so the settled layout (list rect moves ~tick 64) is captured
    if (h == g_lastDumpedHandler) {
        if (g_dumpCount >= 4) return;
        ++g_dumpCount;
    } else {
        g_lastDumpedHandler = h;
        g_dumpCount = 1;
    }
    Log("[dlc] MENULIST: === dump #%d ===", g_dumpCount);

    uint8_t* page = *reinterpret_cast<uint8_t**>(h + 0x74);
    uint8_t* root = (page && !IsBadReadPtr(page, 0x18))
                  ? *reinterpret_cast<uint8_t**>(page + 0x14) : nullptr;
    Log("[dlc] MENULIST: handler=%p vtable=%p page=%p root=%p", h, *reinterpret_cast<void**>(h),
        page, root);
    if (!root || IsBadReadPtr(root, 4)) return;

    // every child of the root, with its vtable
    for (int i = 0; i < 24; ++i) {
        void* el = nullptr;
        __try { el = reinterpret_cast<DumpGetChildFn>(DUMP_SUB_ABF2A0)(root, i); }
        __except (EXCEPTION_EXECUTE_HANDLER) { break; }
        if (!el) { Log("[dlc] MENULIST:   child[%d] = (none)", i); break; }
        void* ob = (!IsBadReadPtr(el, 0x10))
                 ? *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(el) + 0x0C) : nullptr;
        void* ovt = (ob && !IsBadReadPtr(ob, 4)) ? *reinterpret_cast<void**>(ob) : nullptr;
        uint32_t f10 = (!IsBadReadPtr(el, 0x18)) ? *reinterpret_cast<uint32_t*>(
                           reinterpret_cast<uint8_t*>(el) + 0x10) : 0;
        Log("[dlc] MENULIST:   child[%d] elem=%p obj=%p objvt=%p elem+10=%08x",
            i, el, ob, ovt, f10);
    }

    // same walk as PopulateDlcList: cast-test each child against the list widget type
    for (int i = 0; i < 16; ++i) {
        void* elem = nullptr;
        __try { elem = reinterpret_cast<DumpGetChildFn>(DUMP_SUB_ABF2A0)(root, i); }
        __except (EXCEPTION_EXECUTE_HANDLER) { break; }
        if (!elem || IsBadReadPtr(elem, 0x10)) continue;
        void* obj = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(elem) + 0x0C);
        if (!obj || IsBadReadPtr(obj, 8)) continue;
        void* asList = nullptr;
        __try {
            void** ovt = *reinterpret_cast<void***>(obj);
            asList = reinterpret_cast<DumpCastToFn>(ovt[2])(obj, (const void*)DUMP_DWORD_FA08A4);
        } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        if (!asList) continue;

        uint8_t* lw = reinterpret_cast<uint8_t*>(asList);
        if (IsBadReadPtr(lw, 0xC0)) return;
        uint8_t* b = *reinterpret_cast<uint8_t**>(lw + 0x80);
        uint8_t* e = *reinterpret_cast<uint8_t**>(lw + 0x84);
        Log("[dlc] MENULIST: list=%p child=%d rows=%d sel=%d", lw, i,
            (b && e && e > b) ? static_cast<int>((e - b) / 84) : 0,
            *reinterpret_cast<int16_t*>(lw + 0xB8));
        for (int k = 0; k < 0xC0; k += 16) {
            const uint32_t* w = reinterpret_cast<const uint32_t*>(lw + k);
            Log("[dlc] MENULIST:   +%02x: %08x %08x %08x %08x", k, w[0], w[1], w[2], w[3]);
        }
        return;
    }
    Log("[dlc] MENULIST: no list widget among the root's children");
}

// Diagnostic: trace pregame state transitions. Calling sub_93D790 with the key that is already
// current makes the state exit and re-enter. sub_93D790 is __thiscall(sm, key); its first 6
// bytes `sub esp,7Ch / push esi / mov esi,ecx` are relocatable, resume at +6.
static const uintptr_t ADDR_SUB_93D790_HOOK   = EXE(0x0093D790);
static const uintptr_t ADDR_SUB_93D790_RESUME = EXE(0x0093D796);
static uintptr_t g_resume93D790 = ADDR_SUB_93D790_RESUME;

extern "C" void __cdecl LogTransition(void* sm, uint32_t key, uintptr_t ret) {
    // log every transition: shows the last one before a crash in sub_449D30
    static int s_trans = 0;
    if (++s_trans > 200) return;                  // keep the log bounded
    void* cur = (sm && !IsBadReadPtr(sm, 0x40))
              ? *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(sm) + 0x3C) : nullptr;
    HMODULE m = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(ret), &m);
    Log("[dlc] TRANSITION: key=%u  from=%p (ours=%p)  caller=%08x = +0x%X  active=%d",
        key, cur, g_dlcStateNode, ret,
        m ? static_cast<uint32_t>(ret - reinterpret_cast<uintptr_t>(m)) : 0u,
        g_dlcStateActive ? 1 : 0);
}

extern "C" bool __cdecl TransitionGate(void* sm, uint32_t key);   // runtime world switch

__declspec(naked) void TransitionHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+36]           // return address
        mov edx, [esp+40]           // arg_0 = key
        mov ebx, [esp+28]           // ecx = the state machine
        push eax
        push edx
        push ebx
        call LogTransition
        add esp, 12
        mov edx, [esp+40]           // key
        mov ebx, [esp+28]           // state machine
        push edx
        push ebx
        call TransitionGate         // false = hold this transition until its world is current
        add esp, 8
        test al, al
        jz held
        popfd
        popad
        sub esp, 7Ch                // the displaced prologue
        push esi
        mov esi, ecx
        jmp [g_resume93D790]
    held:
        popfd
        popad
        retn 4                      // sub_93D790 is __thiscall(sm, key)
    }
}

extern "C" void __cdecl OpenDlcMenu(void* stateObj) {
    uint8_t* mgr = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(stateObj) + 0x0C);
    if (!mgr) { Log("[dlc] OpenDlcMenu: no mgr"); return; }

    // Modelled on Load Game's enter (sub_6C6070): PS3's DLC enter uses container mode 17, Load Game's
    // mode. Load Game's bik slot is mgr+0xCC with the movie flag at mgr+0x114 (Extras: 0xE0 / 0x128).
    *(mgr + 0x1CC) = 0;                                  // clear the pending-back flag

    // Request flags +0x90..0x97 belong to the channel, not the manager (channel state 0's update
    // sub_416810 reads them off the channel), so the enter does not touch them.

    void* subsys = reinterpret_cast<Fn910730>(ADDR_SUB_910730)();
    if (subsys) {
        void* cont = reinterpret_cast<Fn91D790>(ADDR_SUB_91D790)(subsys, HASH_PREGAME_CONTAINER);
        if (cont) *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(cont) + 0x130) = DLC_CONTAINER_MODE;
        // kept so its mode can be watched per frame
        g_container = cont;
        // A 19th channel cannot work: the movie-event listener sub_6C5770 scans mgr+0xAC for the handle
        // with a hard-coded bound of 0x12, and mgr+0xF4.. is the parallel flag array. The enter posts to
        // the existing Load Game channel (mgr+0xCC) instead.
        if (false) {
            void* ch = CreateDlcChannel(mgr);
            // A fresh channel's state 0 update (sub_416810):
            //     if (channel[+0x95]) sub_93D790(sm, 4);      // queued code 5
            //     if (channel[+0x90]) sub_93D790(sm, 1);      // queued code 4
            // so the opening request is code 4 (sub_4163A0), as sub_6E8920's init posts to all 18 channels.
            // Code 0 (flag +0x91) is read only in state 1 (sub_416890).
            if (ch) {
                __try {
                    reinterpret_cast<PostFn2>(ADDR_SUB_4163A0_POST4)(ch);
                    Log("[dlc] channel: posted request 4 (activate)");
                } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] channel: post threw"); }
            }
        }
        Log("[dlc] container=%p mode(+0x130)=%u", cont,
            cont ? *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(cont) + 0x130) : 0);
    }

    void* registry = *reinterpret_cast<void**>(ADDR_DWORD_F0E808);
    void* h = reinterpret_cast<FnAB99D0>(ADDR_SUB_AB99D0)(registry, TYPEHASH_DLC_MENU);
    *reinterpret_cast<void**>(mgr + 0x1B8) = h;
    Log("[dlc] OpenDlcMenu: handler=%p (registry=%p)", h, registry);
    if (!h) return;
    g_dlcHandler = h;

    // The DLC handler is constructed but never deserialized.
    uint8_t* hb = reinterpret_cast<uint8_t*>(h);
    // Leave +0x98/+0x9C alone. PS3's row builder FUN_0050d218 calls
    // FUN_008d7798(list, s0, s1, s2, handler+0x98, 0, payload):
    //     idx = FUN_0106c758(list, s0, payload);
    //     if (idx != -1) {
    //         FUN_01068158(list, idx, *(*(h+0x98) + 0), s0);
    //         FUN_01068158(list, idx, *(*(h+0x98) + 4), s1);
    //         FUN_01068158(list, idx, *(*(h+0x98) + 8), s2);
    //     }
    // so +0x98 points to the int[3] of column field indices.
    Log("[dlc] fields: h+0x98=%08x h+0x9C=%08x h+0xA0=%08x (leaving as-is)",
        *reinterpret_cast<uint32_t*>(hb + 0x98),
        *reinterpret_cast<uint32_t*>(hb + 0x9C),
        *reinterpret_cast<uint32_t*>(hb + 0xA0));
    // +0xA4 is the action code (5 = back), -1 from both constructors
    if (*reinterpret_cast<uint32_t*>(hb + 0xA4) != 0xFFFFFFFF) {
        Log("[dlc] OpenDlcMenu: +0xA4 = %08x (leaving as-is)", *reinterpret_cast<uint32_t*>(hb + 0xA4));
    }

    // +0x6C and +0xA0 stay as PC's ctor (sub_706D90) sets them (2 and 60); the PC object is 168
    // bytes, PS3's 176

    // The handler's four event DArrays (+0x38/+0x40/+0x48/+0x50) each hold one default listener on a
    // deserialized handler (vtable 0xD9B870, slot 9 0xABC400, zeroed, stride 0x38). Ours are NULL,
    // so give it its own (static storage, never freed). Packed count 0x60004001 = one element.
    {
        static uint8_t  s_eventObjs[4][0x38];
        static uint32_t s_eventArrs[4];
        static bool     s_eventsBuilt = false;
        if (!s_eventsBuilt) {
            memset(s_eventObjs, 0, sizeof(s_eventObjs));
            for (int i = 0; i < 4; ++i) {
                *reinterpret_cast<uint32_t*>(s_eventObjs[i]) = EXE(0x00D9B870);   // the listener vtable
                s_eventArrs[i] = reinterpret_cast<uint32_t>(s_eventObjs[i]);
            }
            s_eventsBuilt = true;
        }
        for (int i = 0; i < 4; ++i) {
            uint32_t off = 0x38 + i * 8;
            if (*reinterpret_cast<uint32_t*>(hb + off) == 0) {
                *reinterpret_cast<uint32_t*>(hb + off)     = reinterpret_cast<uint32_t>(&s_eventArrs[i]);
                *reinterpret_cast<uint32_t*>(hb + off + 4) = 0x60004001;
            }
        }
        Log("[dlc] events: installed four own event objects (+0x38..+0x54)");
    }

    // handler+0x74 is the list/presentation object. Slot 13 (sub_701310) allocates it (88 bytes,
    // vtable 0xD5EEA8) and calls sub_ABC630, which builds the page; it has to exist before Show.
    // No normal menu builds the page before Show (sub_ABC630 ends with sub_C37700 / sub_C36A40 /
    // sub_C35930), hence the g_noPageBuild switch.
    if (!g_noPageBuild && *reinterpret_cast<void**>(hb + 0x74) == nullptr) {
        void** hvt = *reinterpret_cast<void***>(h);
        typedef void (__thiscall* MakeListFn)(void*);
        Log("[dlc] OpenDlcMenu: +0x74 null, calling vtable[13] (%p) to build the list object",
            hvt[13]);
        __try {
            reinterpret_cast<MakeListFn>(hvt[13])(h);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc] OpenDlcMenu: vtable[13] threw (code %08X)", GetExceptionCode());
        }
        Log("[dlc] OpenDlcMenu: +0x74 is now %p", *reinterpret_cast<void**>(hb + 0x74));
    }

    // Diagnostic: the binding chain of our handler beside working ones
    {
        void* reg3 = *reinterpret_cast<void**>(ADDR_DWORD_F0E808);
        // 0xA8963292 = PreGameLoadGameMenuHandler_m, the same framed list and container mode 17
        DumpHandlerBinding("LOADGAME", reinterpret_cast<FnAB99D0>(ADDR_SUB_AB99D0)(reg3, 0xA8963292));
        DumpHandlerBinding("DLC", h);
        DumpHandlerRaw("LOADGAME", reinterpret_cast<FnAB99D0>(ADDR_SUB_AB99D0)(reg3, 0xA8963292));
        DumpHandlerRaw("DLC", h);
        DumpHandlerEvents("LOADGAME", reinterpret_cast<FnAB99D0>(ADDR_SUB_AB99D0)(reg3, 0xA8963292));
        DumpHandlerEvents("DLC", h);
    }

    // The list widget lives in the page, not the handler (see PopulateDlcList); +0x0C on both
    // handlers is the page name ("P_Extras" / "P_DownloadableContent").
    g_activatedPage = nullptr;

    // Diagnostic: which bik slots the enter starts. PreGameMenuHandler_m::Init (0x6C5700) plays the
    // transition on movie events 3/4/5/6.
    {
        Log("[dlc] bik: mgr+0xCC(loadgame)=%p mgr+0xE0(extras)=%p player(mgr+0x1BC)=%p",
            *reinterpret_cast<void**>(mgr + 0xCC),
            *reinterpret_cast<void**>(mgr + 0xE0),
            *reinterpret_cast<void**>(mgr + 0x1BC));
        for (uint32_t k = 0; k < 18; ++k) {
            void* hnd = *reinterpret_cast<void**>(mgr + 0xAC + k * 4);
            if (hnd) Log("[dlc] bik: slot[%u] (mgr+%03x) = %p", k, 0xAC + k * 4, hnd);
        }
    }

    // mgr+0x214 is sm->current (sm at mgr+0x1D8, current at sm+0x3C), so sub_6F08F0's
    // `if (!mgr[0x218] && mgr[0x214]) mgr[0x214]->vtable[2]()` ticks the current state; calling it
    // from an enter runs our update re-entrantly.
    Log("[dlc] sm: current(mgr+0x214)=%p sm+0x40(mgr+0x218)=%u  F0E828[2]&2=%u",
        *reinterpret_cast<void**>(mgr + 0x214), mgr[0x218],
        (*reinterpret_cast<uint8_t**>(ADDR_DWORD_F0E828_PTR))[2] & 2);

    // Diagnostic: hardware watch on handler+0x54, whose low word (0x60004001 -> 0x60000000) is
    // cleared by a 16-bit store on the second update tick.
    typedef int (__stdcall *Fn416440)(void*);
    void* pending = *reinterpret_cast<void**>(mgr + DLC_BIK_OFFSET);
    if (pending) {
        *reinterpret_cast<uint32_t*>(mgr + DLC_MOVIE_FLAG) = 1;
        reinterpret_cast<Fn416440>(ADDR_SUB_416440)(pending);
    } else {
        *reinterpret_cast<uint32_t*>(mgr + DLC_MOVIE_FLAG) = 0;
    }

    // Diagnostic: the posted channel's state machine (+0x4C, current at +0x3C) should leave state 0
    // (vtable 0xD30828) within a few frames. Queue: count +0x0C, head +0x10, cap +0x18.
    if (pending && !IsBadReadPtr(pending, 0xAC)) {
        uint8_t* c = reinterpret_cast<uint8_t*>(pending);
        Log("[dlc] chan(mgr+%03x)=%p queue count=%d head=%d cap=%d  state=%p vtable=%p  flags "
            "+90=%u +91=%u +92=%u +93=%u +94=%u +95=%u",
            DLC_BIK_OFFSET, pending,
            *reinterpret_cast<int32_t*>(c + 0x0C), *reinterpret_cast<int32_t*>(c + 0x10),
            *reinterpret_cast<int32_t*>(c + 0x18),
            *reinterpret_cast<void**>(c + 0x4C + 0x3C),
            *reinterpret_cast<void**>(c + 0x4C + 0x3C)
                ? **reinterpret_cast<void***>(c + 0x4C + 0x3C) : nullptr,
            c[0x90], c[0x91], c[0x92], c[0x93], c[0x94], c[0x95]);
    }

    // Show directly, as Extras' enter (sub_6C6150) does. sub_ABC1A0 cannot be used: every
    // menu-handler class has the always-false sub_AC5710 at slot 21 and nullsub_3 at 22.
    // No sub_ABA0E0 suppression here: that is the loading-screen state's (sub_6D9C10), and Load Game's
    // enter suppresses nothing.

    // +0x66 is a suppression count (sub_ABA0E0 raises it while another menu owns the screen); it
    // must be zero. +0xA2, the input latch, holds garbage on this never-deserialized handler.
    hb[0x66] = 0;
    hb[0x67] = 0;
    hb[0xA2] = 0;

    void** vt = *reinterpret_cast<void***>(h);
    FnMenuShow Show = reinterpret_cast<FnMenuShow>(vt[0x40 / 4]);
    Show(h, 0.0f, 1, 0);

    // The page at handler+0x74 (sub_701310: 88 bytes, vtable 0xD5EEA8), built through slot 24
    // (sub_6FD7A0 -> generic sub_ABF790). PS3 has a full page class here (FUN_004F4600, vtable
    // 0x012F1398); PC's binds movie and root but has no behaviour of its own.
    {
        uint8_t* page = *reinterpret_cast<uint8_t**>(hb + 0x74);
        g_dlcPage = page;
        if (page && !IsBadReadPtr(page, 0x18)) {
            Log("[dlc] page obj=%p vtable=%p  +0x0C=%p +0x10(movie)=%p +0x14(root)=%p",
                page, *reinterpret_cast<void**>(page),
                *reinterpret_cast<void**>(page + 0x0C),
                *reinterpret_cast<void**>(page + 0x10),
                *reinterpret_cast<void**>(page + 0x14));

            // root not bound: run the build with the handler, as sub_ABC630 does
            if (*reinterpret_cast<void**>(page + 0x14) == nullptr) {
                char ok = 0;
                __try { ok = reinterpret_cast<BuildPageFn>(ADDR_SUB_ABF790_BUILD)(page, h); }
                __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] page: build threw"); }
                Log("[dlc] page: ran build -> %d, movie=%p root=%p", ok,
                    *reinterpret_cast<void**>(page + 0x10),
                    *reinterpret_cast<void**>(page + 0x14));
            }
        } else {
            Log("[dlc] page obj at handler+0x74 is unusable (%p)", page);
        }
    }

    Log("[dlc] OpenDlcMenu: shown, mgr[0x1B8]=%p", *reinterpret_cast<void**>(mgr + 0x1B8));

    g_wasShown     = false;

    if (!g_dlcPopulated && !g_noPopulate) {
        g_dlcPopulated = true;
        PopulateDlcList(h);
    }

}

// the dedicated state's enter / update / exit

// Diagnostic: our handler beside Extras. The menu registry dword_F3819C holds two lists of entry
// pointers, (+20, count +24) and (+76, count +80), entry = {handler, refcount, flags, uid};
// sub_AB99D0 accepts entries with flag bit 0x10000000. Our entry sits at refcount 0, every working
// menu at >= 1, so it is bumped.
static const uintptr_t ADDR_DWORD_F3819C = EXE(0x00F3819C);

static void InspectMenuRegistry(void* dlcHandler, void* extrasHandler, bool bump) {
    uint8_t* reg = *reinterpret_cast<uint8_t**>(ADDR_DWORD_F3819C);
    if (!reg || IsBadReadPtr(reg, 84)) { Log("[dlc] registry unavailable"); return; }
    const struct { uint32_t listOff, cntOff; } lists[] = { {20, 24}, {76, 80} };
    for (int li = 0; li < 2; ++li) {
        uint32_t** arr = *reinterpret_cast<uint32_t***>(reg + lists[li].listOff);
        uint32_t n = *reinterpret_cast<uint32_t*>(reg + lists[li].cntOff) & 0x3FFF;
        if (!arr || n > 4096 || IsBadReadPtr(arr, n * 4)) continue;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t* e = arr[i];
            if (!e || IsBadReadPtr(e, 16)) continue;
            void* h = reinterpret_cast<void*>(e[0]);
            if (h != dlcHandler && h != extrasHandler) continue;
            Log("[dlc] registry[%d][%u]: handler=%p refcount=%u flags=%08x uid=%08x  %s",
                li, i, h, e[1], e[2], e[3], (h == dlcHandler) ? "<-- DLC" : "(Extras)");
            if (bump && h == dlcHandler && e[1] == 0) {
                e[1] = 1;
                Log("[dlc]   bumped DLC entry refcount 0 -> 1");
            }
        }
    }
}

static void DumpHandlerVsWorking(uint8_t* dlc) {
    void* registry = *reinterpret_cast<void**>(ADDR_DWORD_F0E808);
    uint8_t* ref = reinterpret_cast<uint8_t*>(
        reinterpret_cast<FnAB99D0>(ADDR_SUB_AB99D0)(registry, 0x34D308B3));   // PreGameExtras
    Log("[dlc] handler diff: dlc=%p extras=%p", dlc, ref);
    __try { InspectMenuRegistry(dlc, ref, true); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] registry inspect threw"); }
    if (!dlc || !ref || IsBadReadPtr(dlc, 0xA8) || IsBadReadPtr(ref, 0xA8)) return;
    for (int k = 0; k < 0xA8; k += 4) {
        uint32_t a = *reinterpret_cast<uint32_t*>(dlc + k);
        uint32_t b = *reinterpret_cast<uint32_t*>(ref + k);
        if (a != b) Log("[dlc]   +%02x  dlc=%08x  extras=%08x", k, a, b);
    }
}

extern "C" void __fastcall MyDlcEnter(void* ctx, void*) {
    Log("[dlc] DLC state: enter");
    OpenDlcMenu(ctx);
    if (g_dlcHandler) {
        __try { DumpHandlerVsWorking(reinterpret_cast<uint8_t*>(g_dlcHandler)); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] handler diff threw"); }
    }
}

// The DLC page class, ported from PS3's per-frame Update FUN_0050d848 (vtable 0x012F1398).
// PC's page object is only 0x58 bytes, so the state lives here:
//
//     PS3 +0x64  list widget          -> g_dlcList
//     PS3 +0x70  last selection       -> s_lastSel
//     PS3 +0x60  needs-rebuild flag   -> s_needRebuild
//     PS3 +0x48  refresh deadline     -> s_nextRefreshMs   (60000 ms period)
//     PS3 +0x6C  blink object         -> not ported (cosmetic)
//
//     on selection change -> h = lookup(0xA8963292 /* LoadGame */); FUN_00386370(h, h + 0x50)
//     on rebuild          -> FUN_0050d218(this)   [= PopulateDlcList]
//
// Notify = sub_ABC770(handler, &handler[0x50]): calls listener->vtable[9](listener, handler) for
// each entry of the event DArray, the same call sub_6CC200 makes on handler+0x38.
static const uintptr_t ADDR_SUB_ABC770 = EXE(0x00ABC770);
static const uint32_t  TYPEHASH_LOADGAME = 0xA8963292;
static const uint32_t  DLC_REFRESH_MS = 60000;

typedef void (__thiscall* BroadcastFn)(void* handler, int* eventArray);

static int32_t  s_lastSel       = -1;
static bool     s_needRebuild   = false;
static uint32_t s_nextRefreshMs = 0;

static void DlcPageUpdate(uint8_t* handler) {
    uint8_t* list = reinterpret_cast<uint8_t*>(g_dlcList);

    // (1) selection change -> notify, PS3 `if (sel != this[0x70] && list has rows)`
    if (list && !IsBadReadPtr(list, 0xBC)) {
        int32_t sel = *reinterpret_cast<int16_t*>(list + 0xB8);
        uint8_t* begin = *reinterpret_cast<uint8_t**>(list + 0x80);
        uint8_t* end   = *reinterpret_cast<uint8_t**>(list + 0x84);
        bool hasRows = begin && end && end > begin;
        if (sel != s_lastSel) {
            Log("[dlc] page: selection %d -> %d (rows=%d)", s_lastSel, sel,
                hasRows ? static_cast<int>((end - begin) / 84) : 0);   // 84 = MENU_ENTRY_STRIDE, declared below
            // PS3 skips the first assignment (+0x70 starts at 0xffff)
            if (s_lastSel != -1 && hasRows) {
                void* lg = reinterpret_cast<FnAB99D0>(ADDR_SUB_AB99D0)(
                    *reinterpret_cast<void**>(ADDR_DWORD_F0E808), TYPEHASH_LOADGAME);
                if (lg) {
                    __try {
                        reinterpret_cast<BroadcastFn>(ADDR_SUB_ABC770)(
                            lg, reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(lg) + 0x50));
                        Log("[dlc] page: notified LoadGame handler %p (event +0x50)", lg);
                    } __except (EXCEPTION_EXECUTE_HANDLER) {
                        Log("[dlc] page: notify threw (code %08X)", GetExceptionCode());
                    }
                }
            }
            s_lastSel = sel;
        }
    }

    // (2) 60-second refresh timer (PS3 +0x40/+0x48/+0x50)
    uint32_t now = GetTickCount();
    if (s_nextRefreshMs == 0) {
        s_nextRefreshMs = now + DLC_REFRESH_MS;
    } else if (static_cast<int32_t>(now - s_nextRefreshMs) >= 0) {
        s_nextRefreshMs = now + DLC_REFRESH_MS;
        s_needRebuild = true;
        Log("[dlc] page: refresh timer elapsed -> rebuild");
    }

    // (3) rebuild, FUN_0050d218
    if (s_needRebuild) {
        s_needRebuild = false;
        s_lastSel = -1;
        PopulateDlcList(handler);
    }
}

extern "C" void __fastcall MyDlcUpdate(void* ctx, void*) {
    ++g_dlcUpdateCount;
    uint8_t* mgr = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(ctx) + 0x0C);
    if (!mgr) return;
    uint8_t* handler = *reinterpret_cast<uint8_t**>(mgr + 0x1B8);

    // FUN_0087b4a8's first test: no handler, leave
    if (handler != g_dlcHandler || !handler) {
        Log("[dlc] DLC state: handler gone (mgr[0x1B8]=%p) -> leaving", handler);
        LeaveDlcState();
        return;
    }

    // Diagnostic: +0x66 suppression, +0x9A/+0xA2 latch bytes, +0xA4 mode
    if ((g_dlcUpdateCount % 30) == 0) {
        Log("[dlc] DLC tick %u: h+66=%02x h+67=%02x h+A2=%02x h+A4=%d mgrMovie=%u flags=%u%u%u%u%u%u%u",
            g_dlcUpdateCount,
            handler[0x66], handler[0x67], handler[0xA2],
            *reinterpret_cast<int32_t*>(handler + 0xA4),
            *reinterpret_cast<uint32_t*>(mgr + DLC_MOVIE_FLAG),
            mgr[0x90], mgr[0x91], mgr[0x92], mgr[0x93], mgr[0x94], mgr[0x95], mgr[0x97]);
    }

    // Diagnostic: log the dwords that change in the handler (176 bytes) and the page (128)
    {
        static uint32_t prevH[44], prevP[32], prevM[128];
        static bool     haveSnap = false;
        static int      quietTicks = 0;
        // watch the page root at g_dlcPage+0x14 (stable for the screen's life); baseline taken once
        // the page exists
        uint8_t* page = nullptr;
        if (g_dlcPage && !IsBadReadPtr(g_dlcPage, 0x18))
            page = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(g_dlcPage) + 0x14);
        if (!page) page = reinterpret_cast<uint8_t*>(g_activatedPage);
        bool pageOk = page && !IsBadReadPtr(page, 128);
        bool mgrOk  = mgr && !IsBadReadPtr(mgr, 512);

        static bool havePageSnap = false;
        if (pageOk && !havePageSnap) {
            memcpy(prevP, page, sizeof(prevP));
            havePageSnap = true;
            Log("[dlc] watch: PAGE baseline captured at %p (tick %u)", page, g_dlcUpdateCount);
        }

        // and the list widget
        {
            static uint32_t prevL[48];
            static bool     haveListSnap = false;
            uint8_t* lw = reinterpret_cast<uint8_t*>(g_dlcList);
            if (lw && !IsBadReadPtr(lw, sizeof(prevL))) {
                if (!haveListSnap) {
                    memcpy(prevL, lw, sizeof(prevL));
                    haveListSnap = true;
                    Log("[dlc] watch: LIST baseline captured at %p (tick %u)", lw, g_dlcUpdateCount);
                } else if (quietTicks < 600) {
                    for (int k = 0; k < 48; ++k) {
                        uint32_t v = *reinterpret_cast<uint32_t*>(lw + k * 4);
                        if (v != prevL[k]) {
                            Log("[dlc] watch tick %u: list+%02x  %08x -> %08x",
                                g_dlcUpdateCount, k * 4, prevL[k], v);
                            prevL[k] = v;
                        }
                    }
                }
            }
        }

        if (!haveSnap) {
            memcpy(prevH, handler, sizeof(prevH));
            if (mgrOk)  memcpy(prevM, mgr, sizeof(prevM));
            haveSnap = true;
            Log("[dlc] watch: baseline captured (handler=%p page=%p mgr=%p)", handler, page, mgr);
        } else if (quietTicks < 600) {
            ++quietTicks;
            for (int k = 0; k < 44; ++k) {
                uint32_t v = *reinterpret_cast<uint32_t*>(handler + k * 4);
                if (v != prevH[k]) {
                    Log("[dlc] watch tick %u: handler+%02x  %08x -> %08x",
                        g_dlcUpdateCount, k * 4, prevH[k], v);
                    prevH[k] = v;
                }
            }
            if (pageOk && havePageSnap) {
                for (int k = 0; k < 32; ++k) {
                    uint32_t v = *reinterpret_cast<uint32_t*>(page + k * 4);
                    if (v != prevP[k] && k * 4 != 0x34 && k * 4 != 0x38) {   // skip the two timers
                        Log("[dlc] watch tick %u: page+%02x  %08x -> %08x",
                            g_dlcUpdateCount, k * 4, prevP[k], v);
                        prevP[k] = v;
                    }
                }
            }
            if (mgrOk) {
                for (int k = 0; k < 128; ++k) {
                    uint32_t v = *reinterpret_cast<uint32_t*>(mgr + k * 4);
                    if (v != prevM[k]) {
                        Log("[dlc] watch tick %u: mgr+%02x  %08x -> %08x",
                            g_dlcUpdateCount, k * 4, prevM[k], v);
                        prevM[k] = v;
                    }
                }
            }
        }
    }

    // page-class tick
    {
        uint8_t* hb2 = reinterpret_cast<uint8_t*>(handler);

        // never let the handler drift into the suppressed / hide-flagged state
        if (hb2[0x66] || hb2[0x67]) {
            Log("[dlc] page: clearing suppress/hide flags (+66=%u +67=%u)", hb2[0x66], hb2[0x67]);
            hb2[0x66] = 0;
            hb2[0x67] = 0;
        }
        // keep our handler as the manager's current menu
        if (*reinterpret_cast<void**>(mgr + 0x1B8) != handler)
            *reinterpret_cast<void**>(mgr + 0x1B8) = handler;

        char shown = 0;
        __try { shown = reinterpret_cast<IsShownFn>(ADDR_SUB_ABC4B0)(handler); }
        __except (EXCEPTION_EXECUTE_HANDLER) { shown = 0; }

        if (shown != (g_wasShown ? 1 : 0)) {
            Log("[dlc] page: shown -> %d at tick %u", shown, g_dlcUpdateCount);
            g_wasShown = (shown != 0);
        }

        // fill the list once the page exists (FUN_0050D848 -> FUN_0050D218)
        if (!g_dlcPopulated && g_activatedPage && !g_noPopulate) {
            g_dlcPopulated = true;
            PopulateDlcList(handler);
        }

        // Diagnostic: manager latches. mgr+0x1CC is the pending-back flag; mgr+0x1D0 is set by
        // sub_6C17F0 and tested by sub_6C5B10 / sub_6CCA60.
        {
            static uint8_t pf[8]; static bool haveF = false;
            const uint32_t offs[] = { 0x1CC, 0x1CD, 0x1D0, 0x1D1, 0x1D2, 0x1D3 };
            if (!haveF) {
                for (int k = 0; k < 6; ++k) pf[k] = mgr[offs[k]];
                haveF = true;
            } else {
                for (int k = 0; k < 6; ++k) {
                    if (mgr[offs[k]] != pf[k]) {
                        Log("[dlc] mgr flag +%03x: %u -> %u at tick %u",
                            offs[k], pf[k], mgr[offs[k]], g_dlcUpdateCount);
                        pf[k] = mgr[offs[k]];
                    }
                }
            }
        }

        // Diagnostic: the pregame container; +0x130 selects the screen (16 Extras, 17 Load Game / Bonus
        // Content, 18 loading).
        if (g_container && !IsBadReadPtr(g_container, 0x140)) {
            uint8_t* ct = reinterpret_cast<uint8_t*>(g_container);
            static uint32_t pmode = 0xFFFFFFFF;
            uint32_t mode = *reinterpret_cast<uint32_t*>(ct + 0x130);
            if (mode != pmode) {
                Log("[dlc] container mode %u -> %u at tick %u", pmode, mode, g_dlcUpdateCount);
                pmode = mode;
            }

            // +0x134 is not a visibility gate (the main menu sits at 2 while visible)

            static uint32_t pc2[80]; static bool haveC = false;
            if (!haveC) { memcpy(pc2, ct, sizeof(pc2)); haveC = true; }
            else {
                for (int k = 0; k < 80; ++k) {
                    uint32_t v = *reinterpret_cast<uint32_t*>(ct + k * 4);
                    if (v != pc2[k]) {
                        Log("[dlc] container+%02x: %08x -> %08x (tick %u)",
                            k * 4, pc2[k], v, g_dlcUpdateCount);
                        pc2[k] = v;
                    }
                }
            }
        }

        // Diagnostic: the Scaleform movie at page+0x10
        if (g_dlcPage && !IsBadReadPtr(g_dlcPage, 0x18)) {
            uint8_t* mv = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(g_dlcPage) + 0x10);
            if (mv && !IsBadReadPtr(mv, 128)) {
                static uint32_t pm[32]; static bool haveM = false;
                if (!haveM) {
                    memcpy(pm, mv, sizeof(pm));
                    haveM = true;
                    Log("[dlc] movie watch baseline: movie=%p vtable=%p", mv,
                        *reinterpret_cast<void**>(mv));
                } else {
                    for (int k = 0; k < 32; ++k) {
                        uint32_t v = *reinterpret_cast<uint32_t*>(mv + k * 4);
                        if (v != pm[k]) {
                            Log("[dlc] movie+%02x: %08x -> %08x (tick %u)",
                                k * 4, pm[k], v, g_dlcUpdateCount);
                            pm[k] = v;
                        }
                    }
                }
            }
        }

        // our channel is invisible to the engine's channel updates; drain its queue here
        if (g_dlcChannel) {
            __try { reinterpret_cast<PumpFn>(ADDR_SUB_4162E0)(g_dlcChannel); }
            __except (EXCEPTION_EXECUTE_HANDLER) { }

            // tick its state machine: current (sm+0x3C)->vtable[2](current)
            uint8_t* sm = reinterpret_cast<uint8_t*>(g_dlcChannel) + 0x4C;
            void* cur = *reinterpret_cast<void**>(sm + 0x3C);

            // Post the way the engine does: code 4 at creation (state 0 -> 1), then code 0 once the
            // machine is in state 1 (vtable 0xD30838, update sub_416890 reads flag +0x91).
            static bool s_posted0 = false;
            if (!s_posted0 && cur && !IsBadReadPtr(cur, 4)
                && *reinterpret_cast<uintptr_t*>(cur) == EXE(0x00D30838)) {
                s_posted0 = true;
                __try {
                    reinterpret_cast<PostFn2>(ADDR_SUB_416440_POST0)(g_dlcChannel);
                    Log("[dlc] channel: reached state 1, posted request 0 (tick %u)",
                        g_dlcUpdateCount);
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                    Log("[dlc] channel: post 0 threw");
                }
            }
            static void* prevCur = reinterpret_cast<void*>(1);
            if (cur != prevCur) {
                Log("[dlc] channel state: %p -> %p vtable=%p (tick %u)", prevCur, cur,
                    (cur && !IsBadReadPtr(cur, 4)) ? *reinterpret_cast<void**>(cur) : nullptr,
                    g_dlcUpdateCount);
                prevCur = cur;
            }
            if (cur && !IsBadReadPtr(cur, 4)) {
                void** svt = *reinterpret_cast<void***>(cur);
                if (svt && !IsBadReadPtr(svt, 16)) {
                    __try { reinterpret_cast<PumpFn>(svt[2])(cur); }
                    __except (EXCEPTION_EXECUTE_HANDLER) {
                        Log("[dlc] channel state update threw"); 
                    }
                }
            }
            uint8_t* c = reinterpret_cast<uint8_t*>(g_dlcChannel);
            static uint8_t pf2[8]; static bool haveC2 = false;
            if (!haveC2) { memcpy(pf2, c + 0x90, 8); haveC2 = true; }
            else {
                for (int k = 0; k < 8; ++k) {
                    if (c[0x90 + k] != pf2[k]) {
                        Log("[dlc] channel flag +%02x: %u -> %u (tick %u)",
                            0x90 + k, pf2[k], c[0x90 + k], g_dlcUpdateCount);
                        pf2[k] = c[0x90 + k];
                    }
                }
            }
        }

        // selection tracking and notify (DlcPageUpdate)
        DlcPageUpdate(handler);
    }

    // Leave only on a latched input. PS3 also waits on mgr[0x140] (movie in progress); the PC
    // equivalent, Load Game's mgr+0x114, stays set while the background movie runs, so it cannot
    // gate the back poll. The DLC handler uses +0xA2 latch / +0xA4 action (FUN_0087b4a8: 5 = back,
    // 0 = confirm dialog), not the ordinary handlers' +0x9A/+0x9C.

    uint8_t latch = handler[0xA2];
    if (latch) {
        int32_t mode = *reinterpret_cast<int32_t*>(handler + 0xA4);
        Log("[dlc] DLC state: latch=%u mode=%d", latch, mode);
        handler[0xA2] = 0;
        if (mode == 5) {
            LeaveDlcState();
            return;
        }
    }

    if (GetAsyncKeyState(VK_F8) & 1) {
        Log("[dlc] DEBUG: F8 pressed -> forcing back to the main menu (tick %u)", g_dlcUpdateCount);
        LeaveDlcState();
        return;
    }

    // always polled: B / Esc / Back
    if (mgr[0x1CC]) {
        Log("[dlc] DLC state: mgr+0x1CC set -> back (key 2) at tick %u", g_dlcUpdateCount);
        mgr[0x1CC] = 0;
        LeaveDlcState();
    }
}

extern "C" void __fastcall MyDlcExit(void* ctx, void*) {
    Log("[dlc] DLC state: exit");
    (void)ctx;
}

// PC registers each pregame state in sub_6F5CE0:
//     mem  = sub_522AC0(0x10, 4, dword_F37420);
//     node = Qslot1(P0, 2, 16, mem, ...);        // 16-byte DNameNode
//     DNameNode::DNameNode(node);
//     *((DWORD*)node + 3) = mgr;                 // node+0x0C
//     *(DWORD*)node       = &off_D5A3XX;         // state vtable {dtor, enter, update, exit}
//     sub_9507A0(sm, KEY, node);                 // map insert; sets node+4 = sm, node+8 = KEY
// Keys: 7 main menu, 8 Load Game, 10 Extras. 0..19 are taken; 20 (0x14) is free and is PS3's DLC
// key. PS3's back trans(7) is PC's main menu too. A registered state transitions through
// sub_93D790, transition animations included.
static const uintptr_t ADDR_SUB_93D790 = EXE(0x0093D790);   // __thiscall(sm, key) -- transition
static const int MAIN_MENU_STATE_KEY = 7;

typedef void (__thiscall* TransitionFn)(void* sm, int key);

// back to the main menu, trans(7) as on PS3
static void LeaveDlcState() {
    if (!g_dlcStateActive) return;
    g_dlcStateActive = false;

    // as sub_6C6230: hide our handler (vtable[17], +0x44), then release the suppressed handlers
    if (g_dlcHandler) {
        void** hvt = *reinterpret_cast<void***>(g_dlcHandler);
        typedef void (__thiscall* HideFn)(void*);
        __try { reinterpret_cast<HideFn>(hvt[0x44 / 4])(g_dlcHandler); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] leave: hide threw"); }
    }
    void* reg = *reinterpret_cast<void**>(ADDR_DWORD_F0E808);
    if (reg) {
        __try { reinterpret_cast<SuppressFn>(ADDR_SUB_ABA0E0)(reg, 1, 1, 0); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] leave: release threw"); }
        Log("[dlc] leave: released suppressed handlers");
    }
    g_dlcHandler = nullptr;
    if (!g_stateMachine) return;
    Log("[dlc] DLC state: transitioning back to key %d", MAIN_MENU_STATE_KEY);
    reinterpret_cast<TransitionFn>(ADDR_SUB_93D790)(g_stateMachine, MAIN_MENU_STATE_KEY);
}

extern "C" void __cdecl LogMenuItem(uint32_t index) {
    if (static_cast<LONG>(index) != g_lastItemIndex) {
        g_lastItemIndex = static_cast<LONG>(index);
        Log("[dlc] main-menu item activated: index=%u", index);
    }
}

// sub_6E97D0 handles 1/2/3 and ignores the rest, but 0 with mgr[0x222] set is New Game
// (0x6E9853), so "no action" needs a sentinel outside 0..4
#define ACTION_CODE_NONE 0x7F

extern bool g_epilogueAlert;
extern "C" void __cdecl ShowEpilogueAlertFromRow(void* handler, void* list, void* arg0);

// Jump-table entry 5. EDI = handler, ESI = this, EBX = 1; sets the action code as cases 0..3 do.
__declspec(naked) void MenuCase5_BonusContent() {
    __asm {
        push eax
        push ecx
        push edx
        push 5
        call LogMenuItem
        add esp, 4
        pop edx
        pop ecx
        pop eax
        cmp byte ptr [g_epilogueAlert], 0
        jz legacy_activate

        // Alert path: raise the alert and return instead of falling into def_6CC27F (the shared tail,
        // which plays the menu's exit animation). The action code waits on the sentinel; the alert
        // callback writes 4 and the normal start, animation included, runs on the next tick.
        mov dword ptr [edi+0x9C], ACTION_CODE_NONE
        mov byte ptr [esi+0x58], bl        // latch: blocks a second activation while the box is up
        // also pass arg_0 (after four pushes: [esp+10h] ret, [esp+14h] arg_0, [esp+18h] arg_4), needed
        // to replay the activation later
        push [esp+0x14]                    // arg2 = sub_6CC200's arg_0
        push esi                           // arg1 = list
        push edi                           // arg0 = handler
        call ShowEpilogueAlertFromRow      // __cdecl(handler, list, arg0)
        add esp, 12
        // return "handled", as sub_6CC200's early-out at 0x6CC24F does
        mov al, 1
        pop edi
        pop esi
        pop ebp
        pop ebx
        retn 8

    legacy_activate:
        mov dword ptr [edi+0x9C], 4
        mov byte ptr [esi+0x58], bl
        jmp [g_def6CC27F]
    }
}

// Start a new game directly in the DLC world, skipping PS3's confirm prompt (key 0x15, handler
// 0xC0BA7B20). Its New Game choice goes to key 0x17, enter FUN_008aae10:
//
//     mgr[0x1E4] = mgr[0x1E5] = mgr[0x1E7] = mgr[0x1E9] = mgr[0x23A] = 0;
//     FUN_00a2efd0();                       // set a bit on a global
//     FUN_008aad28(mgr);                    // FUN_00a2db40(1): DLC mode = 1
//                                           // FUN_00c5c020(...): element +0x29 = 1
//
// The world is selected by marking its content element. PC's equivalent start is the main menu's
// New Game path (action 0):
//
//     if (mgr[0x222]) { sub_6E94E0(mgr); sub_93D790(sm, 11); }
//
// so PC_DLCWorld's WorldContentElement2 is marked and that path runs.
static const uintptr_t ADDR_SUB_6E94E0 = EXE(0x006E94E0);   // "prepare new game"
static const int NEW_GAME_STATE_KEY = 11;

typedef void (__thiscall* PrepNewGameFn)(void* mgr);
