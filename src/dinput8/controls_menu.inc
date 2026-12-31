// Reset Camera key. The console resets the camera with R3 (Pad::PadButton StickRight, index 15); the PC
// binding tables never map a keyboard key to it, so the Define Controls screen has no such action.
//
// The Define Controls screen (widget vtable 0xD49D04, ctor sub_5EB1B0) shows one row (544 bytes) per
// action; a row lists the (pad button index, type) targets it owns and the screen prints the names of the
// keys bound to them, so a key mapped to (15, button) is exactly what a "Reset Camera" row would edit.
// Defaults come from off_E8FB20; the keyboard table is 0xD70588 (8-byte header + 32 x 56-byte entries, the
// list ends at an entry whose first byte is 0xFF). sub_878EE0 copies the table when the profile has no
// saved bindings of its own, which is also what Restore Defaults does.
//
// Step 1 (here): give the keyboard table a default key for button 15. Step 2: the screen row.
// DLC_NO_RESET_CAMERA turns this off; DLC_RESETCAM_KEY=<DirectInput scancode> picks the key (default 0x2D, X).

static const uintptr_t ADDR_KEYBOARD_DEFAULTS = EXE(0x00D70588);
static const uintptr_t ADDR_DEFCONTROLS_VT_SLOT = EXE(0x00D49D10);   // &vtable[...] holding sub_5ED5A0 (page refresh)
static const uintptr_t ADDR_DEFCONTROLS_REFRESH = EXE(0x005ED5A0);
static const size_t BIND_ENTRY_SIZE = 56;
static const size_t BIND_TABLE_HEADER = 8;
static const size_t BIND_TABLE_ENTRIES = 32;
static const uint32_t BIND_TARGET_STICKRIGHT_BUTTON = 0x0000040F;   // low byte = button 15, bits 8..11 = 4 (button)

static void PatchResetCameraKey() {
    uint8_t* table = reinterpret_cast<uint8_t*>(ADDR_KEYBOARD_DEFAULTS);
    uint8_t* entries = table + BIND_TABLE_HEADER;
    if (entries[0] != 0x11 || entries[1] != 0x22) {          // W, keyboard type
        Log("[ctrl] keyboard defaults at %08x do not look like the retail table (%02x %02x) -- left alone",
            static_cast<unsigned>(ADDR_KEYBOARD_DEFAULTS), entries[0], entries[1]);
        return;
    }
    size_t term = 0;
    while (term < BIND_TABLE_ENTRIES && entries[term * BIND_ENTRY_SIZE] != 0xFF) ++term;
    if (term + 1 >= BIND_TABLE_ENTRIES) {
        Log("[ctrl] keyboard defaults: no room for another entry (terminator at %u)", static_cast<unsigned>(term));
        return;
    }
    for (size_t i = 0; i < term; ++i) {
        uint32_t target = *reinterpret_cast<uint32_t*>(entries + i * BIND_ENTRY_SIZE + 52);
        if (target == BIND_TARGET_STICKRIGHT_BUTTON && entries[i * BIND_ENTRY_SIZE] != 0xFF) {
            Log("[ctrl] keyboard defaults already map button 15 (entry %u) -- nothing to add", static_cast<unsigned>(i));
            return;
        }
    }
    int key = static_cast<int>(CfgFloat("DLC_RESETCAM_KEY", 45.0f));   // DIK_X
    if (key < 1 || key > 0xDD) key = 45;

    DWORD oldProtect = 0;
    if (!VirtualProtect(table, BIND_TABLE_HEADER + BIND_TABLE_ENTRIES * BIND_ENTRY_SIZE, PAGE_READWRITE, &oldProtect)) {
        Log("[ctrl] VirtualProtect on the keyboard defaults failed (%lu)", GetLastError());
        return;
    }
    // the old terminator moves up one slot; the new entry copies a plain key entry (W) and retargets it
    memcpy(entries + (term + 1) * BIND_ENTRY_SIZE, entries + term * BIND_ENTRY_SIZE, BIND_ENTRY_SIZE);
    uint8_t* e = entries + term * BIND_ENTRY_SIZE;
    memcpy(e, entries, BIND_ENTRY_SIZE);
    e[0] = static_cast<uint8_t>(key);
    memset(e + 4, 0, 48);
    *reinterpret_cast<uint32_t*>(e + 52) = BIND_TARGET_STICKRIGHT_BUTTON;
    VirtualProtect(table, BIND_TABLE_HEADER + BIND_TABLE_ENTRIES * BIND_ENTRY_SIZE, oldProtect, &oldProtect);
    Log("[ctrl] keyboard defaults: scancode 0x%02x -> pad button 15 (Reset Camera) added as entry %u",
        key, static_cast<unsigned>(term));
}

// ---- read-only probe of the Define Controls page, to size step 2 --------------------------------------
// Logs what the refresh sees: how many rows the forge data gave it, how many list items the Magma list
// has, each row's targets and shown key text, and the raw bytes of the first list item.
typedef void(__thiscall* DefControlsRefreshFn)(void* self, int a2);
static DefControlsRefreshFn g_defControlsRefresh = reinterpret_cast<DefControlsRefreshFn>(ADDR_DEFCONTROLS_REFRESH);
static int g_defControlsProbed = 0;

static bool ReadDword(uintptr_t a, uint32_t* out) {
    __try { *out = *reinterpret_cast<uint32_t*>(a); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static void ProbeDefineControls(void* self) {
    uintptr_t me = reinterpret_cast<uintptr_t>(self);
    uint32_t list = 0, rowsObj = 0, vecBegin = 0, vecEnd = 0, rows = 0, rowCount = 0;
    ReadDword(me + 32, &list);
    ReadDword(me + 92, &rowsObj);
    if (list) { ReadDword(list + 128, &vecBegin); ReadDword(list + 132, &vecEnd); }
    uint32_t items = vecBegin ? (vecEnd - vecBegin) / 84 : 0;
    uint32_t rowData = 0, countWord = 0;
    if (rowsObj) { ReadDword(rowsObj, &rowData); ReadDword(rowsObj + 4, &countWord); }
    rowCount = countWord & 0x3FFF;
    (void)rows;
    Log("[ctrl] DefineControls refresh: this=%p list=%08x items=%u rowsObj=%08x rows=%u (cap %u, flags %08x)",
        self, list, items, rowsObj, rowCount, (countWord >> 14) & 0x3FFF, countWord & 0xF0000000);
    for (uint32_t r = 0; r < rowCount && r < 40; ++r) {
        uintptr_t row = rowData + r * 544;
        uint32_t pairs = 0, pairsCount = 0, bindCount = 0;
        ReadDword(row, &pairs);
        ReadDword(row + 4, &pairsCount);
        ReadDword(row + 540, &bindCount);
        char text[160] = {0};
        __try {
            const wchar_t* w = reinterpret_cast<const wchar_t*>(row + 22);
            for (int i = 0; i < 150 && w[i]; ++i) text[i] = w[i] < 128 ? static_cast<char>(w[i]) : '?';
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        char tg[96] = {0};
        int n = 0;
        for (uint32_t p = 0; p < (pairsCount & 0x3FFF) && p < 6 && n < 80; ++p) {
            uint32_t a = 0, b = 0;
            ReadDword(pairs + p * 8, &a); ReadDword(pairs + p * 8 + 4, &b);
            n += snprintf(tg + n, sizeof(tg) - n, "(%u,%u) ", a, b);
        }
        Log("[ctrl]   row %2u: targets %s| bound=%u text=\"%s\"", r, tg, bindCount & 0x3FFF, text);
    }
    if (vecBegin) {
        char hex[84 * 3 + 1] = {0};
        __try {
            for (int i = 0; i < 84; ++i) snprintf(hex + i * 3, 4, "%02x ", reinterpret_cast<uint8_t*>(vecBegin)[i]);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        Log("[ctrl]   list item 0 (84 B): %s", hex);
    }
}

static void __fastcall DefControlsRefreshHook(void* self, void* /*edx*/, int a2) {
    if (g_defControlsProbed < 3) {
        ++g_defControlsProbed;
        ProbeDefineControls(self);
    }
    g_defControlsRefresh(self, a2);
}

static void PatchDefineControlsProbe() {
    uint32_t* slot = reinterpret_cast<uint32_t*>(ADDR_DEFCONTROLS_VT_SLOT);
    if (*slot != ADDR_DEFCONTROLS_REFRESH) {
        Log("[ctrl] Define Controls vtable slot holds %08x, expected %08x -- probe not installed", *slot,
            static_cast<unsigned>(ADDR_DEFCONTROLS_REFRESH));
        return;
    }
    DWORD oldProtect = 0;
    if (!VirtualProtect(slot, 4, PAGE_READWRITE, &oldProtect)) return;
    *slot = reinterpret_cast<uint32_t>(&DefControlsRefreshHook);
    VirtualProtect(slot, 4, oldProtect, &oldProtect);
    Log("[ctrl] Define Controls page probe installed");
}

// ---- the Reset Camera row ---------------------------------------------------------------------------
// The rows are not forge data: sub_60D0A0 builds all 16 in code on every open (sub_5D79D0(index, type,
// assets) = one row; sub_5B0AA0 gives it its label key + icon from the target: type 0 = left stick,
// type 1 = right stick with PC_right_thumbstick_MapSpec, buttons 0..13 their own, 14/15 nothing), pushes
// them into the rows vector at +0x5C, and sub_60DBD0 then makes one list item per row.
// So: hook sub_60D0A0, let it finish, then push a row for (15, button) with the right-stick icon and
// the "Move Camera Right" label key (an unresolved key makes sub_C2D0D0 fail), moved to sit under it;
// hook sub_60DBD0, let it build the items, and overwrite that item's label column with "Reset Camera".
static const uintptr_t ADDR_DEFCONTROLS_ROWS  = EXE(0x0060D0A0);
static const uintptr_t ADDR_DEFCONTROLS_BUILD = EXE(0x0060DBD0);
static const uintptr_t ADDR_ALLOCATOR_GLOBAL  = EXE(0x00F37420);
static const size_t ROW_SIZE = 544;
static const int ROW_AFTER = 9;                       // "Move Camera Right" (targets (1,3))
static const wchar_t kResetCameraLabel[] = L"Reset Camera";

typedef char(__thiscall* DefControlsRowsFn)(void* self);
typedef void(__thiscall* DefControlsBuildFn)(void* self);
static DefControlsRowsFn  g_defControlsRows  = nullptr;
static DefControlsBuildFn g_defControlsBuild = nullptr;
typedef int(__thiscall* ListSetTextFn)(void* list, short index, char column, const wchar_t* text);   // sub_C2B250, ecx = the list (page+32)
typedef void*(__thiscall* RowCtorFn)(void* row, int index, int type, void* assets);     // sub_5D79D0, retn 0Ch
typedef void*(__stdcall* AssetByNameFn)(void* assets, const char* name);                // sub_C2D340
typedef uint32_t(__thiscall* VecGrowSizeFn)(void* vec);                                 // sub_402DD0
typedef void(__thiscall* VecReserveFn)(void* vec, uint32_t cap, uint32_t allocator);    // sub_5F0C70, retn 8
typedef void(__thiscall* RowCopyFn)(void* dst, const void* src);                        // sub_5EB5C0
typedef void(__thiscall* RowDtorFn)(void* row);                                          // sub_5CDEE0

static bool RowHasTarget(const uint8_t* row, int a, int b) {
    uint32_t pairs = *reinterpret_cast<const uint32_t*>(row);
    uint32_t n = *reinterpret_cast<const uint32_t*>(row + 4) & 0x3FFF;
    for (uint32_t i = 0; pairs && i < n; ++i) {
        const int* p = reinterpret_cast<const int*>(pairs) + i * 2;
        if (p[0] == a && p[1] == b) return true;
    }
    return false;
}

static bool AppendResetCameraRow(void* self) {
    uint8_t* me = reinterpret_cast<uint8_t*>(self);
    uint8_t* vec = *reinterpret_cast<uint8_t**>(me + 0x5C);
    void* assets = *reinterpret_cast<void**>(me + 0x44);
    if (!vec || !assets) return false;
    uint32_t count = *reinterpret_cast<uint32_t*>(vec + 4) & 0x3FFF;
    uint8_t* data = *reinterpret_cast<uint8_t**>(vec);
    if (!data || count != 16 || !RowHasTarget(data + ROW_AFTER * ROW_SIZE, 1, 3)) {
        Log("[ctrl] rows vector is not the retail 16-row list (count %u) -- Reset Camera row not added", count);
        return false;
    }
    __declspec(align(16)) uint8_t row[ROW_SIZE];
    memset(row, 0, sizeof(row));
    reinterpret_cast<RowCtorFn>(EXE(0x005D79D0))(row, 15, 4, assets);
    // right-stick icon and char code (as sub_5B0AA0 gives the camera rows), camera label key
    *reinterpret_cast<void**>(row + 16)    = reinterpret_cast<AssetByNameFn>(EXE(0x00C2D340))(assets, "PC_right_thumbstick_MapSpec");
    *reinterpret_cast<uint16_t*>(row + 20) = 287;
    memcpy(row + 8, data + ROW_AFTER * ROW_SIZE + 8, 8);

    const uint32_t alloc = *reinterpret_cast<uint32_t*>(ADDR_ALLOCATOR_GLOBAL);
    uint32_t w = *reinterpret_cast<uint32_t*>(vec + 4);
    if ((w & 0x3FFF) + 1 > ((w >> 14) & 0x3FFF)) {
        uint32_t cap = reinterpret_cast<VecGrowSizeFn>(EXE(0x00402DD0))(vec);
        reinterpret_cast<VecReserveFn>(EXE(0x005F0C70))(vec, cap, alloc);
    }
    w = *reinterpret_cast<uint32_t*>(vec + 4);
    uint32_t n = (w & 0x3FFF) + 1;
    *reinterpret_cast<uint32_t*>(vec + 4) = ((n ^ w) & 0x3FFF) ^ w;
    data = *reinterpret_cast<uint8_t**>(vec);
    reinterpret_cast<RowCopyFn>(EXE(0x005EB5C0))(data + (n - 1) * ROW_SIZE, row);
    reinterpret_cast<RowDtorFn>(EXE(0x005CDEE0))(row);
    // move the new last row up under "Move Camera Right" (plain byte moves: ownership travels with them)
    __declspec(align(16)) uint8_t last[ROW_SIZE];
    uint8_t* at = data + (ROW_AFTER + 1) * ROW_SIZE;
    memcpy(last, data + (n - 1) * ROW_SIZE, ROW_SIZE);
    memmove(at + ROW_SIZE, at, (n - 1 - (ROW_AFTER + 1)) * ROW_SIZE);
    memcpy(at, last, ROW_SIZE);
    Log("[ctrl] Reset Camera row added at %d (rows %u -> %u)", ROW_AFTER + 1, n - 1, n);
    return true;
}

static char __fastcall DefControlsRowsHook(void* self, void* /*edx*/) {
    char r = g_defControlsRows(self);
    if (r) {
        __try { AppendResetCameraRow(self); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[ctrl] row append faulted (%08lx)", GetExceptionCode()); }
    }
    return r;
}

static uint32_t ListItemCount(void* self) {
    uint32_t list = 0, b = 0, e = 0;
    ReadDword(reinterpret_cast<uintptr_t>(self) + 32, &list);
    if (list) { ReadDword(list + 128, &b); ReadDword(list + 132, &e); }
    return b ? (e - b) / 84 : 0;
}

static void __fastcall DefControlsBuildHook(void* self, void* /*edx*/) {
    uint32_t before = 0;
    __try { before = ListItemCount(self); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_defControlsBuild(self);
    if (before != 0) return;                       // the list already had its items: nothing was built
    __try {
        uint8_t* rowsObj = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(self) + 92);
        uint8_t* data = rowsObj ? *reinterpret_cast<uint8_t**>(rowsObj) : nullptr;
        uint32_t rows = rowsObj ? (*reinterpret_cast<uint32_t*>(rowsObj + 4) & 0x3FFF) : 0;
        uint8_t* cols = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(self) + 48);
        uint32_t after = ListItemCount(self);
        if (!data || !cols || rows <= static_cast<uint32_t>(ROW_AFTER + 1) || after != rows) return;
        if (!RowHasTarget(data + (ROW_AFTER + 1) * ROW_SIZE, 15, 4)) return;
        void* list = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(self) + 32);
        reinterpret_cast<ListSetTextFn>(EXE(0x00C2B250))(list, static_cast<short>(ROW_AFTER + 1), static_cast<char>(cols[0]),
                                                    kResetCameraLabel);
        Log("[ctrl] Reset Camera item labelled (items %u)", after);
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[ctrl] row label faulted (%08lx)", GetExceptionCode()); }
}

// 5-byte jump over `stolen` bytes at fn; the trampoline replays them (a rel32 call among them is rebased)
static void* HookFunction(uintptr_t fn, const uint8_t* expect, size_t stolen, int callAt, void* hook) {
    uint8_t* f = reinterpret_cast<uint8_t*>(fn);
    if (memcmp(f, expect, callAt >= 0 ? static_cast<size_t>(callAt) + 1 : stolen) != 0) return nullptr;
    uint8_t* tramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) return nullptr;
    memcpy(tramp, f, stolen);
    if (callAt >= 0) {
        int32_t rel = *reinterpret_cast<int32_t*>(f + callAt + 1);
        uintptr_t target = fn + callAt + 5 + rel;
        *reinterpret_cast<int32_t*>(tramp + callAt + 1) = static_cast<int32_t>(target - (reinterpret_cast<uintptr_t>(tramp) + callAt + 5));
    }
    tramp[stolen] = 0xE9;
    *reinterpret_cast<int32_t*>(tramp + stolen + 1) = static_cast<int32_t>(fn + stolen - (reinterpret_cast<uintptr_t>(tramp) + stolen + 5));
    DWORD oldProtect = 0;
    if (!VirtualProtect(f, stolen, PAGE_EXECUTE_READWRITE, &oldProtect)) return nullptr;
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (fn + 5));
    for (size_t i = 5; i < stolen; ++i) f[i] = 0x90;
    VirtualProtect(f, stolen, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), f, stolen);
    return tramp;
}

static void PatchDefineControlsBuild() {
    static const uint8_t rowsPro[6]  = { 0xB8, 0x10, 0x22, 0x00, 0x00, 0xE8 };      // mov eax,2210h / call __alloca_probe
    static const uint8_t buildPro[7] = { 0x51, 0x53, 0x55, 0x56, 0x57, 0x8B, 0xF1 };
    void* t1 = HookFunction(ADDR_DEFCONTROLS_ROWS, rowsPro, 10, 5, reinterpret_cast<void*>(&DefControlsRowsHook));
    void* t2 = HookFunction(ADDR_DEFCONTROLS_BUILD, buildPro, 7, -1, reinterpret_cast<void*>(&DefControlsBuildHook));
    g_defControlsRows  = reinterpret_cast<DefControlsRowsFn>(t1);
    g_defControlsBuild = reinterpret_cast<DefControlsBuildFn>(t2);
    Log("[ctrl] Define Controls hooks: rows %s, list builder %s", t1 ? "ok" : "NOT installed", t2 ? "ok" : "NOT installed");
}

static void PatchResetCamera() {
    if (CfgHas("DLC_NO_RESET_CAMERA")) {
        Log("[ctrl] DLC_NO_RESET_CAMERA set: no Reset Camera key is added");
        return;
    }
    PatchResetCameraKey();
    PatchDefineControlsProbe();
    PatchDefineControlsBuild();
}
