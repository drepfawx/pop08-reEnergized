// DirectInput8Create: forwarded to the system dinput8.dll
extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE hinst, DWORD dwVersion, REFIID riidltf,
                                              LPVOID* ppvOut, LPUNKNOWN punkOuter) {
    if (!g_realDirectInput8Create) {
        Log("[dlc] DirectInput8Create called but real DLL not loaded!");
        return E_FAIL;
    }
    return g_realDirectInput8Create(hinst, dwVersion, riidltf, ppvOut, punkOuter);
}

static bool LoadRealDinput8() {
    char sysdir[MAX_PATH];
    GetSystemDirectoryA(sysdir, MAX_PATH);
    char path[MAX_PATH];
    snprintf(path, MAX_PATH, "%s\\dinput8.dll", sysdir);
    g_realDinput8 = LoadLibraryA(path);
    if (!g_realDinput8) {
        Log("[dlc] failed to load real dinput8.dll from %s", path);
        return false;
    }
    g_realDirectInput8Create = reinterpret_cast<DirectInput8Create_t>(
        GetProcAddress(g_realDinput8, "DirectInput8Create"));
    if (!g_realDirectInput8Create) {
        Log("[dlc] failed to resolve real DirectInput8Create");
        return false;
    }
    return true;
}

// Diagnostic: content-catalog dump. The Bonus Content rows come from the content catalog,
// which exists on PC:
//     ContentManager  (0x69F8F3D2, desc 0xE955A0), singleton dword_F38664 (ctor sub_891F40)
//     ContentPackage  (0x4DB4B1FE, desc 0xE45E88, 72 bytes)
//     WorldContentElement (0x3A4628D0) / WorldContentElement2 (0x9C3C2AF1, ours)
//     DownloadableContentMenuHandler_m (0x35F0EB94, desc 0xE74010, factory 0x714CA0)
// The collector sub_9945A0 walks ContentManager+8 (count +0xC & 0x3FFF), keeps entries with flag
// bit 0x10000000, and sub_9827D0 keeps each package's Elements (+0x18, count +0x1C) whose
// descriptor range desc+0x64/+0x66 lies inside the current context's.
static const uintptr_t ADDR_DWORD_F38664 = EXE(0x00F38664);   // ContentManager singleton

static const char* DescriptorName(uintptr_t desc) {
    if (desc < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(desc), 0x30)) return nullptr;
    const char* n = *reinterpret_cast<const char* const*>(desc + 0x20);
    if (reinterpret_cast<uintptr_t>(n) < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(n, 1)) return nullptr;
    return n;
}

static void DumpContentCatalog(const char* when) {
    uintptr_t cm = *reinterpret_cast<uintptr_t*>(ADDR_DWORD_F38664);
    Log("[dlc] --- content catalog (%s): ContentManager=%08x ---", when, cm);
    if (cm < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(cm), 0x18)) {
        Log("[dlc]     ContentManager not available yet");
        return;
    }
    uintptr_t* entries = *reinterpret_cast<uintptr_t**>(cm + 8);
    uint32_t count = *reinterpret_cast<uint32_t*>(cm + 0xC) & 0x3FFF;
    Log("[dlc]     entries=%p count=%u", entries, count);
    if (!entries || count > 4096 || IsBadReadPtr(entries, count * 4)) return;

    for (uint32_t i = 0; i < count; ++i) {
        uintptr_t entry = entries[i];
        if (entry < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(entry), 12)) continue;
        // entry = {object, refcount, flags, uid}; entry[0] is the object itself
        uint32_t flags = *reinterpret_cast<uint32_t*>(entry + 8);
        uint32_t refcount = *reinterpret_cast<uint32_t*>(entry + 4);
        uint32_t uid = *reinterpret_cast<uint32_t*>(entry + 12);
        uintptr_t pkg = *reinterpret_cast<uintptr_t*>(entry);
        const char* pkgClass = nullptr;
        if (pkg >= MIN_PLAUSIBLE_POINTER && !IsBadReadPtr(reinterpret_cast<void*>(pkg), 4)) {
            uintptr_t pvt = *reinterpret_cast<uintptr_t*>(pkg);
            if (pvt >= MIN_PLAUSIBLE_POINTER && !IsBadReadPtr(reinterpret_cast<void*>(pvt), 0x18)) {
                typedef uintptr_t(__thiscall* GetDescFn)(void*);
                GetDescFn g = reinterpret_cast<GetDescFn>(*reinterpret_cast<uintptr_t*>(pvt + 20));
                __try { pkgClass = DescriptorName(g(reinterpret_cast<void*>(pkg))); }
                __except (EXCEPTION_EXECUTE_HANDLER) { pkgClass = nullptr; }
            }
        }
        // ContentPackage+0x10 is the package name (sub_503D80 hashes it with sub_4048C0). The class
        // name cannot tell the packages apart: WorldContentElement2 carries the parent's vtable.
        const char* pkgName = nullptr;
        if (pkg >= MIN_PLAUSIBLE_POINTER && !IsBadReadPtr(reinterpret_cast<void*>(pkg), 0x28)) {
            const char* n = *reinterpret_cast<const char* const*>(pkg + 0x10);
            if (reinterpret_cast<uintptr_t>(n) >= MIN_PLAUSIBLE_POINTER && !IsBadReadPtr(n, 1)) pkgName = n;
        }
        Log("[dlc]     [%u] obj=%08x class=%s name=\"%s\" refcount=%u flags=%08x uid=%08x prefetch=%08x/%08x",
            i, pkg, pkgClass ? pkgClass : "<unknown>", pkgName ? pkgName : "", refcount, flags, uid,
            *reinterpret_cast<uint32_t*>(pkg + 0x20), *reinterpret_cast<uint32_t*>(pkg + 0x24));
        if (pkg < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(pkg), 0x20)) continue;
        uintptr_t* elems = *reinterpret_cast<uintptr_t**>(pkg + 0x18);
        uint32_t ecount = *reinterpret_cast<uint32_t*>(pkg + 0x1C) & 0x3FFF;
        Log("[dlc]          elements=%p count=%u%s", elems, ecount,
            (flags & 0x10000000) ? "" : "   (filtered: flag bit 0x10000000 clear)");
        if (!elems || ecount > 512 || IsBadReadPtr(elems, ecount * 4)) continue;
        for (uint32_t j = 0; j < ecount && j < 24; ++j) {
            uintptr_t el = elems[j];
            if (el < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(el), 4)) continue;
            uintptr_t vt = *reinterpret_cast<uintptr_t*>(el);
            const char* nm = nullptr;
            uint32_t lo = 0, hi = 0;
            if (vt >= MIN_PLAUSIBLE_POINTER && !IsBadReadPtr(reinterpret_cast<void*>(vt), 0x18)) {
                typedef uintptr_t(__thiscall* GetDescFn)(void*);
                GetDescFn g = reinterpret_cast<GetDescFn>(*reinterpret_cast<uintptr_t*>(vt + 20));
                __try {
                    uintptr_t desc = g(reinterpret_cast<void*>(el));
                    nm = DescriptorName(desc);
                    if (desc >= MIN_PLAUSIBLE_POINTER && !IsBadReadPtr(reinterpret_cast<void*>(desc), 0x68)) {
                        lo = *reinterpret_cast<uint16_t*>(desc + 100);
                        hi = *reinterpret_cast<uint16_t*>(desc + 102);
                    }
                } __except (EXCEPTION_EXECUTE_HANDLER) { nm = nullptr; }
            }
            Log("[dlc]         elem[%u]=%08x vtable=%08x class=%s range=%04x..%04x",
                j, el, vt, nm ? nm : "<unknown>", lo, hi);
            // Dump every world element raw. Expected for ours: +0x18 Enum = 4, +0x1c WString, +0x24 String,
            // +0x38/+0x3c the WorldDisplayName array (ptr + packed count 8, the localized "Epilogue").
            if (nm && strstr(nm, "WorldContentElement") && !IsBadReadPtr(reinterpret_cast<void*>(el), 0x48)) {
                const uint32_t* w = reinterpret_cast<const uint32_t*>(el);
                for (int k = 0; k < 0x48; k += 16) {
                    Log("[dlc]            +%02x: %08x %08x %08x %08x",
                        k, w[k / 4], w[k / 4 + 1], w[k / 4 + 2], w[k / 4 + 3]);
                }
            }
        }
    }
}

// Diagnostic: ContentPackage ctor sub_503D10 (field init only; registration happens in whoever
// mounts the content source). Logs the call chain per package. The 6-byte prologue
// `push esi; mov esi,ecx; push edi; xor edi,edi` is relocatable; resume at 0x503D16.
static const uintptr_t ADDR_SUB_503D10 = EXE(0x00503D10);
static const uintptr_t ADDR_SUB_503D10_RESUME = EXE(0x00503D16);
static uintptr_t g_cpResume = ADDR_SUB_503D10_RESUME;
static volatile LONG g_cpHookCount = 0;

static bool IsExeCode(uintptr_t v) {
    return v >= 0x00401000 && v < 0x00D00000;
}

extern "C" void __cdecl LogContentPackageCtor(void* self, uintptr_t retaddr, uintptr_t esp) {
    LONG n = InterlockedIncrement(&g_cpHookCount);
    if (n > 12) return;                       // only the first few matter
    Log("[dlc] ContentPackage ctor #%ld this=%p ret=%08x", n, self, retaddr);
    // scan the raw stack for exe return addresses (the callers are frameless)
    if (IsBadReadPtr(reinterpret_cast<void*>(esp), 0x200)) return;
    const uintptr_t* s = reinterpret_cast<const uintptr_t*>(esp);
    int shown = 0;
    for (int i = 0; i < 128 && shown < 14; ++i) {
        if (IsExeCode(s[i])) {
            Log("[dlc]      stack+%03x = %08x", i * 4, s[i]);
            ++shown;
        }
    }
}

__declspec(naked) void ContentPackageCtorHook() {
    __asm {
        pushad
        pushfd
        // after pushad (32 bytes) + pushfd (4), the original [esp] sits at [esp+0x24]
        lea eax, [esp+0x28]                 // esp as it was on entry (past the return address)
        push eax
        mov eax, [esp+0x28]                 // the return address itself
        push eax
        push ecx                            // `this`
        call LogContentPackageCtor
        add esp, 12
        popfd
        popad
        // the six original prologue bytes, then resume past them
        push esi
        mov esi, ecx
        push edi
        xor edi, edi
        jmp [g_cpResume]
    }
}

static bool PatchContentPackageCtor() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_503D10), 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] ContentPackage ctor hook: VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_503D10);
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ContentPackageCtorHook)
                                       - (ADDR_SUB_503D10 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_503D10), 5, oldProtect, &oldProtect);
    Log("[dlc] ContentPackage ctor hook: redirected %08x to %p", ADDR_SUB_503D10, &ContentPackageCtorHook);
    return true;
}

// World name -> id registry; an unknown name means no world at boot.
//
// WinMain calls sub_407150(dword_F0E824, 0), which per configured world does:
//     if (strstr(name, "0x")) id = sub_520480(name);       // /world:0x1234
//     else                    id = sub_96AD80(dword_F0E868, name);
//     if (!id) skip the world, else sub_87AEB0(id, 0, 1)
// sub_96AD80 walks registry+0x1C ({const char* name, u32 id}, count = registry+0x20 low 14 bits)
// with _strnicmp over strlen(tableName): the table name must be a prefix of the request.
static const uintptr_t ADDR_DWORD_F0E868 = EXE(0x00F0E868);
static void LogWorldOptions(const char* when);

static void DumpWorldRegistry(const char* when) {
    uint8_t* reg = *reinterpret_cast<uint8_t**>(ADDR_DWORD_F0E868);
    if (!reg || IsBadReadPtr(reg, 0x24)) {
        Log("[dlc] --- world registry (%s): not available (%p)", when, reg);
        return;
    }
    uint8_t* arr = *reinterpret_cast<uint8_t**>(reg + 0x1C);
    uint32_t n   = *reinterpret_cast<uint32_t*>(reg + 0x20) & 0x3FFF;
    Log("[dlc] --- world registry (%s): reg=%p entries=%p count=%u ---", when, reg, arr, n);
    // the table holds every named resource (~811), so print only likely worlds
    if (!arr || n > 8192 || IsBadReadPtr(arr, n * 8)) return;
    uint32_t shown = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const char* nm = *reinterpret_cast<const char* const*>(arr + i * 8);
        uint32_t    id = *reinterpret_cast<uint32_t*>(arr + i * 8 + 4);
        if (!nm || IsBadReadPtr(nm, 1)) continue;
        if (strstr(nm, "WORLD") || strstr(nm, "World") || strstr(nm, "world") ||
            strstr(nm, "DLC")   || strstr(nm, "Dlc")   || strstr(nm, "dlc")) {
            Log("[dlc]     world[%3u] id=%08x  name=\"%s\"", i, id, nm);
            ++shown;
        }
    }
    Log("[dlc]     (%u of %u entries matched world/DLC)", shown, n);
}

static DWORD WINAPI CatalogProbeThread(LPVOID) {
    // sample early too: a failed DLC world boot exits around 10 s
    const int marks[] = { 4, 8, 12, 16, 20, 45, 90 };
    int elapsed = 0;
    for (int m : marks) {
        Sleep((m - elapsed) * 1000);
        elapsed = m;
        char when[32];
        sprintf(when, "t+%ds", m);
        __try {
            DumpContentCatalog(when);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc] catalog probe threw at %s", when);
        }
        // the menu-event hook never fires when the boot world fails; report from this thread
        __try {
            DumpWorldRegistry(when);
            LogWorldOptions(when);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc] world probe threw at %s", when);
        }
    }
    return 0;
}

// Bonus Content main-menu entry.
//
// The main menu's item handler sub_6CC200:
//     movsx eax, word ptr [item+0B8h]     ; item index
//     cmp eax, 4 / ja default
//     jmp ds:jpt_6CC27F[eax*4]            ; 5-entry table at 0x6CC37C
//       case 0..3 -> mov [handler+9Ch], <n> ; mov [this+58h], 1
//       case 4    -> sub_402F70()            ; Quit
// The state update sub_6E97D0 maps action codes 1/2/3 to sub_93D790(8/3/0Ah). PS3 also maps
// action 4 to state 0x14, the DLC menu; action 4 is unused on PC, so it is reused.
//
//   1. `cmp eax,4` -> `cmp eax,5` and a 6-entry copy of the table; entry 5 sets action 4 the way
//      entries 0..3 do (EDI = handler, ESI = this, EBX = 1) and falls into def_6CC27F.
//   2. sub_6E97D0 is hooked to open the DLC menu on action 4.
static const uintptr_t ADDR_SUB_6CC200_CMP   = EXE(0x006CC275);   // cmp eax, 4
static const uintptr_t ADDR_SUB_6CC200_JMP   = EXE(0x006CC27F);   // jmp ds:jpt[eax*4]  (FF 24 85 <disp32>)
static const uintptr_t ADDR_JPT_6CC27F       = EXE(0x006CC37C);
// not const: the naked stub jumps through this variable's storage
static uintptr_t g_def6CC27F = EXE(0x006CC2C3);   // shared tail after the switch

static const uintptr_t ADDR_SUB_6E97D0       = EXE(0x006E97D0);
static const uintptr_t ADDR_SUB_6E9882       = EXE(0x006E9882);
static const uintptr_t ADDR_SUB_6E97D0_RESUME = EXE(0x006E9895);  // default / attract mode check
static uintptr_t g_resume6E97D0 = ADDR_SUB_6E97D0_RESUME;

// submenu entry points, as the Extras state's enter (sub_6C6150) uses them
static const uintptr_t ADDR_SUB_910730 = EXE(0x00910730);   // get pregame subsystem
static const uintptr_t ADDR_SUB_91D790 = EXE(0x0091D790);   // __thiscall(subsys, hash) -> container
static const uintptr_t ADDR_SUB_AB99D0 = EXE(0x00AB99D0);   // __thiscall(menuRegistry, typehash) -> handler
static const uintptr_t ADDR_SUB_416440 = EXE(0x00416440);
static const uintptr_t ADDR_DWORD_F0E808 = EXE(0x00F0E808); // menu registry singleton
// pointer; sub_6E8920 and PreGameMenuHandler_m::Init test `[*p + 2] & 2` (video available)
static const uintptr_t ADDR_DWORD_F0E828_PTR = EXE(0x00F0E828);
static const uint32_t  TYPEHASH_DLC_MENU = 0x35F0EB94; // DownloadableContentMenuHandler_m
static const uint32_t  HASH_PREGAME_CONTAINER = 0xC3A56A2A;

// container mode and bik slots from the Load Game state (sub_6C6070); PS3's DLC enter passes the
// same 0x11
static const uint32_t  DLC_CONTAINER_MODE = 17;
static const uint32_t  DLC_BIK_OFFSET     = 0xCC;    // Extras would be 0xE0
static const uint32_t  DLC_MOVIE_FLAG     = 0x114;   // Extras would be 0x128

static void* g_dlcHandler = nullptr;
static uintptr_t g_jumpTable[6];
static volatile LONG g_lastItemIndex = -1;

typedef void* (__cdecl*   Fn910730)();
typedef void* (__thiscall* Fn91D790)(void*, uint32_t);
typedef void* (__thiscall* FnAB99D0)(void*, uint32_t);
typedef void  (__thiscall* Fn416440)(void*, void*);
typedef void  (__thiscall* FnMenuShow)(void*, float, int, int);   // vtable +0x40, callee-cleanup

// DLC menu state, ported from the PS3 EBOOT (key 0x14). Its update (FUN_0087b4a8):
//
//     handler = mgr[0x1D0];
//     if (!handler || subclass-range check fails) trans(7);
//     else if (handler[0xA2] == 0 || mgr[0x140]) { /* stay */ }
//     else switch (handler[0xA4]) { 5: trans(7);  0: trans(0x15);  3: trans(8); }
//     if (mgr[0x1E4]) trans(2);
//
// PC's state map cannot take a new key, so the state is built by hand: clone a live state object
// and its vtable {dtor, enter, update, exit}, swap in ours, and transition in sub_93D790's order
// (prev = cur; cur = new; prev->exit; cur->enter). State layout: {vtable, sm, key, mgr, ...}.
// Handler +0xA2 is the input latch (cleared by Show 0x6FD780), +0xA4 the mode (ctor sets -1).
static volatile uint32_t g_suppressCount = 0;   // times the main-menu update was suppressed
static volatile uint32_t g_dlcUpdateCount = 0;  // times OUR state update actually ticked
static void*    g_stateMachine = nullptr;
static void*    g_mainStateObj = nullptr;
static void*    g_dlcStateNode = nullptr;   // the engine-allocated, registered state object
static bool     g_noPopulate      = false;  // cfg DLC_NO_POPULATE -- skip the list fill
static bool     g_dlcPopulated    = false;  // list filled for the current visit?

// Bonus Content page class, compiled out on PC (PS3 ctor FUN_004F4600, vtable 0x012F1398).
// It owns the list widget and runs FUN_0050D848 every frame. Reimplemented against PC objects:
//   * keep the handler adopted and un-suppressed
//   * re-present the page if it stops being shown       (FUN_0050D848)
//   * populate once the page exists                     (FUN_0050D218)
//   * track the selected row and fire the selection event (list+0xB8 vs page+0x70)
static const uintptr_t ADDR_SUB_ABC4B0 = EXE(0x00ABC4B0);   // vtable[19]: "is this handler shown?"
typedef char (__thiscall* IsShownFn)(void* handler);

static bool     g_wasShown     = false;
// Menu enter/exit protocol of every pregame state (sub_6D9C10 enter, sub_6C6230 exit).
// sub_ABA0E0(a2=0) suppresses every shown handler (++[0x66], [0x67] = a3); a2=1 releases them.
// sub_ABA2C0 snapshots the state for the exit.
static const uintptr_t ADDR_SUB_ABA0E0 = EXE(0x00ABA0E0);
typedef void (__thiscall* SuppressFn)(void* registry, char a2, char a3, char a4);
static uint8_t  g_dlcStateObj[0x40];
static bool     g_dlcStateActive = false;

static void LeaveDlcState();

extern "C" void __fastcall MyDlcEnter(void* ctx, void*);
extern "C" void __fastcall MyDlcUpdate(void* ctx, void*);
extern "C" void __fastcall MyDlcExit(void* ctx, void*);

// page last activated by sub_C3A7E0; the list widget lives in the page
static void* g_activatedPage = nullptr;
static void* g_dlcList       = nullptr;   // the list widget PopulateDlcList resolved
static void* g_dlcPage       = nullptr;   // the PAGE object living at handler+0x74
static void* g_container     = nullptr;   // the pregame container (0xC3A56A2A), mode at +0x130
static bool     g_noPageBuild  = false;   // cfg DLC_NO_PAGEBUILD -- do not force vtable[13]

// sub_ABF790 is the page's build method, page->vtable[24](page, handler) from sub_ABC630:
//     page+0x0C handler/descriptor (sub_ABF720), page+0x10 movie, page+0x14 root element
static const uintptr_t ADDR_SUB_ABF790_BUILD = EXE(0x00ABF790);
typedef char (__thiscall* BuildPageFn)(void* page, void* handler);

// The DLC menu's channel. A PC menu screen is a 0xAC-byte channel: background bik, two request
// queues, flags at +0x90 and its own 5-state machine at +0x4C, which drives the transition and its
// events. sub_6E8920 builds 18 into mgr+0xAC..0xF0 and none is Bonus Content, so a 19th is built,
// with LoadGame.bik (container mode 17, as PS3's DLC enter uses):
//     mem = EngineAlloc(0xAC)
//     sub_4048C0(&nameSlot, "LoadGame.bik")
//     sub_6E4270(mem, &nameSlot, 0 x8, -1 x4, word[mgr+0xAA], word[mgr+0xA8], 0)
// sub_6E4270 -> sub_4623D0 builds the queues and states (sub_9507A0 into +0x4C) and enters state 0.
static const uintptr_t ADDR_SUB_4048C0 = EXE(0x004048C0);   // engine strdup into a char* slot
static const uintptr_t ADDR_SUB_6E4270 = EXE(0x006E4270);   // channel constructor
static const uintptr_t ADDR_SUB_4162E0 = EXE(0x004162E0);   // channel request-queue consumer
static const uintptr_t ADDR_SUB_4163A0_POST4 = EXE(0x004163A0); // push request code 4 (activate)
static const uintptr_t ADDR_SUB_416440_POST0 = EXE(0x00416440); // push request code 0

typedef void  (__thiscall* StrDupFn)(char** slot, const char* src);
typedef void* (__thiscall* ChannelCtorFn)(void* chan, char** name,
                                          int a3, int a4, int a5, int a6,
                                          int a7, int a8, int a9, int a10,
                                          int a11, int a12, int a13, int a14,
                                          int a15, int a16, int a17);
typedef void  (__thiscall* PumpFn)(void* chan);
// sub_416440 / sub_4163A0 are __stdcall(chan), not __thiscall
typedef void  (__stdcall* PostFn2)(void* chan);

static void*  g_dlcChannel  = nullptr;
static char*  g_dlcChanName = nullptr;
