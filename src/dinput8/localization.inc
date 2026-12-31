// holder -> +0x3C ref slot -> the LocalizationManager object
static uint32_t LocalizationManagerObj() {
    __try {
        const uint32_t holder = *reinterpret_cast<uint32_t*>(ADDR_MGR_HOLDER);
        if (!holder || IsBadReadPtr(reinterpret_cast<void*>(holder), LOC_HOLDER_SLOT + 4)) return 0;
        const uint32_t slot = *reinterpret_cast<uint32_t*>(holder + LOC_HOLDER_SLOT);
        if (!slot || IsBadReadPtr(reinterpret_cast<void*>(slot), 16)) return 0;
        const uint32_t* h = reinterpret_cast<uint32_t*>(slot);
        if (!(h[2] & 0x10000000u)) return 0;          // not resolved yet
        return h[0];
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// Request a bundle by uid and hold its handle (sub_513BC0 handle, sub_915C30 archive, sub_5167B0
// enqueue), as HoldAndRequestDlcModels does. Returns the package once resident, else 0.
static uint32_t LocRequestPackage(uint32_t uid, uint32_t* held) {
    typedef uint32_t* (__thiscall *HandleByUidFn)(void* refMgr, uint32_t uid, int flag);
    typedef char      (__cdecl   *ReqFn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                         uint32_t, uint32_t, uint32_t);
    __try {
        if (!*held)
            *held = reinterpret_cast<uint32_t>(
                reinterpret_cast<HandleByUidFn>(EXE(0x00513BC0))(reinterpret_cast<void*>(ADDR_REF_MGR), uid, 0));
        uint32_t* h = reinterpret_cast<uint32_t*>(*held);
        if (!h || IsBadReadPtr(h, 16)) return 0;
        if ((h[2] & 0x10000000u) && h[0]) return h[0];          // resident
        if (!InterlockedCompareExchange(&g_archiveSafe, 1, 1)) return 0;   // not while tearing down
        const int idx = reinterpret_cast<int (__cdecl*)(uint32_t)>(EXE(0x00915C30))(uid);
        if (idx < 0) {
            static int gripe = 0;
            if (gripe++ < 3) Log("[subs] package %08x: no archive index -- is DataPC_lod_dlc.forge "
                                 "mounted?", uid);
            return 0;
        }
        const char r = reinterpret_cast<ReqFn>(EXE(0x005167B0))(1, static_cast<uint32_t>(idx), 0, uid,
                                                           EXE(0x00E484CC), 0, 0, 0);
        static int n = 0;
        if (n++ < 12) Log("[subs] requested LocalizationPackage %08x from archive %d -> %d", uid, idx, r);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[subs] package %08x request FAULTED (%08X)", uid, GetExceptionCode());
    }
    return 0;
}

// Sort key: LocalizedString +0, the string id. Lookups are a binary search (the base English
// package's 8092 ids are strictly ascending; console's register ends in a quicksort, sub_82430910).
// The DLC's 871 ids (0x186b2..0x18c5f) are unsorted, so the merged array is re-sorted.
//
// Glyph fold: the subtitle font has no U+2018, U+2019 or U+2026 (retail's English uses them in
// 1.5% of lines, the DLC in 44%; the converted package matches the PS3 original exactly). They are
// folded to ASCII, the script's own fallback spelling (string 000186c4 "I didn't set him free."
// vs 00018994 with U+2019; 00018be7 spells "..."). Only DLC strings are touched, and the pass is
// idempotent. DLC_NO_GLYPH_FIX disables it.
static bool     g_noGlyphFix = false;    // cfg DLC_NO_GLYPH_FIX
static uint32_t g_glyphFixed = 0;

static const wchar_t* GlyphFold(wchar_t c) {
    switch (c) {
        case 0x2018: case 0x2019: return L"'";      // single quotes  -- seen, draws as a box
        case 0x201C: case 0x201D: return L"\"";     // double quotes  -- not in English, be safe
        case 0x2013: case 0x2014: return L"-";      // en/em dash     -- ditto
        case 0x2026: return L"...";                 // ellipsis       -- the one length change
        default: return nullptr;
    }
}

static void LocFixGlyphs(const uint32_t* arr, uint32_t n) {
    if (g_noGlyphFix || !arr || !n) return;
    uint32_t changed = 0, failed = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t elem = arr[i];
        if (!elem || IsBadReadPtr(reinterpret_cast<void*>(elem), 8)) continue;
        wchar_t* text = nullptr;
        __try { text = *reinterpret_cast<wchar_t**>(elem + LOC_STR_TEXT); }
        __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        if (!text || IsBadReadPtr(text, 2)) continue;

        // measure first: most lines need nothing, and the ellipsis is the one fold that grows
        uint32_t len = 0, out = 0;
        bool needs = false;
        __try {
            for (; len < 4096 && text[len]; ++len) {
                const wchar_t* rep = GlyphFold(text[len]);
                if (!rep) { ++out; continue; }
                needs = true;
                while (*rep++) ++out;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        if (!needs) continue;

        wchar_t* buf = reinterpret_cast<wchar_t*>(EngineAlloc((out + 1) * 2));
        if (!buf) { ++failed; continue; }
        __try {
            uint32_t w = 0;
            for (uint32_t k = 0; k < len; ++k) {
                const wchar_t* rep = GlyphFold(text[k]);
                if (!rep) { buf[w++] = text[k]; continue; }
                while (*rep) buf[w++] = *rep++;
            }
            buf[w] = 0;
            // the old buffer belongs to the package and is freed with it
            *reinterpret_cast<wchar_t**>(elem + LOC_STR_TEXT) = buf;
        } __except (EXCEPTION_EXECUTE_HANDLER) { ++failed; continue; }
        ++changed;
    }
    g_glyphFixed += changed;
    if (changed || failed)
        Log("[subs] glyph fold: rewrote %u of %u DLC strings to ASCII punctuation (%u failed) -- "
            "the subtitle font has no U+2018/U+2019/U+2026", changed, n, failed);
}

static int __cdecl LocCompareById(const void* a, const void* b) {
    const uint32_t pa = *reinterpret_cast<const uint32_t*>(a);
    const uint32_t pb = *reinterpret_cast<const uint32_t*>(b);
    uint32_t ia = 0, ib = 0;
    __try {
        ia = *reinterpret_cast<uint32_t*>(pa);
        ib = *reinterpret_cast<uint32_t*>(pb);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return (ia < ib) ? -1 : (ia > ib) ? 1 : 0;
}

// the merge: live+12 array := live strings ++ DLC strings
static bool LocMergeStrings(uint32_t live, uint32_t pkg) {
    uint32_t dstArr = 0, dstPacked = 0, srcArr = 0, srcPacked = 0;
    if (!ChargeReadU32(live + LOC_PKG_STRINGS, &dstArr) ||
        !ChargeReadU32(live + LOC_PKG_STRINGS + 4, &dstPacked) ||
        !ChargeReadU32(pkg + LOC_PKG_STRINGS, &srcArr) ||
        !ChargeReadU32(pkg + LOC_PKG_STRINGS + 4, &srcPacked)) return false;
    const uint32_t dstN = dstPacked & 0x3FFF, srcN = srcPacked & 0x3FFF;
    const uint32_t flags = dstPacked & 0xF0000000u;
    if (!srcN || srcN > 0x3FFF || dstN > 0x3FFF) {
        Log("[subs] implausible string counts (live %u, dlc %u) -- not merging", dstN, srcN);
        return false;
    }
    const uint32_t total = dstN + srcN;
    if (total > 0x3FFF) {
        Log("[subs] %u + %u strings would overflow the 14-bit count -- not merging", dstN, srcN);
        return false;
    }
    if (!srcArr || IsBadReadPtr(reinterpret_cast<void*>(srcArr), srcN * 4)) return false;
    if (dstN && (!dstArr || IsBadReadPtr(reinterpret_cast<void*>(dstArr), dstN * 4))) return false;

    // fold the punctuation the subtitle font cannot draw
    LocFixGlyphs(reinterpret_cast<const uint32_t*>(srcArr), srcN);

    void* buf = EngineAlloc(total * 4);
    if (!buf) { Log("[subs] EngineAlloc(%u) failed", total * 4); return false; }
    __try {
        uint8_t* d = reinterpret_cast<uint8_t*>(buf);
        if (dstN) memcpy(d, reinterpret_cast<void*>(dstArr), dstN * 4);
        memcpy(d + dstN * 4, reinterpret_cast<void*>(srcArr), srcN * 4);
        // every element must be readable before the comparator dereferences it
        uint32_t bad = 0;
        for (uint32_t i = 0; i < total; ++i) {
            const uint32_t e = reinterpret_cast<uint32_t*>(buf)[i];
            if (!e || IsBadReadPtr(reinterpret_cast<void*>(e), 8)) ++bad;
        }
        if (bad) {
            Log("[subs] %u of %u string pointers are unreadable -- not merging", bad, total);
            return false;
        }
        qsort(buf, total, 4, &LocCompareById);      // console: sub_82430910 over the merged range
        const uint32_t firstId = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint32_t*>(buf)[0]);
        const uint32_t lastId  = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint32_t*>(buf)[total - 1]);
        *reinterpret_cast<uint32_t*>(live + LOC_PKG_STRINGS)     = reinterpret_cast<uint32_t>(buf);
        *reinterpret_cast<uint32_t*>(live + LOC_PKG_STRINGS + 4) = flags | total | (total << 14);
        Log("[subs] sorted %u strings by id (%08x .. %08x) -- the lookup is a binary search",
            total, firstId, lastId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[subs] merge FAULTED (%08X)", GetExceptionCode());
        return false;
    }
    g_locMergedPkg = live;
    g_locMergedCnt = total;
    Log("[subs] MERGED %u DLC strings into the live LocalizationPackage %08x (%u -> %u)",
        srcN, live, dstN, total);
    return true;
}

// DLC tutorial prompt text. TutorialMenuHandler::StartTutorial (PC sub_7B6FB0, X360 sub_8280F828)
// puts the tutorial's key in a Magma text field, resolved through the base game's LocMagma*_MGB
// tables, which lack the DLC keys. Console falls back when the text comes back empty:
// sub_82432460(&out, dword_82E09858, key) looks the key up in the enum at 0x82D30860 (24 entries
// {name, index, crc32(name)}: DLCTitle ... DLC_TUT_SPRINT=9, DLC_TUT_SPRINT_EXIT=10,
// DLC_TUT_MK_WEAK=11, DLC_TUT_MK_WEAK_EXIT=12, DLC_DIVISION_*=13..23) and then the index + language
// in a string table compiled into the exe (sub_824466C8, 8 languages), reproduced in
// dlc_strings.inc. Text goes through the same path as a Magma hit: sub_879670 (button glyphs,
// U+012B etc.) then sub_6B3B30 (set text).
#include "dlc_strings.inc"

static bool g_noTutText = false;         // cfg DLC_NO_TUTORIAL_TEXT
static volatile LONG g_tutHandled = 0;

static const wchar_t* DlcStringFor(const char* key) {
    if (!key || !*key) return nullptr;
    int lang = 1;
    __try { lang = reinterpret_cast<int (__cdecl*)()>(EXE(0x0051F1F0))(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    const wchar_t* english = nullptr;
    for (const auto& r : kDlcStrings) {
        if (_stricmp(r.key, key) != 0) continue;
        if (r.lang == lang && r.text[0]) return r.text;
        if (r.lang == 1) english = r.text;
    }
    return english;
}

// which: 0 = title field (+0x84, key at data+4), 1 = exit line (+0x88, key at data+8)
static void __cdecl TutorialFallback(uint8_t* handler, int which) {
    g_tutHandled = 0;
    if (g_noTutText) return;
    __try {
        uint8_t* data = *reinterpret_cast<uint8_t**>(handler + 0x54);
        const char* key = data ? *reinterpret_cast<const char**>(data + (which ? 8 : 4)) : nullptr;
        void* field = *reinterpret_cast<void**>(handler + (which ? 0x88 : 0x84));
        const wchar_t* text = DlcStringFor(key);
        if (!text || !field) return;
        const wchar_t* shown = text;
        void* glyphs = reinterpret_cast<void* (__cdecl*)()>(EXE(0x0083FFC0))();
        if (glyphs)
            shown = reinterpret_cast<const wchar_t* (__thiscall*)(void*, const wchar_t*)>(EXE(0x00879670))(glyphs, text);
        reinterpret_cast<int (__thiscall*)(void*, const wchar_t*)>(EXE(0x006B3B30))(field, shown);
        g_tutHandled = 1;
        static char lastKey[64];
        if (strncmp(lastKey, key, sizeof lastKey - 1) != 0) {
            strncpy_s(lastKey, key, _TRUNCATE);
            Log("[tut] %s -> DLC string (console table)", key);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_tutHandled = 0;
        Log("[tut] fallback faulted; the original error text is shown");
    }
}

// 0x7B7142: mov eax,[esi+54h] / add eax,4 / mov eax,[eax]   (8 bytes) -> title fallback
static const uintptr_t kExe7B7148 = EXE(0x007B7148);
static const uintptr_t kExe7B7181 = EXE(0x007B7181);
__declspec(naked) void TutorialTitleHook() {
    __asm {
        pushad
        push 0
        push esi
        call TutorialFallback
        add esp, 8
        popad
        cmp dword ptr [g_tutHandled], 0
        jne handled
        mov eax, [esi+54h]
        add eax, 4
        mov eax, [eax]
        push kExe7B7148
        ret
    handled:
        push kExe7B7181
        ret
    }
}

// 0x7B722E: mov eax,[esi+54h] / add eax,8 / mov eax,[eax]   (8 bytes) -> exit-line fallback
static const uintptr_t kExe7B7234 = EXE(0x007B7234);
static const uintptr_t kExe7B726D = EXE(0x007B726D);
__declspec(naked) void TutorialExitHook() {
    __asm {
        pushad
        push 1
        push esi
        call TutorialFallback
        add esp, 8
        popad
        cmp dword ptr [g_tutHandled], 0
        jne handled
        mov eax, [esi+54h]
        add eax, 8
        mov eax, [eax]
        push kExe7B7234
        ret
    handled:
        push kExe7B726D
        ret
    }
}

static void PatchTutorialText() {
    static const uint8_t kA[8] = {0x8B, 0x46, 0x54, 0x83, 0xC0, 0x04, 0x8B, 0x00};
    static const uint8_t kB[8] = {0x8B, 0x46, 0x54, 0x83, 0xC0, 0x08, 0x8B, 0x00};
    if (memcmp(reinterpret_cast<void*>(EXE(0x007B7142)), kA, 8) != 0 || memcmp(reinterpret_cast<void*>(EXE(0x007B722E)), kB, 8) != 0) {
        Log("[tut] StartTutorial bytes differ from the expected build: tutorial text fallback NOT installed");
        return;
    }
    PatchJmp(EXE(0x007B7142), reinterpret_cast<void*>(&TutorialTitleHook), 8, "[tut] tutorial title fallback");
    PatchJmp(EXE(0x007B722E), reinterpret_cast<void*>(&TutorialExitHook), 8, "[tut] tutorial exit-line fallback");
}

static void DlcLocalizationTick() {
    if (g_locAddonN == 0 || g_noSubs) return;
    const DWORD now = GetTickCount();
    if (now - g_locNextTry < 500) return;
    g_locNextTry = now;

    // report why we stop, a few times
    static int diag = 0;
    const bool say = (diag < 8);
    uint32_t holder = 0, mslot = 0, mflags = 0;
    __try {
        holder = *reinterpret_cast<uint32_t*>(ADDR_MGR_HOLDER);
        if (holder && !IsBadReadPtr(reinterpret_cast<void*>(holder), LOC_HOLDER_SLOT + 4)) {
            mslot = *reinterpret_cast<uint32_t*>(holder + LOC_HOLDER_SLOT);
            if (mslot && !IsBadReadPtr(reinterpret_cast<void*>(mslot), 16))
                mflags = *reinterpret_cast<uint32_t*>(mslot + 8);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { }

    const uint32_t mgr = LocalizationManagerObj();
    if (!mgr || IsBadReadPtr(reinterpret_cast<void*>(mgr), 20)) {
        if (say) { ++diag; Log("[subs] no LocalizationManager yet: holder=%08x slot=%08x flags=%08x "
                               "mgr=%08x", holder, mslot, mflags, mgr); }
        return;
    }
    // The current language comes from the live package (+8): LocalizationManager+0 is its vtable, not
    // the Language field. Console compares the same (sub_82441DB8: live[+8] == pkg[+8]).
    uint32_t lang = 0, liveSlot = 0;
    if (!ChargeReadU32(mgr + LOC_MGR_PACKAGE, &liveSlot) || !liveSlot) {
        if (say) { ++diag; Log("[subs] manager %08x: no live package slot at +16", mgr); }
        return;
    }
    const uint32_t live = reinterpret_cast<uint32_t>(DerefRefSlot(reinterpret_cast<void*>(liveSlot)));
    if (!live || IsBadReadPtr(reinterpret_cast<void*>(live), 20)) {
        if (say) {
            ++diag;
            uint32_t w0 = 0, w2 = 0;
            __try {
                w0 = *reinterpret_cast<uint32_t*>(liveSlot);
                w2 = *reinterpret_cast<uint32_t*>(liveSlot + 8);
            } __except (EXCEPTION_EXECUTE_HANDLER) { }
            Log("[subs] manager %08x: live package slot %08x does not resolve "
                "(obj=%08x flags=%08x)", mgr, liveSlot, w0, w2);
        }
        return;
    }
    if (!ChargeReadU32(live + LOC_PKG_LANGUAGE, &lang) || !lang || lang > 64) {
        if (say) { ++diag; Log("[subs] live package %08x has no usable Language (%u)", live, lang); }
        return;
    }
    if (say) {
        ++diag;
        uint32_t lp = 0;
        ChargeReadU32(live + LOC_PKG_STRINGS + 4, &lp);
        Log("[subs] manager=%08x live package=%08x language=%u (%u strings) addons=%d",
            mgr, live, lang, lp & 0x3FFF, g_locAddonN);
        for (int a = 0; a < g_locAddonN; ++a) {
            uint8_t* o2 = g_locAddons[a];
            uint32_t ar = 0, pk = 0;
            if (!o2 || IsBadReadPtr(o2, 20)) continue;
            ChargeReadU32(reinterpret_cast<uint32_t>(o2) + LOC_ADDON_HANDLES, &ar);
            ChargeReadU32(reinterpret_cast<uint32_t>(o2) + LOC_ADDON_HANDLES + 4, &pk);
            Log("[subs]   addon#%d obj=%p handles: data=%08x packed=%08x count=%u",
                a, o2, ar, pk, pk & 0x3FFF);
            const uint32_t cnt = pk & 0x3FFF;
            for (uint32_t i = 0; ar && i < cnt && i < 16; ++i) {
                uint32_t el = 0, el0 = 0, el1 = 0, u = 0;
                if (!ChargeReadU32(ar + 4 * i, &el) || !el) continue;
                ChargeReadU32(el, &el0);
                ChargeReadU32(el + 4, &el1);
                if (el1) ChargeReadU32(el1 + 12, &u);
                Log("[subs]     [%u] elem=%08x language=%u handle=%08x uid=%08x", i, el, el0, el1, u);
            }
        }
    }

    uint32_t livePacked = 0;
    ChargeReadU32(live + LOC_PKG_STRINGS + 4, &livePacked);
    if (live == g_locMergedPkg && (livePacked & 0x3FFF) == g_locMergedCnt) return;   // still merged

    for (int a = 0; a < g_locAddonN; ++a) {
        uint8_t* o = g_locAddons[a];
        if (!o || IsBadReadPtr(o, 20)) continue;
        uint32_t arr = 0, packed = 0;
        if (!ChargeReadU32(reinterpret_cast<uint32_t>(o) + LOC_ADDON_HANDLES, &arr) ||
            !ChargeReadU32(reinterpret_cast<uint32_t>(o) + LOC_ADDON_HANDLES + 4, &packed)) continue;
        const uint32_t n = packed & 0x3FFF;
        if (!arr || !n || n > 64 || IsBadReadPtr(reinterpret_cast<void*>(arr), n * 4)) continue;

        for (uint32_t i = 0; i < n; ++i) {
            uint32_t elem = 0;
            if (!ChargeReadU32(arr + 4 * i, &elem) || !elem ||
                IsBadReadPtr(reinterpret_cast<void*>(elem), 8)) continue;
            uint32_t elang = 0, handleSlot = 0;
            ChargeReadU32(elem, &elang);
            ChargeReadU32(elem + 4, &handleSlot);
            if (elang != lang || !handleSlot) continue;

            uint32_t uid = 0;
            if (!ChargeReadU32(handleSlot + 12, &uid) || !uid) continue;   // ref slot: uid at +12
            static uint32_t lastLogged = 0;
            if (uid != lastLogged) {
                lastLogged = uid;
                Log("[subs] language %u -> LocalizationPackage %08x (addon #%d, entry %u of %u)",
                    lang, uid, a, i, n);
            }
            const uint32_t pkg = LocRequestPackage(uid, &g_locHeld[a]);
            if (!pkg || IsBadReadPtr(reinterpret_cast<void*>(pkg), 20)) return;   // still loading

            uint32_t plang = 0;
            ChargeReadU32(pkg + LOC_PKG_LANGUAGE, &plang);
            if (plang != lang) {
                Log("[subs] package %08x is language %u but the game is %u -- NOT merging",
                    uid, plang, lang);
                return;
            }
            // console parks the held package at addon+16
            __try { *reinterpret_cast<uint32_t*>(o + LOC_ADDON_HELD) = pkg; }
            __except (EXCEPTION_EXECUTE_HANDLER) { }
            LocMergeStrings(live, pkg);
            return;
        }
    }
}

// DLC ExtraOasisInfo: the subtitle records. A spoken line finds its text through its DareID:
//
//     sub_7C5A60(dareId):
//         oasis = -1; lineDir = 6; display = 0;
//         sub_7EB500(ExtraOasisInfoManager, dareId, &oasis, &display, &lineDir)
//             i = sub_7E0EB0(mgr, dareId)      -- binary search on ExtraOasisInfo+4 (DareID)
//             if (i != -1) { oasis = elem[+0]; display = elem[+12]; lineDir = elem[+8]; }
//         if (display && oasis != -1) { ... sub_9914B0(oasis, &text) ... }
//
// The DLC ships 871 records (one per DLC string; 864 with DisplaySubtitle=1) in
// DLCExtraOasisInfoAddon (uid e5298007). Its slot 12 registers them:
// X360 0x8269A4B8 -> sub_82722998(dword_82E09860 /*manager*/, addon+8):
//     for each element: if sub_826EE778(mgr, DareID) == -1, append it to mgr+8
//     then sort the whole array (sub_82715F60)
// Slot 13 (0x8269A4C8 -> sub_82722A38) removes them; only slot 12 is ported.
// PC: manager dword_F3827C (built by sub_801410, class 3807CDAB); ExtraOasisInfo = +0 OasisID,
// +4 DareID, +8 LineDirection, +12 DisplaySubtitle (byte); count = packed & 0x3FFF (sub_7E0EB0);
// the lookup is a binary search, so the merged array is sorted by DareID.
static const uintptr_t ADDR_OASIS_MGR_PTR = EXE(0x00F3827C);  // -> the ExtraOasisInfoManager instance
static const uint32_t  EOI_ARRAY   = 8;    // ExtraOasisInfos: data at +8, packed count at +12
static const uint32_t  EOI_OASISID = 0;
static const uint32_t  EOI_DAREID  = 4;
static const uint32_t  EOI_LINEDIR = 8;
static const uint32_t  EOI_DISPLAY = 12;

static uint8_t* g_oasisAddons[4]  = {0};
static int      g_oasisAddonN     = 0;
static uint32_t g_oasisMergedMgr  = 0;   // the manager we merged into
static uint32_t g_oasisMergedCnt  = 0;   // and the count we left it at
static DWORD    g_oasisNextTry    = 0;
static bool     g_noOasis         = false;   // cfg DLC_NO_OASISINFO

void OasisNoteAddon(void* obj) {
    if (!obj || g_oasisAddonN >= 4) return;
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    for (int i = 0; i < g_oasisAddonN; ++i) if (g_oasisAddons[i] == o) return;
    g_oasisAddons[g_oasisAddonN++] = o;
    Log("[oasis] captured DLCExtraOasisInfoAddon #%d obj=%p", g_oasisAddonN - 1, o);
}

// sub_7E0EB0 / X360 sub_826EE778's algorithm, in-process so the dedup never calls the engine
// mid-swap. True when "dare" is already answered for.
static bool OasisHasDare(const uint32_t* arr, uint32_t n, uint32_t dare) {
    if (!n) return false;
    uint32_t lo = 0, hi = n - 1;
    while (lo <= hi) {
        const uint32_t mid = (lo + hi) >> 1;
        uint32_t key = 0;
        if (!ChargeReadU32(arr[mid] + EOI_DAREID, &key)) return false;
        if (key == dare) return true;
        if (key < dare) lo = mid + 1;
        else { if (!mid) return false; hi = mid - 1; }
    }
    return false;
}

static int __cdecl OasisCompareByDare(const void* a, const void* b) {
    const uint32_t pa = *reinterpret_cast<const uint32_t*>(a);
    const uint32_t pb = *reinterpret_cast<const uint32_t*>(b);
    uint32_t ia = 0, ib = 0;
    __try {
        ia = *reinterpret_cast<uint32_t*>(pa + EOI_DAREID);
        ib = *reinterpret_cast<uint32_t*>(pb + EOI_DAREID);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return (ia < ib) ? -1 : (ia > ib) ? 1 : 0;
}

static bool OasisMergeAddon(uint32_t mgr, uint8_t* addon) {
    uint32_t dstArr = 0, dstPacked = 0, srcArr = 0, srcPacked = 0;
    const uint32_t a = reinterpret_cast<uint32_t>(addon);
    if (!ChargeReadU32(mgr + EOI_ARRAY,     &dstArr)    ||
        !ChargeReadU32(mgr + EOI_ARRAY + 4, &dstPacked) ||
        !ChargeReadU32(a   + EOI_ARRAY,     &srcArr)    ||
        !ChargeReadU32(a   + EOI_ARRAY + 4, &srcPacked)) return false;
    const uint32_t dstN  = dstPacked & 0x3FFF, srcN = srcPacked & 0x3FFF;
    const uint32_t flags = dstPacked & 0xF0000000u;
    if (!srcN || srcN > 0x3FFF || !dstN || dstN > 0x3FFF) {
        Log("[oasis] implausible counts (manager %u, addon %u) -- not merging", dstN, srcN);
        return false;
    }
    if (!dstArr || IsBadReadPtr(reinterpret_cast<void*>(dstArr), dstN * 4) ||
        !srcArr || IsBadReadPtr(reinterpret_cast<void*>(srcArr), srcN * 4)) return false;

    const uint32_t* src = reinterpret_cast<const uint32_t*>(srcArr);
    const uint32_t* dst = reinterpret_cast<const uint32_t*>(dstArr);

    // the DLC records the manager does not already answer for: ten DareIDs collide with base-game
    // lines, and those stay the base game's
    static uint32_t keep[2048];
    uint32_t nkeep = 0, skipped = 0, bad = 0;
    for (uint32_t i = 0; i < srcN && nkeep < 2048; ++i) {
        const uint32_t e = src[i];
        if (!e || IsBadReadPtr(reinterpret_cast<void*>(e), 16)) { ++bad; continue; }
        uint32_t dare = 0;
        if (!ChargeReadU32(e + EOI_DAREID, &dare)) { ++bad; continue; }
        if (OasisHasDare(dst, dstN, dare)) { ++skipped; continue; }
        keep[nkeep++] = e;
    }
    if (bad) Log("[oasis] %u of %u addon records are unreadable", bad, srcN);
    if (!nkeep) {
        Log("[oasis] nothing to add: all %u records already known to the manager", srcN);
        g_oasisMergedMgr = mgr;
        g_oasisMergedCnt = dstN;
        return true;
    }

    const uint32_t total = dstN + nkeep;
    if (total > 0x3FFF) {
        Log("[oasis] %u + %u records would overflow the 14-bit count -- not merging", dstN, nkeep);
        return false;
    }
    void* buf = EngineAlloc(total * 4);
    if (!buf) { Log("[oasis] EngineAlloc(%u) failed", total * 4); return false; }
    __try {
        uint8_t* d = reinterpret_cast<uint8_t*>(buf);
        memcpy(d, dst, dstN * 4);
        memcpy(d + dstN * 4, keep, nkeep * 4);
        qsort(buf, total, 4, &OasisCompareByDare);   // console: sub_82715F60 over the merged range
        const uint32_t first =
            *reinterpret_cast<uint32_t*>(reinterpret_cast<uint32_t*>(buf)[0] + EOI_DAREID);
        const uint32_t last =
            *reinterpret_cast<uint32_t*>(reinterpret_cast<uint32_t*>(buf)[total - 1] + EOI_DAREID);
        // pointer first, then count: a reader mid-swap sees the new array with the old count, a sorted
        // prefix
        *reinterpret_cast<uint32_t*>(mgr + EOI_ARRAY)     = reinterpret_cast<uint32_t>(buf);
        *reinterpret_cast<uint32_t*>(mgr + EOI_ARRAY + 4) = flags | total | (total << 14);
        Log("[oasis] sorted %u records by DareID (%08x .. %08x) -- the lookup is a binary search",
            total, first, last);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[oasis] merge FAULTED (%08X)", GetExceptionCode());
        return false;
    }
    g_oasisMergedMgr = mgr;
    g_oasisMergedCnt = total;
    Log("[oasis] MERGED %u DLC ExtraOasisInfo records into ExtraOasisInfoManager %08x (%u -> %u, "
        "%u already present)", nkeep, mgr, dstN, total, skipped);

    // log a few resolved lines
    for (uint32_t i = 0, shown = 0; i < nkeep && shown < 4; ++i) {
        uint32_t oasis = 0, dare = 0, ld = 0;
        uint32_t disp = 0;
        if (!ChargeReadU32(keep[i] + EOI_OASISID, &oasis) ||
            !ChargeReadU32(keep[i] + EOI_DAREID,  &dare)  ||
            !ChargeReadU32(keep[i] + EOI_LINEDIR, &ld)) continue;
        __try { disp = *reinterpret_cast<uint8_t*>(keep[i] + EOI_DISPLAY); }
        __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        Log("[oasis]   dare=%08x -> oasis=%08x lineDir=%u display=%u", dare, oasis, ld, disp);
        ++shown;
    }
    return true;
}

static void DlcExtraOasisInfoTick() {
    if (g_oasisAddonN == 0 || g_noOasis) return;
    const DWORD now = GetTickCount();
    if (now - g_oasisNextTry < 500) return;
    g_oasisNextTry = now;

    uint32_t mgr = 0;
    __try { mgr = *reinterpret_cast<uint32_t*>(ADDR_OASIS_MGR_PTR); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!mgr || IsBadReadPtr(reinterpret_cast<void*>(mgr), 16)) {
        static int gripe = 0;
        if (gripe++ < 4) Log("[oasis] no ExtraOasisInfoManager yet (*%08x = %08x)",
                             ADDR_OASIS_MGR_PTR, mgr);
        return;
    }
    uint32_t packed = 0;
    if (!ChargeReadU32(mgr + EOI_ARRAY + 4, &packed)) return;
    // the manager outlives a world rebuild with our records in it; re-merge only for a different
    // manager or a changed count
    if (mgr == g_oasisMergedMgr && (packed & 0x3FFF) == g_oasisMergedCnt) return;

    for (int i = 0; i < g_oasisAddonN; ++i) {
        uint8_t* o = g_oasisAddons[i];
        if (!o || IsBadReadPtr(o, 16)) continue;
        if (OasisMergeAddon(mgr, o)) return;
    }
}

// Diagnostic, read-only: mission state snapshot. 5 s after every game session starts, the tree
// under MissionManager+40's root goes to mission_state_N.txt: per item depth, uid, vtable and raw
// dwords +0x50..+0xCC (flags byte 92, WasEverCompleted 93, WasEverPlayed 94, state +152, pending
// +192 ...), for diffing a clean base load against a post-Epilogue one. MissionItemList (vt
// 0xD99E18) is recursed through Items (+156 array / +160 packed).
DWORD g_mstateDumpAt = 0;
static bool g_mstateDumpEnabled = false;      // OPT-IN: dlc_dll.cfg DLC_MISSION_STATE_DUMP
