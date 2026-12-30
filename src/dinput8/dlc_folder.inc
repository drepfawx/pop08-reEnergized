// The DLC's files live in a `dlc` folder next to the exe: the DLC forges (DataPC_DLCWorld,
// DataPC_lod_dlc, DataPC_StreamedSounds*_dlc) and the helper DLLs. dinput8.dll stays beside the exe,
// since the game loads it from there.
//
// Forges are found two ways, and both end in kernel32:
//   * the boot scan sub_88C6D0 enumerates "game:" for "*PC*.forge" (format 0xD77DFC) and mounts
//     every archive not in its retail table (0xE8EC74); that is how the DLC forges get mounted;
//   * archive opens (sub_518400: "%s%s" with the data-dir prefix at 0xF33534, plus the "game:%s"
//     handle) and the streamed-sound mounts open the file by name.
// So the exe's FindFirstFile/FindNextFile/FindClose and CreateFile imports are redirected:
//   * a *.forge scan of a folder also lists that folder's dlc\ (names not already listed);
//   * a .forge open that fails because the file is missing retries <folder>\dlc\<name>.
// Files left in the game folder keep working: the game folder always wins.
//
// Off until InstallPatches runs: the game must never see the DLC forges without the DLC classes
// registered (it creates an unknown class as null and calls through it while booting).
static bool g_dlcFolderOn = false;

static bool IsForgeName(const char* n) {
    size_t l = strlen(n);
    return l > 6 && _stricmp(n + l - 6, ".forge") == 0;
}
static bool IsForgeNameW(const wchar_t* n) {
    size_t l = wcslen(n);
    return l > 6 && _wcsicmp(n + l - 6, L".forge") == 0;
}

// "<dir>\<name>" -> "<dir>\dlc\<name>"; false if there is no directory part or no room
static bool DlcSiblingA(const char* path, char* out, size_t cap) {
    if (!g_dlcFolderOn) return false;
    const char* s = strrchr(path, '\\');
    const char* f = strrchr(path, '/');
    if (f > s) s = f;
    size_t dirLen = s ? static_cast<size_t>(s - path + 1) : 0;
    if (dirLen + 4 + strlen(path + dirLen) + 1 > cap) return false;
    memcpy(out, path, dirLen);
    memcpy(out + dirLen, "dlc\\", 4);
    strcpy_s(out + dirLen + 4, cap - dirLen - 4, path + dirLen);
    return true;
}
static bool DlcSiblingW(const wchar_t* path, wchar_t* out, size_t cap) {
    if (!g_dlcFolderOn) return false;
    const wchar_t* s = wcsrchr(path, L'\\');
    const wchar_t* f = wcsrchr(path, L'/');
    if (f > s) s = f;
    size_t dirLen = s ? static_cast<size_t>(s - path + 1) : 0;
    if (dirLen + 4 + wcslen(path + dirLen) + 1 > cap) return false;
    memcpy(out, path, dirLen * sizeof(wchar_t));
    memcpy(out + dirLen, L"dlc\\", 4 * sizeof(wchar_t));
    wcscpy_s(out + dirLen + 4, cap - dirLen - 4, path + dirLen);
    return true;
}

typedef HANDLE (WINAPI* CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE (WINAPI* CreateFileW_t)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE (WINAPI* FindFirstFileA_t)(LPCSTR, LPWIN32_FIND_DATAA);
typedef HANDLE (WINAPI* FindFirstFileW_t)(LPCWSTR, LPWIN32_FIND_DATAW);
typedef BOOL   (WINAPI* FindNextFileA_t)(HANDLE, LPWIN32_FIND_DATAA);
typedef BOOL   (WINAPI* FindNextFileW_t)(HANDLE, LPWIN32_FIND_DATAW);
typedef BOOL   (WINAPI* FindClose_t)(HANDLE);

static CreateFileA_t    g_realCreateFileA    = nullptr;
static CreateFileW_t    g_realCreateFileW    = nullptr;
static FindFirstFileA_t g_realFindFirstFileA = nullptr;
static FindFirstFileW_t g_realFindFirstFileW = nullptr;
static FindNextFileA_t  g_realFindNextFileA  = nullptr;
static FindNextFileW_t  g_realFindNextFileW  = nullptr;
static FindClose_t      g_realFindClose      = nullptr;

static HANDLE WINAPI DlcCreateFileA(LPCSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                   DWORD disp, DWORD flags, HANDLE tmpl) {
    HANDLE h = g_realCreateFileA(name, acc, share, sa, disp, flags, tmpl);
    if (h == INVALID_HANDLE_VALUE && name && IsForgeName(name)) {
        const DWORD err = GetLastError();
        char alt[MAX_PATH];
        if ((err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) && DlcSiblingA(name, alt, MAX_PATH)) {
            HANDLE h2 = g_realCreateFileA(alt, acc, share, sa, disp, flags, tmpl);
            if (h2 != INVALID_HANDLE_VALUE) return h2;
        }
        SetLastError(err);
    }
    return h;
}

static HANDLE WINAPI DlcCreateFileW(LPCWSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                   DWORD disp, DWORD flags, HANDLE tmpl) {
    HANDLE h = g_realCreateFileW(name, acc, share, sa, disp, flags, tmpl);
    if (h == INVALID_HANDLE_VALUE && name && IsForgeNameW(name)) {
        const DWORD err = GetLastError();
        wchar_t alt[MAX_PATH];
        if ((err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) && DlcSiblingW(name, alt, MAX_PATH)) {
            HANDLE h2 = g_realCreateFileW(alt, acc, share, sa, disp, flags, tmpl);
            if (h2 != INVALID_HANDLE_VALUE) return h2;
        }
        SetLastError(err);
    }
    return h;
}

// A merged *.forge scan: both folders are listed up front (game folder first, then dlc\ entries whose
// names were not already listed) and handed out one by one through a handle that points at the list.
template <typename FD> struct DlcFind {
    uint32_t magic;            // 'DLCF'
    int      n, next;
    FD       items[256];
};
static const uint32_t DLCFIND_MAGIC = 0x46434C44;

template <typename FD> static DlcFind<FD>* AsDlcFind(HANDLE h) {
    if (!h || h == INVALID_HANDLE_VALUE) return nullptr;
    DlcFind<FD>* f = reinterpret_cast<DlcFind<FD>*>(h);
    __try { return f->magic == DLCFIND_MAGIC ? f : nullptr; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

static bool IsForgeFile(const char* n)    { return IsForgeName(n); }
static bool IsForgeFile(const wchar_t* n) { return IsForgeNameW(n); }
static bool NameLess(const char* a, const char* b)       { return _stricmp(a, b) < 0; }
static bool NameLess(const wchar_t* a, const wchar_t* b) { return _wcsicmp(a, b) < 0; }
static bool SameName(const char* a, const char* b)       { return _stricmp(a, b) == 0; }
static bool SameName(const wchar_t* a, const wchar_t* b) { return _wcsicmp(a, b) == 0; }

template <typename FD, typename CH, typename FF, typename FN>
static HANDLE DlcFindFirst(const CH* pat, const CH* alt, FD* fd, FF first, FN nextFn) {
    FD tmp;
    HANDLE d = first(alt, &tmp);
    if (d == INVALID_HANDLE_VALUE) return first(pat, fd);   // no dlc\ matches: plain scan
    DlcFind<FD>* f = static_cast<DlcFind<FD>*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DlcFind<FD>)));
    if (!f) { g_realFindClose(d); return first(pat, fd); }
    f->magic = DLCFIND_MAGIC;
    HANDLE b = first(pat, &f->items[0]);
    if (b != INVALID_HANDLE_VALUE) {
        f->n = 1;
        while (f->n < 256 && nextFn(b, &f->items[f->n])) ++f->n;
        g_realFindClose(b);
    }
    const int baseN = f->n;
    do {
        if ((tmp.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !IsForgeFile(tmp.cFileName)) continue;
        bool dup = false;
        for (int i = 0; i < baseN && !dup; ++i) dup = SameName(f->items[i].cFileName, tmp.cFileName);
        if (!dup && f->n < 256) f->items[f->n++] = tmp;
    } while (nextFn(d, &tmp));
    g_realFindClose(d);
    // NTFS lists a folder in case-insensitive name order, and the boot mount depends on that order
    // (DataPC_DLCWorld before DataPC_POP0WORLD): sort the merged list the same way
    for (int i = 1; i < f->n; ++i) {
        FD key = f->items[i];
        int j = i - 1;
        while (j >= 0 && NameLess(key.cFileName, f->items[j].cFileName)) { f->items[j + 1] = f->items[j]; --j; }
        f->items[j + 1] = key;
    }
    if (f->n == 0) {
        HeapFree(GetProcessHeap(), 0, f);
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    *fd = f->items[0];
    f->next = 1;
    return reinterpret_cast<HANDLE>(f);
}

// Any wildcard search qualifies (the engine's scan pattern is not necessarily "*.forge"); only .forge
// files are taken from dlc\. Each distinct pattern is logged once.
static HANDLE WINAPI DlcFindFirstFileA(LPCSTR pat, LPWIN32_FIND_DATAA fd) {
    char alt[MAX_PATH];
    if (pat && !strpbrk(pat, "*?") && IsForgeName(pat)) {     // exact-name lookup (a stat)
        HANDLE h = g_realFindFirstFileA(pat, fd);
        if (h == INVALID_HANDLE_VALUE && DlcSiblingA(pat, alt, MAX_PATH)) {
            const DWORD err = GetLastError();
            h = g_realFindFirstFileA(alt, fd);
            if (h == INVALID_HANDLE_VALUE) SetLastError(err);
        }
        return h;
    }
    if (!pat || !strpbrk(pat, "*?") || !DlcSiblingA(pat, alt, MAX_PATH)) return g_realFindFirstFileA(pat, fd);
    return DlcFindFirst(pat, (const char*)alt, fd, g_realFindFirstFileA, g_realFindNextFileA);
}
static HANDLE WINAPI DlcFindFirstFileW(LPCWSTR pat, LPWIN32_FIND_DATAW fd) {
    wchar_t alt[MAX_PATH];
    if (pat && !wcspbrk(pat, L"*?") && IsForgeNameW(pat)) {    // exact-name lookup (a stat)
        HANDLE h = g_realFindFirstFileW(pat, fd);
        if (h == INVALID_HANDLE_VALUE && DlcSiblingW(pat, alt, MAX_PATH)) {
            const DWORD err = GetLastError();
            h = g_realFindFirstFileW(alt, fd);
            if (h == INVALID_HANDLE_VALUE) SetLastError(err);
        }
        return h;
    }
    if (!pat || !wcspbrk(pat, L"*?") || !DlcSiblingW(pat, alt, MAX_PATH)) return g_realFindFirstFileW(pat, fd);
    return DlcFindFirst(pat, (const wchar_t*)alt, fd, g_realFindFirstFileW, g_realFindNextFileW);
}

template <typename FD> static bool DlcFindNext(HANDLE h, FD* fd, BOOL* out) {
    DlcFind<FD>* f = AsDlcFind<FD>(h);
    if (!f) return false;
    if (f->next < f->n) { *fd = f->items[f->next++]; *out = TRUE; }
    else { SetLastError(ERROR_NO_MORE_FILES); *out = FALSE; }
    return true;
}
static BOOL WINAPI DlcFindNextFileA(HANDLE h, LPWIN32_FIND_DATAA fd) {
    BOOL r; return DlcFindNext(h, fd, &r) ? r : g_realFindNextFileA(h, fd);
}
static BOOL WINAPI DlcFindNextFileW(HANDLE h, LPWIN32_FIND_DATAW fd) {
    BOOL r; return DlcFindNext(h, fd, &r) ? r : g_realFindNextFileW(h, fd);
}
static BOOL WINAPI DlcFindClose(HANDLE h) {
    // the magic sits at offset 0 of both list types
    if (AsDlcFind<WIN32_FIND_DATAA>(h)) {
        reinterpret_cast<uint32_t*>(h)[0] = 0;
        HeapFree(GetProcessHeap(), 0, h);
        return TRUE;
    }
    return g_realFindClose(h);
}

// The VFS disk backend's exists / is-file checks (sub_ACEA70 and its sibling) call GetFileAttributesA.
typedef DWORD (WINAPI* GetFileAttributesA_t)(LPCSTR);
typedef DWORD (WINAPI* GetFileAttributesW_t)(LPCWSTR);
static GetFileAttributesA_t g_realGetFileAttributesA = nullptr;
static GetFileAttributesW_t g_realGetFileAttributesW = nullptr;

static DWORD WINAPI DlcGetFileAttributesA(LPCSTR name) {
    DWORD a = g_realGetFileAttributesA(name);
    if (a == INVALID_FILE_ATTRIBUTES && name && IsForgeName(name)) {
        const DWORD err = GetLastError();
        char alt[MAX_PATH];
        if (DlcSiblingA(name, alt, MAX_PATH)) {
            DWORD b = g_realGetFileAttributesA(alt);
            if (b != INVALID_FILE_ATTRIBUTES) return b;
        }
        SetLastError(err);
    }
    return a;
}
static DWORD WINAPI DlcGetFileAttributesW(LPCWSTR name) {
    DWORD a = g_realGetFileAttributesW(name);
    if (a == INVALID_FILE_ATTRIBUTES && name && IsForgeNameW(name)) {
        const DWORD err = GetLastError();
        wchar_t alt[MAX_PATH];
        if (DlcSiblingW(name, alt, MAX_PATH)) {
            DWORD b = g_realGetFileAttributesW(alt);
            if (b != INVALID_FILE_ATTRIBUTES) return b;
        }
        SetLastError(err);
    }
    return a;
}

// Patch the exe's kernel32 import slots for the functions above.
static void PatchDlcFolderImports() {
    uint8_t* base = reinterpret_cast<uint8_t*>(GetModuleHandleA(nullptr));
    IMAGE_NT_HEADERS* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    struct Slot { const char* name; void* hook; void** real; } slots[] = {
        { "CreateFileA",    &DlcCreateFileA,    reinterpret_cast<void**>(&g_realCreateFileA)    },
        { "CreateFileW",    &DlcCreateFileW,    reinterpret_cast<void**>(&g_realCreateFileW)    },
        { "FindFirstFileA", &DlcFindFirstFileA, reinterpret_cast<void**>(&g_realFindFirstFileA) },
        { "FindFirstFileW", &DlcFindFirstFileW, reinterpret_cast<void**>(&g_realFindFirstFileW) },
        { "FindNextFileA",  &DlcFindNextFileA,  reinterpret_cast<void**>(&g_realFindNextFileA)  },
        { "FindNextFileW",  &DlcFindNextFileW,  reinterpret_cast<void**>(&g_realFindNextFileW)  },
        { "FindClose",      &DlcFindClose,      reinterpret_cast<void**>(&g_realFindClose)      },
        { "GetFileAttributesA", &DlcGetFileAttributesA, reinterpret_cast<void**>(&g_realGetFileAttributesA) },
        { "GetFileAttributesW", &DlcGetFileAttributesW, reinterpret_cast<void**>(&g_realGetFileAttributesW) },
    };
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    for (auto& s : slots) *s.real = GetProcAddress(k32, s.name);   // valid even if no slot is found
    for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<char*>(base + imp->Name), "kernel32.dll") != 0) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        auto* iat   = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const char* fn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
            for (auto& s : slots) {
                if (strcmp(fn, s.name) != 0) continue;
                *s.real = reinterpret_cast<void*>(iat->u1.Function);
                DWORD old;
                if (VirtualProtect(&iat->u1.Function, 4, PAGE_READWRITE, &old)) {
                    iat->u1.Function = reinterpret_cast<uintptr_t>(s.hook);
                    VirtualProtect(&iat->u1.Function, 4, old, &old);
                }
            }
        }
    }
}

// A helper DLL from dlc\ next to the exe, else from the exe folder.
static HMODULE LoadHelperDll(const char* fileName, char* pathOut) {
    char dir[MAX_PATH];
    GetModuleFileNameA(nullptr, dir, MAX_PATH);
    char* s = strrchr(dir, '\\');
    if (s) s[1] = 0; else dir[0] = 0;
    sprintf_s(pathOut, MAX_PATH, "%sdlc\\%s", dir, fileName);
    if (GetFileAttributesA(pathOut) != INVALID_FILE_ATTRIBUTES) return LoadLibraryA(pathOut);
    sprintf_s(pathOut, MAX_PATH, "%s%s", dir, fileName);
    return LoadLibraryA(pathOut);
}
