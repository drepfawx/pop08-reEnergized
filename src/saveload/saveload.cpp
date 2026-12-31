// =================================================================================================
// saveload.dll -- the Xbox 360 Epilogue's save/load behaviour on the PC exe
//
// Every rule below is lifted from the X360 executable and applied to the PC function that is its
// twin. Nothing here changes the PC file container (.PoPSavedGame, RGMH header): the console's own
// container is different (XContent, no RGMH), and only its DLC semantics are ported.
//
//   rule                                   X360                    PC twin (hooked)
//   -------------------------------------  ----------------------  ---------------------------------
//   DLC checkpoint code X01..X0B / X00     sub_82659E58            sub_6D5790 (entry)
//   autosave = "AUTOSAV*" or "AUTODLC*"    sub_829BEA60            6 strncmp call sites
//   post-load autosave named AUTODLC       sub_823B8270            sub_8F8AA0 push "AUTOSAV"
//   save entries filtered by content key   sub_829BEB40 callers    sub_6ECD80, sub_6EE5D0, sub_8F8BE0
//   world of the save being loaded         (content is mounted)    LoadFromFile call in sub_6DF5F0
//
// Content key (X360 sub_821D6848): no DLC mounted -> "?O"; DLC mounted -> the package's code. A save
// matches (sub_829BEB40) when its code -- the extension after the last '.' in its name, up to 4
// characters (sub_829BE990 -> sub_829B33F0) -- does not start with 'X' for "?O", or starts with the
// package code otherwise. Every DLC code the console generates starts with "X", so the Epilogue's
// package code is taken as "X".
// =================================================================================================
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include "host_api.h"
#include "../common/exe_addr.h"

static const SaveLoadHost* g_host = nullptr;

static void Log(const char* fmt, ...) {
    if (!g_host || !g_host->LogV) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    static const char kFmt[] = "[sl] %s";
    va_list ap2;
    // LogV takes a va_list; build one that carries a single const char* argument.
    struct { const char* s; } pack = { buf };
    ap2 = reinterpret_cast<va_list>(&pack);
    g_host->LogV(kFmt, ap2);
}

// ---- engine addresses (PC exe, fixed base) --------------------------------------------------------
static const uintptr_t PC_STRNCMP          = EXE(0x00B0CE59);   // _strncmp
static const uintptr_t PC_ASSIGN_STRING    = EXE(0x004048C0);   // __thiscall(char** dst, const char* src)
static const uintptr_t PC_CURRENT_WORLD    = EXE(0x00910730);   // __cdecl() -> World*
static const uintptr_t PC_WORLD_FIND_HASH  = EXE(0x0091D790);   // __thiscall(World*, typeHash) -> object
static const uint32_t  HASH_DLC_WORLD_COMPONENT = 0xB98B6142u;   // CRC32("DLCWorldComponent")

static const uintptr_t PC_SAVE_CODE        = EXE(0x006D5790);   // __thiscall(mgr, char** out), retn 4
static const uintptr_t PC_LOAD_LIST        = EXE(0x006ECD80);   // __thiscall(state, enumResult), retn 4
static const uintptr_t PC_SAVE_LIST        = EXE(0x006EE5D0);   // __thiscall(state, enumResult), retn 4
static const uintptr_t PC_AUTOSAVE_CLEANUP = EXE(0x008F8BE0);   // __thiscall(mgr, enumResult), retn 4
static const uintptr_t PC_AUTOSAVE_PUSH    = EXE(0x008F8BC0);   // push offset "AUTOSAV" in sub_8F8AA0
static const uintptr_t PC_LOADFROMFILE_CALL= EXE(0x006DF654);   // call SaveGameManager::LoadFromFile
static const uintptr_t PC_LOADFROMFILE     = EXE(0x008F50A0);

// ---- patch helpers --------------------------------------------------------------------------------
static bool Unprotect(uintptr_t at, size_t n, DWORD* old) {
    return VirtualProtect(reinterpret_cast<void*>(at), n, PAGE_EXECUTE_READWRITE, old) != 0;
}
static void Reprotect(uintptr_t at, size_t n, DWORD old) {
    DWORD tmp;
    VirtualProtect(reinterpret_cast<void*>(at), n, old, &tmp);
}

// Replace `len` whole instructions at `at` with a jmp to `to`. The bytes must match `expect`.
static bool PatchJmp(uintptr_t at, const uint8_t* expect, int len, void* to, const char* what) {
    if (memcmp(reinterpret_cast<void*>(at), expect, len) != 0) {
        Log("%s: unexpected bytes at %08X -- NOT installed", what, at);
        return false;
    }
    DWORD old;
    if (!Unprotect(at, len, &old)) { Log("%s: VirtualProtect failed", what); return false; }
    uint8_t* p = reinterpret_cast<uint8_t*>(at);
    p[0] = 0xE9;
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    memcpy(p + 1, &rel, 4);
    for (int i = 5; i < len; ++i) p[i] = 0x90;
    Reprotect(at, len, old);
    Log("%s: installed at %08X -> %p", what, at, to);
    return true;
}

// Copy `len` position-independent prologue bytes into an executable stub that jumps back.
static void* MakeTrampoline(uintptr_t at, int len) {
    uint8_t* mem = reinterpret_cast<uint8_t*>(
        VirtualAlloc(nullptr, len + 5, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!mem) return nullptr;
    memcpy(mem, reinterpret_cast<void*>(at), len);
    mem[len] = 0xE9;
    int32_t rel = static_cast<int32_t>((at + len) - (reinterpret_cast<uintptr_t>(mem) + len + 5));
    memcpy(mem + len + 1, &rel, 4);
    return mem;
}

// Retarget an existing `call rel32` at `at` whose current destination is `oldTarget`.
static bool PatchCall(uintptr_t at, uintptr_t oldTarget, void* to, const char* what) {
    uint8_t* p = reinterpret_cast<uint8_t*>(at);
    if (p[0] != 0xE8) { Log("%s: no call at %08X -- NOT installed", what, at); return false; }
    int32_t cur = 0;
    memcpy(&cur, p + 1, 4);
    uintptr_t dest = at + 5 + cur;
    if (dest != oldTarget) {
        Log("%s: call at %08X goes to %08X, expected %08X -- NOT installed", what, at, dest, oldTarget);
        return false;
    }
    DWORD old;
    if (!Unprotect(at, 5, &old)) { Log("%s: VirtualProtect failed", what); return false; }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    memcpy(p + 1, &rel, 4);
    Reprotect(at, 5, old);
    Log("%s: call at %08X -> %p", what, at, to);
    return true;
}

// ---- DLC state ------------------------------------------------------------------------------------
// Which save set the pregame is looking at. The console answers this with the mounted package
// (ContentManager+888); PC has no package, so dinput8 reports where the player is:
//    1  the Epilogue's "Load game" (package mounted)    -> dlcSave, X saves
//    0  the main menu (package not mounted)             -> Save, base saves
//   -1  a game session is running                       -> follow the world (DLCWorldComponent)
static volatile LONG g_dlcMenuContext = -1;

// X360 sub_8247A870(sub_82468330(), 0xB98B6142): the current world carries a DLCWorldComponent.
//
// GAME THREAD ONLY. The save list and the autosave cleanup run on the save manager's worker
// thread (sub_8ED080), and calling sub_91D790 from there took the game down with a /GS failure
// (walks the world's component DArray and a per-thread handle mode through fs:2Ch). So the lookup
// runs in SaveLoadTick, which dinput8 calls from its game-thread tick, and every hook reads the
// cached answer. The world cannot change between that tick and a save: loading one tears the
// whole session down first.
static volatile LONG g_dlcInWorld = 0;

// NO ENGINE CALLS. sub_91D790 answers the question by calling vtable slot 6 (GetTypeHash) on every
// component until one matches; the engine only ever asks for hashes that exist, so it stops early.
// 0xB98B6142 is never reported by a PC slot 6, so the walk reached every component -- including
// ones being destroyed on the way back to the main menu -- and both crashes (the /GS failure in
// the save menu, the jump into a heap object on quit) were that walk. The same membership test is
// done here by reading memory only:
//   current world = last entry of the world stack   (sub_84D8D0: dword_F382E8 +72 buffer / +76 packed)
//   component list = world +88 buffer / +92 packed  (sub_91D790: this[22] / this[23])
//   element        = handle, object at *handle
// and a component is the DLCWorldComponent when its vtable pointer is the one dinput8 installed.
static uintptr_t g_lastWorld = 0;

static bool ReadU32(uintptr_t a, uint32_t* out) {
    if (a < 0x10000 || IsBadReadPtr(reinterpret_cast<void*>(a), 4)) return false;
    *out = *reinterpret_cast<uint32_t*>(a);
    return true;
}

static bool DlcActiveInWorldNow() {
    void* vt = g_host->DlcWorldComponentVtable ? g_host->DlcWorldComponentVtable() : nullptr;
    __try {
        uint32_t stack = 0, arr = 0, packed = 0, world = 0;
        if (!ReadU32(EXE(0x00F382E8), &stack) || !stack) return false;
        if (!ReadU32(stack + 72, &arr) || !ReadU32(stack + 76, &packed)) return false;
        uint32_t nWorlds = packed & 0x3FFF;
        if (!arr || !nWorlds) return false;
        if (!ReadU32(arr + 4 * (nWorlds - 1), &world) || !world) return false;
        uint32_t comps = 0, cpacked = 0;
        if (!ReadU32(world + 88, &comps) || !ReadU32(world + 92, &cpacked)) return false;
        uint32_t n = cpacked & 0x3FFF;
        bool found = false;
        for (uint32_t i = 0; vt && comps && i < n; ++i) {
            uint32_t h = 0, obj = 0, objVt = 0;
            if (!ReadU32(comps + 4 * i, &h) || !h) continue;
            if (!ReadU32(h, &obj) || !obj) continue;
            if (!ReadU32(obj, &objVt)) continue;
            if (objVt == reinterpret_cast<uint32_t>(vt)) { found = true; break; }
        }
        if (world != g_lastWorld) {
            g_lastWorld = world;
            Log("world %08X: %u component(s), DLCWorldComponent vtable %p -> %s",
                world, n, vt, found ? "PRESENT" : "absent");
        }
        return found;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool DlcActiveInWorld() {
    return g_dlcInWorld != 0;
}

// The content key the console would be using right now (sub_821D6848's "is a package mounted").
static bool EffectiveDlc() {
    LONG c = g_dlcMenuContext;
    if (c > 0)  return true;
    if (c == 0) return false;
    return DlcActiveInWorld();
}

// X360 sub_829BE990(name, buf, 5) -> sub_829B33F0: the text after the last '.', at most 4 chars.
static void SaveCodeOf(const char* name, char out[5]) {
    out[0] = 0;
    if (!name) return;
    const char* dot = strrchr(name, '.');
    if (!dot) return;
    strncpy_s(out, 5, dot + 1, _TRUNCATE);
}

// X360 sub_829BEB40(entry, key).
static bool SaveMatchesKey(const char* name, bool dlcKey) {
    char code[5];
    SaveCodeOf(name, code);
    if (!dlcKey) return code[0] != 'X';          // key "?O"
    return strncmp(code, "X", 1) == 0;           // key = package code "X"
}

// ---- 1. checkpoint code (sub_6D5790 <- X360 sub_82659E58) ----------------------------------------
static uintptr_t g_ret6D5799 = PC_SAVE_CODE + 9;

extern "C" bool __cdecl SaveCodeDlc(void* mgr, char** out) {
    if (!DlcActiveInWorld()) return false;
    uint32_t checkpoint = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(mgr) + 0x14C);
    const char* code;
    switch (checkpoint) {
        case 0x60AE0015u: code = "X01"; break;
        case 0x60AE0021u: code = "X02"; break;
        case 0x60AE0026u: code = "X03"; break;
        case 0x60AE002Bu: code = "X04"; break;
        case 0x60AE0030u: code = "X05"; break;
        case 0x60AE0035u: code = "X06"; break;
        case 0x60AE003Au: code = "X07"; break;
        case 0x60AE003Fu: code = "X08"; break;
        case 0x60AE0044u: code = "X09"; break;
        case 0x60AE0049u: code = "X0A"; break;
        case 0x60AE004Eu: code = "X0B"; break;
        default:          code = "X00"; break;
    }
    reinterpret_cast<void (__thiscall*)(char**, const char*)>(PC_ASSIGN_STRING)(out, code);
    static uint32_t s_last = 0xFFFFFFFFu;
    if (checkpoint != s_last) {
        s_last = checkpoint;
        Log("save code: DLC world, checkpoint %08X -> \"%s\"", checkpoint, code);
    }
    return true;
}

__declspec(naked) void SaveCodeEntry() {
    __asm {
        push ecx                        // keep `this`
        push dword ptr [esp+8]          // out (orig [esp+4])
        push ecx                        // mgr
        call SaveCodeDlc
        add  esp, 8
        pop  ecx
        test al, al
        jz   retail
        retn 4
    retail:
        push ebx                        // displaced: push ebx / mov ebx,ecx / mov eax,[ebx+150h]
        mov  ebx, ecx
        mov  eax, [ebx+150h]
        jmp  [g_ret6D5799]
    }
}

// ---- 2. autosave test (X360 sub_829BEA60) --------------------------------------------------------
// Replaces `strncmp(name, "AUTOSAV", 7)` wherever PC asks "is this the autosave". Callers only test
// the result against zero.
extern "C" int __cdecl AutosaveNameCmp(const char* s, const char* /*lit*/, size_t /*n*/) {
    if (!s) s = "";
    if (strncmp(s, "AUTOSAV", 7) == 0) return 0;
    if (strncmp(s, "AUTODLC", 7) == 0) return 0;
    return 1;
}

// ---- 3. post-load autosave name (sub_8F8AA0 <- X360 sub_823B8270) --------------------------------
static uintptr_t   g_ret8F8BC5  = PC_AUTOSAVE_PUSH + 5;
static const char* g_autoPicked = "AUTOSAV";

extern "C" void __cdecl PickAutosaveName() {
    bool dlc = DlcActiveInWorld();
    g_autoPicked = dlc ? "AUTODLC" : "AUTOSAV";
    Log("post-load autosave named \"%s\"", g_autoPicked);
}

__declspec(naked) void AutosaveNamePush() {
    __asm {
        pushad
        pushfd
        call PickAutosaveName
        popfd
        popad
        push dword ptr [g_autoPicked]
        jmp  [g_ret8F8BC5]
    }
}

// ---- 4. content-key filters ----------------------------------------------------------------------
// The enumeration result carries a DArray of 12-byte entries {char* name, wchar_t* title, u32 time}
// at +72 (buffer) / +76 (packed count, low 14 bits). The three consumers only read it, so the filter
// swaps in a filtered copy for the duration of the call and puts the original back.
struct EntrySwap {
    uint8_t*  result;
    uint32_t  buf;
    uint32_t  packed;
    uint32_t* copy;
    bool      active;
};

static void FilterEntries(void* result, bool dlcKey, EntrySwap* sw, const char* who) {
    sw->active = false;
    sw->copy = nullptr;
    if (!result || IsBadReadPtr(result, 80)) return;
    uint8_t* r = reinterpret_cast<uint8_t*>(result);
    uint32_t buf    = *reinterpret_cast<uint32_t*>(r + 72);
    uint32_t packed = *reinterpret_cast<uint32_t*>(r + 76);
    uint32_t count  = packed & 0x3FFF;
    if (!buf || !count || IsBadReadPtr(reinterpret_cast<void*>(buf), count * 12)) return;
    uint32_t* copy = static_cast<uint32_t*>(malloc(count * 12));
    if (!copy) return;
    uint32_t kept = 0;
    const uint32_t* src = reinterpret_cast<const uint32_t*>(buf);
    for (uint32_t i = 0; i < count; ++i) {
        const char* name = reinterpret_cast<const char*>(src[i * 3]);
        if (name && IsBadStringPtrA(name, 256)) name = nullptr;
        if (SaveMatchesKey(name ? name : "", dlcKey)) {
            memcpy(copy + kept * 3, src + i * 3, 12);
            ++kept;
        }
    }
    sw->result = r;
    sw->buf    = buf;
    sw->packed = packed;
    sw->copy   = copy;
    sw->active = true;
    *reinterpret_cast<uint32_t*>(r + 72) = reinterpret_cast<uint32_t>(copy);
    *reinterpret_cast<uint32_t*>(r + 76) = (packed & ~0x3FFFu) | kept;
    Log("%s: key %s kept %u of %u saves", who, dlcKey ? "\"X\"" : "\"?O\"", kept, count);
}

static void RestoreEntries(EntrySwap* sw) {
    if (!sw->active) return;
    *reinterpret_cast<uint32_t*>(sw->result + 72) = sw->buf;
    *reinterpret_cast<uint32_t*>(sw->result + 76) = sw->packed;
    free(sw->copy);
    sw->active = false;
}

static void* g_trampLoadList  = nullptr;
static void* g_trampSaveList  = nullptr;
static void* g_trampCleanup   = nullptr;

typedef int (__thiscall *ThisCall1)(void*, void*);

// __fastcall(ecx, edx, stack a2) pops the same 4 bytes as __thiscall(this, a2).
extern "C" int __fastcall LoadListWrap(void* self, void* /*edx*/, void* result) {
    EntrySwap sw;
    // Pregame Load Game: the console lists the mounted package's saves. Mounted == the Epilogue's
    // "Load game" was chosen; in-game it is the world's package.
    FilterEntries(result, EffectiveDlc(), &sw, "load list");
    int r = reinterpret_cast<ThisCall1>(g_trampLoadList)(self, result);
    RestoreEntries(&sw);
    return r;
}

extern "C" int __fastcall SaveListWrap(void* self, void* /*edx*/, void* result) {
    EntrySwap sw;
    FilterEntries(result, EffectiveDlc(), &sw, "save list");
    int r = reinterpret_cast<ThisCall1>(g_trampSaveList)(self, result);
    RestoreEntries(&sw);
    return r;
}

extern "C" int __fastcall AutosaveCleanupWrap(void* self, void* /*edx*/, void* result) {
    EntrySwap sw;
    FilterEntries(result, EffectiveDlc(), &sw, "autosave cleanup");
    int r = reinterpret_cast<ThisCall1>(g_trampCleanup)(self, result);
    RestoreEntries(&sw);
    return r;
}

// ---- 5. world of the save being loaded -----------------------------------------------------------
// On the console the world is switched BEFORE the load state (X360 Load Game update sub_8264C548
// sends a mounted-package selection through key 0x15, which posts the world change and waits). On
// PC that happens in dinput8's key-9 transition gate, so by the time LoadFromFile runs the world
// already matches the save. The launch options are only read at boot, so nothing is selected here.
extern "C" void __cdecl PreLoadFromFile(const char* source) {
    char code[5];
    SaveCodeOf(source, code);
    Log("LoadFromFile(\"%s\"): code \"%s\" (%s save, %s folder)", source ? source : "", code,
        code[0] == 'X' ? "Epilogue" : "base", EffectiveDlc() ? "dlcSave" : "Save");
}

// ---- 6. the Epilogue's own save folder -----------------------------------------------------------
// Every save-file path on PC is built from sub_8A3BE0 (L"<Documents>\\Prince of Persia\\Save\\",
// cached): the enumeration (sub_8EF0A0), naming (sub_8EF270), the free-space check (sub_8A9A50) and
// the save manager's startup (sub_8FC110). Its nine call sites are retargeted here, so while the
// Epilogue's package would be mounted every one of them sees <Documents>\Prince of Persia\dlcSave\.
static const uintptr_t PC_SAVE_DIR = EXE(0x008A3BE0);
static wchar_t     g_dlcSaveDir[MAX_PATH + 16];
static volatile LONG g_dlcSaveDirReady = 0;

// Set by EnumerateBothFolders on the save worker thread for its two passes: 1 = Save, 2 = dlcSave.
static volatile LONG  g_enumDir       = 0;
static volatile LONG  g_enumSkipClear = 0;
static volatile DWORD g_enumThread    = 0;

extern "C" const wchar_t* __cdecl SaveDirHook() {
    typedef const wchar_t* (__cdecl *SaveDirFn)();
    const wchar_t* base = reinterpret_cast<SaveDirFn>(PC_SAVE_DIR)();
    if (!base) return base;
    const LONG ov = (g_enumDir && GetCurrentThreadId() == g_enumThread) ? g_enumDir : 0;
    if (ov == 1) return base;
    if (ov == 0 && !EffectiveDlc()) return base;
    if (!g_dlcSaveDirReady) {
        const wchar_t* at = nullptr;
        for (const wchar_t* p = wcsstr(base, L"\\Save\\"); p; p = wcsstr(p + 1, L"\\Save\\")) at = p;
        if (!at) return base;
        size_t pre = static_cast<size_t>(at - base);
        wchar_t tmp[MAX_PATH + 16];
        if (pre + 16 >= _countof(tmp)) return base;
        memcpy(tmp, base, pre * sizeof(wchar_t));
        wcscpy_s(tmp + pre, _countof(tmp) - pre, L"\\dlcSave\\");
        CreateDirectoryW(tmp, nullptr);
        wcscpy_s(g_dlcSaveDir, tmp);
        InterlockedExchange(&g_dlcSaveDirReady, 1);
        Log("Epilogue save folder: %S", g_dlcSaveDir);
    }
    return g_dlcSaveDir;
}

__declspec(naked) void LoadFromFileCall() {
    __asm {
        // [esp] = return address, [esp+4] = source, [esp+8]/[esp+12] = functors, ecx = manager
        push ecx
        push dword ptr [esp+8]
        call PreLoadFromFile
        add  esp, 4
        pop  ecx
        mov  eax, PC_LOADFROMFILE
        jmp  eax
    }
}

// ---- 7. Epilogue save titles (X360 sub_82379E18, X branch) ----------------------------------------
// PC names a save by looking up loc key {0xBD569A60, crc32(code)} (sub_4E94A0) at every title site;
// "X01".."X0B" have no entry, so every Epilogue save became "NAME_ERROR". The console's X branch:
//   code -> region index      region manager slot 12 sub_8263ECF8 (X01 -> 13 .. X0B -> 23; PC's vtable
//                             0xD5A254 ends at slot 11 -- the slot was added for the DLC)
//   region index -> title     sub_82432410: table built in sub_824466C8, key {language, 0, index}
//   title                     save naming (sub_823B8270 autosave / sub_823B86F8 user save, flag 1):
//                               <content title> + L" - " + region
//                             load / save lists (sub_82676B58 / sub_82679CE8, flag 0): region
// PC's twins of those callers: sub_8F8AA0 / sub_8F8E10 / sub_6E09A0 / sub_6EA840 (naming) and
// sub_6ECD80 / sub_6EE5D0 (lists). The content title is the Epilogue's display name, "Epilogue".
// Both parts are localized like the console: the content title is the DLC's own WorldDisplayName
// for the current language (from dinput8, ABI 3), and the region comes from X360 sub_824466C8's
// table (indices 13..23, DLC_DIVISION_*), which dinput8 already ships as dlc_strings.inc.
#include "../dinput8/dlc_strings.inc"
static const wchar_t* const kEpilogueRegionEnglish[11] = {
    L"Entrance", L"Alleyway", L"Water Tank", L"Chimney", L"Hammam", L"Avenue",
    L"Garden", L"Tunnel", L"Tomb", L"Promenade", L"Ballroom",
};
static const uintptr_t PC_TITLE_LOOKUP = EXE(0x004E94A0);   // __thiscall(table, uint32 key[2]) -> entry, retn 4
static const uintptr_t PC_CUR_LANGUAGE = EXE(0x0051F1F0);   // __cdecl() -> language id (X360 sub_829ADAF8)
static const uint32_t  LOC_TABLE_SAVE_TITLES = 0xBD56F760u;   // pushed as -1118374048 at every title site

// A loc entry as the title sites read it: wide text at +12, inline when the capacity at +32 is < 8,
// else a pointer. Only ever handed to readers -- the table never owns these.
struct FakeLocEntry {
    uint32_t pad0[3];
    const wchar_t* text;      // +12
    uint32_t pad1[3];
    uint32_t size;            // +28
    uint32_t capacity;        // +32
};

static uint32_t Crc32(const char* s) {   // == PC sub_C403C0 (poly 0xEDB88320, init ~0, final ~)
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; ++s) {
        c ^= static_cast<uint8_t>(*s);
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static int CurrentLanguage() {
    __try { return reinterpret_cast<int (__cdecl*)()>(PC_CUR_LANGUAGE)(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
}

// The Epilogue's localized display name; L"Epilogue" when the host has none (yet).
static const wchar_t* EpilogueDisplayName() {
    const wchar_t* n = nullptr;
    if (g_host && g_host->DlcDisplayName) {
        __try { n = g_host->DlcDisplayName(); } __except (EXCEPTION_EXECUTE_HANDLER) { n = nullptr; }
    }
    return (n && *n) ? n : L"Epilogue";
}

// Region i (0 = X01 Entrance .. 10 = X0B Ballroom) in `lang`, English as the fallback.
static const wchar_t* EpilogueRegion(int i, int lang) {
    const wchar_t* eng = nullptr;
    for (const auto& r : kDlcStrings) {
        if (r.index != 13 + i) continue;
        if (r.lang == lang) return r.text;
        if (r.lang == 1) eng = r.text;
    }
    return eng ? eng : kEpilogueRegionEnglish[i];
}

// One immutable set of 22 titles per (language, display name). A new set is built when either
// changes and the old one is left alive: the save worker thread may still hold an entry from it.
struct TitleSet {
    int lang;
    const wchar_t* name;
    wchar_t buf[11][2][128];       // [code][0 = list form, 1 = naming form]
    FakeLocEntry entry[11][2];
};
static uint32_t g_codeCrc[11];
static TitleSet* volatile g_titles = nullptr;
static CRITICAL_SECTION g_titleLock;

static TitleSet* CurrentTitles() {
    const int lang = CurrentLanguage();
    const wchar_t* name = EpilogueDisplayName();
    TitleSet* t = g_titles;
    if (t && t->lang == lang && t->name == name) return t;
    EnterCriticalSection(&g_titleLock);
    t = g_titles;
    if (!t || t->lang != lang || t->name != name) {
        TitleSet* n = static_cast<TitleSet*>(calloc(1, sizeof(TitleSet)));
        if (n) {
            n->lang = lang; n->name = name;
            for (int i = 0; i < 11; ++i) {
                const wchar_t* region = EpilogueRegion(i, lang);
                swprintf_s(n->buf[i][0], L"%ls", region);
                swprintf_s(n->buf[i][1], L"%ls - %ls", name, region);
                for (int f = 0; f < 2; ++f) {
                    n->entry[i][f].text = n->buf[i][f];
                    n->entry[i][f].size = static_cast<uint32_t>(wcslen(n->buf[i][f]));
                    n->entry[i][f].capacity = 127;
                }
            }
            Log("titles: language %d, \"%S\" -> e.g. \"%S\"", lang, name, n->buf[0][1]);
            g_titles = n;          // the previous set is deliberately leaked (a few KB per change)
            t = n;
        }
    }
    LeaveCriticalSection(&g_titleLock);
    return t;
}

static void*    g_trampTitle = nullptr;

static bool InRange(uintptr_t a, uintptr_t lo, uintptr_t hi) { return a >= lo && a < hi; }

extern "C" void* __cdecl EpilogueTitleLookup(const uint32_t* key, uintptr_t ret) {
    if (!key || key[0] != LOC_TABLE_SAVE_TITLES) return nullptr;
    int i = 0;
    for (; i < 11; ++i) if (key[1] == g_codeCrc[i]) break;
    if (i == 11) return nullptr;
    const bool list = InRange(ret, EXE(0x006ECD80), EXE(0x006ED5D3)) || InRange(ret, EXE(0x006EE5D0), EXE(0x006EED00));
    TitleSet* t = CurrentTitles();
    if (!t) return nullptr;
    static int n = 0;
    if (n++ < 12)
        Log("title: X%02X -> \"%S\" (%s form, caller %08X)", i + 1,
            t->buf[i][list ? 0 : 1], list ? "list" : "save name", ret);
    return &t->entry[i][list ? 0 : 1];
}

__declspec(naked) void TitleLookupEntry() {
    __asm {
        push ecx                         // table (this)
        push dword ptr [esp+4]           // return address
        push dword ptr [esp+12]          // key (orig [esp+4])
        call EpilogueTitleLookup
        add  esp, 8
        pop  ecx
        test eax, eax
        jz   engine
        retn 4
    engine:
        jmp  [g_trampTitle]
    }
}

static void InstallTitles() {
    static const char* codes[11] = { "X01","X02","X03","X04","X05","X06","X07","X08","X09","X0A","X0B" };
    for (int i = 0; i < 11; ++i) g_codeCrc[i] = Crc32(codes[i]);
    static const uint8_t pro[6] = { 0x53, 0x55, 0x56, 0x8B, 0x71, 0x08 };
    if (memcmp(reinterpret_cast<void*>(PC_TITLE_LOOKUP), pro, 6) != 0) {
        Log("Epilogue titles: unexpected bytes at %08X -- NOT installed", PC_TITLE_LOOKUP);
        return;
    }
    g_trampTitle = MakeTrampoline(PC_TITLE_LOOKUP, 6);
    if (g_trampTitle) PatchJmp(PC_TITLE_LOOKUP, pro, 6, &TitleLookupEntry, "Epilogue titles (sub_4E94A0)");
}

// ---- 8. both save folders in the save list -------------------------------------------------------
// The save worker enumerates once (command 4, sub_8F4DC0 -> sub_8EF0A0) from sub_8A3BE0's folder and
// every list -- load, save, autosave cleanup -- filters that cache afterwards. The console has one
// storage device filtered by content key; with two folders the Epilogue's saves were never
// enumerated, so after every boot they were gone from its Load Game (log: key "X" kept 0 of 5).
// Each entry carries the full path (sub_8B29D0 stores the path it opened, sub_8B33B0 copies it), so
// load, overwrite and delete reach the right folder by themselves. So: enumerate Save, then enumerate
// dlcSave into the same list with the list reset (0x8EF0BE..0x8EF0ED) skipped.
static const uintptr_t PC_ENUMERATE      = EXE(0x008EF0A0);   // __thiscall(worker)
static const uintptr_t PC_ENUMERATE_CALL = EXE(0x008F4E8A);   // sub_8F4DC0 case 4
static const uintptr_t PC_ENUM_CLEAR     = EXE(0x008EF0BE);   // mov eax,[ebx+8] / lea ebp,[ebx+4]
static uintptr_t g_enumClearResume = EXE(0x008EF0C4);
static uintptr_t g_enumClearSkip   = EXE(0x008EF0EE);         // after `and dword ptr [ebp+4], 0FFFFC000h`

extern "C" int __cdecl EnumSkipClear() {
    return (g_enumSkipClear && GetCurrentThreadId() == g_enumThread) ? 1 : 0;
}

__declspec(naked) void EnumClearStub() {
    __asm {
        pushad
        pushfd
        call EnumSkipClear
        test eax, eax
        jnz  skip
        popfd
        popad
        mov  eax, [ebx+8]             // displaced
        lea  ebp, [ebx+4]             // displaced
        jmp  [g_enumClearResume]
    skip:
        popfd
        popad
        lea  ebp, [ebx+4]             // still needed: the file loop appends through ebp
        jmp  [g_enumClearSkip]
    }
}

extern "C" int __fastcall EnumerateBothFolders(void* self, void* /*edx*/) {
    typedef int (__thiscall *EnumFn)(void*);
    g_enumThread = GetCurrentThreadId();   // set before the flags below make it visible
    InterlockedExchange(&g_enumDir, 1);
    int r = reinterpret_cast<EnumFn>(PC_ENUMERATE)(self);
    const uint32_t nBase = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(self) + 8) & 0x3FFF;
    InterlockedExchange(&g_enumDir, 2);
    InterlockedExchange(&g_enumSkipClear, 1);
    __try { reinterpret_cast<EnumFn>(PC_ENUMERATE)(self); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("save enumeration: dlcSave pass FAULTED (%08X)", GetExceptionCode()); }
    InterlockedExchange(&g_enumSkipClear, 0);
    InterlockedExchange(&g_enumDir, 0);
    const uint32_t nAll = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(self) + 8) & 0x3FFF;
    Log("save enumeration: %u save(s) in Save, %u in dlcSave", nBase, nAll - nBase);
    return r;
}

// The save manager enumerates ONCE, in its constructor (sub_8FC920), long before dinput8 loads this
// DLL on its first tick -- so the hook above never saw that enumeration (log 2026-09-15: no
// "save enumeration" line, key "X" kept 0 of 5). Replay exactly what the constructor does, now that
// the hooks are in: listener flag +124 = 1, worker vt[5](0, 0) = request command 4, then pump
// vt[13](worker, mgr+4) until the completion callback (listener slot 1, sub_8A3F90) clears +124.
// Game thread (SaveLoadInit runs from dinput8's tick), so the manager's own queue cannot interleave.
static const uintptr_t PC_SAVE_MANAGER = EXE(0x00F45070);   // dword_F45070 (sub_8FC920 this)
static const uintptr_t PC_SAVE_WORKER  = EXE(0x00F3C700);   // dword_F3C700 (manager + 8)

static void ReenumerateSaves() {
    typedef int  (__thiscall *RequestFn)(void* worker, int a2, int a3);
    typedef void (__thiscall *PumpFn)(void* worker, void* listener);
    __try {
        uint8_t* mgr    = *reinterpret_cast<uint8_t**>(PC_SAVE_MANAGER);
        void*    worker = *reinterpret_cast<void**>(PC_SAVE_WORKER);
        if (!mgr || !worker) { Log("save re-enumeration: no save manager yet (%p / %p)", mgr, worker); return; }
        void** vt = *reinterpret_cast<void***>(worker);
        mgr[124] = 1;
        int r = reinterpret_cast<RequestFn>(vt[5])(worker, 0, 0);
        if (r == 6) { mgr[124] = 0; Log("save re-enumeration: worker busy -- skipped"); return; }
        DWORD t0 = GetTickCount();
        while (mgr[124] && GetTickCount() - t0 < 10000) {
            reinterpret_cast<PumpFn>(vt[13])(worker, mgr + 4);
            if (mgr[124]) Sleep(1);
        }
        if (mgr[124]) { mgr[124] = 0; Log("save re-enumeration: timed out after 10 s"); }
        else Log("save re-enumeration: done in %u ms", GetTickCount() - t0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("save re-enumeration FAULTED (%08X)", GetExceptionCode());
    }
}

static void InstallBothFolders() {
    static const uint8_t clearBytes[6] = { 0x8B, 0x43, 0x08, 0x8D, 0x6B, 0x04 };
    if (PatchJmp(PC_ENUM_CLEAR, clearBytes, 6, &EnumClearStub, "save enumeration list reset (sub_8EF0A0)") &&
        PatchCall(PC_ENUMERATE_CALL, PC_ENUMERATE, &EnumerateBothFolders, "save enumeration (both folders)"))
        ReenumerateSaves();
}

// ---- 9. Epilogue previews and loading-screen title (X360 sub_8265EC90 / sub_8265F710 / sub_826775F8) --
// The console added three DLC rules to the pregame menus:
//   Load Game list preview   sub_8265EC90 <-> PC sub_6E6D30: after the region codes, a save code starting
//                            with "X" -> "PreviewGeneric_MapSpec" from the preview set (+16); PC returns 0,
//                            so the list hid the picture for every Epilogue save.
//   loading-screen preview   sub_8265F710 <-> PC sub_6E80F0 (pregame branch): code "X" -> PreviewGeneric;
//                            no save name -> PreviewGeneric when a package is mounted (ContentManager+888),
//                            else PreviewIntoStorm.
//   loading-screen title     sub_826775F8 <-> PC sub_6ED7B0: when a package is mounted the title widget
//                            (+32 / PC +84) gets the package's display name through sub_8266FDC8 <-> PC
//                            sub_6B3AF0 instead of the region key (sub_82671FD0 <-> sub_6E7990, vt[156]).
// "Package mounted" is EffectiveDlc() (section header above); the Epilogue's display name is "Epilogue".
static const uintptr_t PC_LIST_PREVIEW    = EXE(0x006E6D30);   // __thiscall(this, entry), retn 4
static const uintptr_t PC_LOADING_PREVIEW = EXE(0x006E80F0);   // __thiscall(this, nameHolder), retn 4
static const uintptr_t PC_LOADING_SETUP   = EXE(0x006ED7B0);   // __thiscall(this), retn
static const uintptr_t PC_MAPSPEC_FIND    = EXE(0x00C2D340);   // __cdecl(set, const char* name) <- X360 sub_82A4AFF0
static const uintptr_t PC_WIDGET_SET_TEXT = EXE(0x006B3AF0);   // __thiscall(widget, const wstring&), retn 4

static void* g_trampListPreview    = nullptr;
static void* g_trampLoadingPreview = nullptr;
static void* g_trampLoadingSetup   = nullptr;

// X360 sub_829BE990(holder, buf, 5): the save code of the name a holder points at.
static bool HolderCodeIsX(const char* holder) {
    if (!holder || IsBadReadPtr(holder, 4)) return false;
    const char* name = *reinterpret_cast<const char* const*>(holder);
    if (!name || IsBadStringPtrA(name, 260)) return false;
    char code[5];
    SaveCodeOf(name, code);
    return code[0] == 'X';
}

static int GenericPreview(uint32_t set) {
    if (!set) return 0;
    __try {
        return reinterpret_cast<int (__cdecl*)(uint32_t, const char*)>(PC_MAPSPEC_FIND)(set, "PreviewGeneric_MapSpec");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

extern "C" int __fastcall ListPreviewWrap(uint32_t* self, void* /*edx*/, const char* entry) {
    int r = reinterpret_cast<int (__thiscall*)(uint32_t*, const char*)>(g_trampListPreview)(self, entry);
    // sub_8265EC90 returns 0 up front when there is no entry or no map set (+80 / PC +116).
    if (r || !self || !entry || !self[29] || !HolderCodeIsX(entry)) return r;
    const int g = GenericPreview(self[4]);   // X360 a1+16 -> PC this+16
    static int n = 0;
    if (n++ < 6) Log("load list preview: Epilogue save -> PreviewGeneric_MapSpec (%08X)", g);
    return g;
}

extern "C" int __fastcall LoadingPreviewWrap(uint8_t* self, void* /*edx*/, const char* holder) {
    if (self && self[329] == 0) {
        // PC's holder is the loader's current save name (sub_6ED7B0: v4+114), which a new game does not
        // clear -- an Epilogue New Game can still carry the last base-game save's name. With the package
        // mounted (context 1: the Epilogue's Load Game / New Game) the console only ever loads X content.
        const bool menuMounted = g_dlcMenuContext > 0;
        const bool generic = menuMounted || (holder ? HolderCodeIsX(holder) : EffectiveDlc());
        if (generic) {
            const int g = GenericPreview(*reinterpret_cast<uint32_t*>(self + 16));
            static int n = 0;
            if (n++ < 6)
                Log("loading screen preview: %s -> PreviewGeneric_MapSpec (%08X)",
                    menuMounted ? "Epilogue mounted" : holder ? "Epilogue save" : "Epilogue world, no save", g);
            // Only override when we actually HAVE a spec. Returning 0 here told the loading screen
            // "no preview image", i.e. draw nothing -- a black frame -- whenever the map set was not
            // resolvable yet at that instant. Falling through to the engine is never worse than
            // retail, and retail is what a failed lookup should leave you with.
            if (g) return g;
            static int z = 0;
            if (z++ < 4)
                Log("loading screen preview: PreviewGeneric_MapSpec not resolvable yet "
                    "(set=%08X) -- falling back to the engine's own preview instead of black",
                    *reinterpret_cast<uint32_t*>(self + 16));
        }
    }
    return reinterpret_cast<int (__thiscall*)(uint8_t*, const char*)>(g_trampLoadingPreview)(self, holder);
}

// The engine's wide string as sub_6AC650 / sub_6AC4F0 read it: +4 buffer (pointer once capacity >= 8),
// +20 length, +24 capacity. Read-only source for the widget's own copy.
struct EngineWideString {
    uint32_t       proxy;
    const wchar_t* ptr;
    uint32_t       pad[3];
    uint32_t       size;
    uint32_t       capacity;
};
// Refilled on every use from the localized display name (game thread). Capacity is kept >= 8 so
// the engine reads +4 as a pointer, not as an inline buffer.
static EngineWideString g_epilogueDisplayName = { 0, L"Epilogue", { 0, 0, 0 }, 8, 15 };

extern "C" void __fastcall LoadingSetupWrap(uint8_t* self, void* /*edx*/) {
    uint32_t* titleSlot = reinterpret_cast<uint32_t*>(self + 84);
    const uint32_t widget = self ? *titleSlot : 0;
    const bool mounted = widget && EffectiveDlc();
    if (mounted) *titleSlot = 0;                          // skip the region-key title (sub_6E7990 + vt[156])
    reinterpret_cast<void (__thiscall*)(uint8_t*)>(g_trampLoadingSetup)(self);
    if (!mounted) return;
    *titleSlot = widget;
    {
        const wchar_t* name = EpilogueDisplayName();
        const uint32_t len = static_cast<uint32_t>(wcslen(name));
        g_epilogueDisplayName.ptr = name;
        g_epilogueDisplayName.size = len;
        g_epilogueDisplayName.capacity = len < 15 ? 15 : len;
    }
    __try {
        reinterpret_cast<void (__thiscall*)(uint32_t, EngineWideString*)>(PC_WIDGET_SET_TEXT)(widget, &g_epilogueDisplayName);
        static int n = 0;
        if (n++ < 6) Log("loading screen title: Epilogue mounted -> \"%S\" (widget %08X)", g_epilogueDisplayName.ptr, widget);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("loading screen title: set text FAULTED (%08X)", GetExceptionCode());
    }
}

static void HookWithTrampoline(uintptr_t at, const uint8_t* pro, int len, void** tramp, void* to, const char* what) {
    if (memcmp(reinterpret_cast<void*>(at), pro, len) != 0) {
        Log("%s: unexpected bytes at %08X -- NOT installed", what, at);
        return;
    }
    *tramp = MakeTrampoline(at, len);
    if (*tramp) PatchJmp(at, pro, len, to, what);
}

static void InstallEpilogueLoadingUi() {
    static const uint8_t proList[7]    = { 0x83, 0xEC, 0x3C, 0x83, 0x79, 0x74, 0x00 };
    static const uint8_t proLoading[7] = { 0x83, 0xEC, 0x3C, 0x53, 0x55, 0x8B, 0xE9 };
    static const uint8_t proSetup[8]   = { 0x83, 0xEC, 0x08, 0x53, 0x56, 0x57, 0x8B, 0xF1 };
    HookWithTrampoline(PC_LIST_PREVIEW, proList, 7, &g_trampListPreview, &ListPreviewWrap,
                       "load list preview (sub_6E6D30)");
    HookWithTrampoline(PC_LOADING_PREVIEW, proLoading, 7, &g_trampLoadingPreview, &LoadingPreviewWrap,
                       "loading screen preview (sub_6E80F0)");
    HookWithTrampoline(PC_LOADING_SETUP, proSetup, 8, &g_trampLoadingSetup, &LoadingSetupWrap,
                       "loading screen title (sub_6ED7B0)");
}

// ---- exports --------------------------------------------------------------------------------------
extern "C" __declspec(dllexport) void SaveLoadSetDlcMenuContext(int on) {
    LONG v = on > 0 ? 1 : (on == 0 ? 0 : -1);
    LONG prev = InterlockedExchange(&g_dlcMenuContext, v);
    if (prev != v)
        Log("save context: %s", v > 0 ? "EPILOGUE (dlcSave, X saves)"
                              : v == 0 ? "MAIN MENU (Save, base saves)"
                                       : "GAME SESSION (follows the world)");
}

extern "C" __declspec(dllexport) int SaveLoadGetDlcMenuContext(void) {
    return static_cast<int>(g_dlcMenuContext);
}

// Game thread (dinput8's MissionWatchTick).
extern "C" __declspec(dllexport) void SaveLoadTick(void) {
    LONG now = DlcActiveInWorldNow() ? 1 : 0;
    LONG prev = InterlockedExchange(&g_dlcInWorld, now);
    if (prev != now)
        Log("current world %s a DLCWorldComponent", now ? "carries" : "does not carry");
}

extern "C" __declspec(dllexport) bool SaveLoadInit(const SaveLoadHost* host) {
    if (!host || host->abiVersion != SAVELOAD_ABI_VERSION || host->size < sizeof(SaveLoadHost))
        return false;
    g_host = host;
    InitializeCriticalSection(&g_titleLock);
    Log("saveload.dll init (ABI %u)", SAVELOAD_ABI_VERSION);

    static const uint8_t proSaveCode[9] = { 0x53, 0x8B, 0xD9, 0x8B, 0x83, 0x50, 0x01, 0x00, 0x00 };
    if (!host->CfgHas("SL_NO_SAVECODE"))
        PatchJmp(PC_SAVE_CODE, proSaveCode, 9, &SaveCodeEntry, "save code (sub_6D5790)");

    if (!host->CfgHas("SL_NO_AUTODLC")) {
        static const uintptr_t sites[] = { EXE(0x006ECE7B), EXE(0x006ECFBD), EXE(0x006ED141), EXE(0x006EE6ED),
                                           EXE(0x008F8C9B), EXE(0x008FC4BB) };
        for (uintptr_t s : sites) PatchCall(s, PC_STRNCMP, &AutosaveNameCmp, "autosave test");
        static const uint8_t pushAutosav[5] = { 0x68, 0x6C, 0xBC, 0xD5, 0x00 };
        static const uint8_t pushAutosavGog[5] = { 0x68, 0x44, 0xBD, 0xD5, 0x00 };
        PatchJmp(PC_AUTOSAVE_PUSH, exe::Pick(pushAutosav, pushAutosavGog), 5, &AutosaveNamePush, "post-load autosave name");
    }

    if (!host->CfgHas("SL_NO_FILTER")) {
        static const uint8_t proLoad[6]    = { 0x81, 0xEC, 0x90, 0x02, 0x00, 0x00 };
        static const uint8_t proSave[6]    = { 0x81, 0xEC, 0x8C, 0x02, 0x00, 0x00 };
        static const uint8_t proCleanup[5] = { 0x83, 0xEC, 0x08, 0x53, 0x55 };
        if (memcmp(reinterpret_cast<void*>(PC_LOAD_LIST), proLoad, 6) == 0) {
            g_trampLoadList = MakeTrampoline(PC_LOAD_LIST, 6);
            if (g_trampLoadList) PatchJmp(PC_LOAD_LIST, proLoad, 6, &LoadListWrap, "load list filter");
        } else Log("load list filter: unexpected bytes -- NOT installed");
        if (memcmp(reinterpret_cast<void*>(PC_SAVE_LIST), proSave, 6) == 0) {
            g_trampSaveList = MakeTrampoline(PC_SAVE_LIST, 6);
            if (g_trampSaveList) PatchJmp(PC_SAVE_LIST, proSave, 6, &SaveListWrap, "save list filter");
        } else Log("save list filter: unexpected bytes -- NOT installed");
        if (memcmp(reinterpret_cast<void*>(PC_AUTOSAVE_CLEANUP), proCleanup, 5) == 0) {
            g_trampCleanup = MakeTrampoline(PC_AUTOSAVE_CLEANUP, 5);
            if (g_trampCleanup)
                PatchJmp(PC_AUTOSAVE_CLEANUP, proCleanup, 5, &AutosaveCleanupWrap, "autosave cleanup filter");
        } else Log("autosave cleanup filter: unexpected bytes -- NOT installed");
    }

    if (!host->CfgHas("SL_NO_LOADWORLD"))
        PatchCall(PC_LOADFROMFILE_CALL, PC_LOADFROMFILE, &LoadFromFileCall, "load world select");

    if (!host->CfgHas("SL_NO_DLCSAVE_DIR")) {
        static const uintptr_t dirSites[] = { EXE(0x008A9A67), EXE(0x008A9A87), EXE(0x008A9AB5), EXE(0x008EF0B2), EXE(0x008EF0F6),
                                              EXE(0x008EF144), EXE(0x008EF2B5), EXE(0x008EF3A5), EXE(0x008FC174) };
        for (uintptr_t s : dirSites) PatchCall(s, PC_SAVE_DIR, &SaveDirHook, "save folder");
    }

    if (!host->CfgHas("SL_NO_TITLES"))
        InstallTitles();

    if (!host->CfgHas("SL_NO_EPILOGUE_LOADING_UI"))
        InstallEpilogueLoadingUi();

    if (!host->CfgHas("SL_NO_DLCSAVE_DIR") && !host->CfgHas("SL_NO_BOTH_FOLDERS"))
        InstallBothFolders();

    return true;
}

BOOL APIENTRY DllMain(HMODULE, DWORD, LPVOID) { return TRUE; }
