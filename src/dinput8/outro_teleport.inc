// DLC_10_STK_Corridor03 (the Shapeshifter fight): after the fight, the outro cinematic snaps the Prince (and Elika)
// back to the INTRO marker and the player cannot move before it starts. This is an original Epilogue bug -- the X360
// build does the same -- fixed here on purpose, on by default; the key DLC_SHAPESHIFTER4_TELEPORT in dlc_dll.cfg keeps the
// original teleport (i.e. turns the fix off).
//
// The cause is in the level data, not in code: DLC_STK10_SCE_SSFight_Intro_Outro (a33f43e0) plays two outro
// ActingClips, 0922974f (Prince) and 09229750 (Elika), whose PositionalReference is DLC_10_SE_fight_intro_poseref_pr /
// _lo -- the markers by the top arena door where the fight started -- and which are authored in Hollywood mode. Both
// place the character on that marker when the clip starts. (Checked in the forge: the clip's IsHollywoodMode byte and
// PositionalReference uid; clearing them there removes the teleport, which is how this was found.)
//
// This does the same at run time, without touching the forge. ActingClip (vtable 0xD52738) slot 21 = begin; the layout
// (the engine's deserializer sub_679220) is: +192 byte IsHollywoodMode, +193 byte ResetNPCBehavior, +188 the
// PositionalReference handle (an empty one is sub_513B60(ecx = 0xE483B0, 0, 0), exactly what the constructor
// sub_688BC0 stores), +194 IsHoldLastAnimFrame, +196 NoPositionCorrection. For the two clips only, just before
// the original begin runs, Hollywood mode is cleared and the reference replaced by the empty handle -- the same
// state the level's other, non-teleporting dialogue clip (DLC_10_SCE_LDD_01's ea6dd1bc) is authored with.
// Everything else about the clip (animation, dialogue, completion, mission progress) is untouched.
static bool g_keepOutroTeleport = false;

static const uint32_t UID_OUTRO_ACTING[2] = { 0x0922974Fu,   // the Prince's outro ActingClip
                                              0x09229750u }; // Elika's (LoverActor a33f44d4)
static const uintptr_t VT_ACTINGCLIP         = EXE(0x00D52738);
static const uintptr_t ADDR_ACTINGCLIP_BEGIN = EXE(0x0068C690);
static const uintptr_t ADDR_EMPTY_REF        = EXE(0x00513B60);   // __thiscall(ecx = 0xE483B0, 0, 0) -> the shared empty handle (+1 ref)
static const uintptr_t ADDR_REF_OWNER        = EXE(0x00E483B0);

typedef int (__thiscall *ClipBeginFn)(void*);
static ClipBeginFn g_actingClipBegin = nullptr;

static void* OutroFindUid(uint32_t uid) {
    void* reg = *reinterpret_cast<void**>(EXE(0x00F0E864));
    if (!reg) return nullptr;
    typedef void* (__thiscall *FindFn)(void*, uint32_t);
    void* o = nullptr;
    __try { o = reinterpret_cast<FindFn>(EXE(0x00534F20))(reg, uid); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return o;
}

static void OutroClearPlacement(void* self) {
    uint8_t* c = reinterpret_cast<uint8_t*>(self);
    __try {
        void** ref = reinterpret_cast<void**>(c + 188);
        void* old = *ref;
        void* empty = reinterpret_cast<void* (__thiscall *)(void*, int, int)>(ADDR_EMPTY_REF)(reinterpret_cast<void*>(ADDR_REF_OWNER), 0, 0);
        Log("[outro] ActingClip %p: Hollywood %u, PositionalReference handle %p -> %p (empty), ResetNPC %u HoldLast %u NoPosCorr %u",
            self, c[192], old, empty, c[193], c[194], c[196]);
        c[192] = 0;                                  // IsHollywoodMode
        *ref = empty;
        // the clip held one reference on the old handle; drop it (never freed here -- two small handles at most)
        if (old && !IsBadWritePtr(reinterpret_cast<uint8_t*>(old) + 4, 4)) InterlockedDecrement(reinterpret_cast<volatile LONG*>(reinterpret_cast<uint8_t*>(old) + 4));
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[outro] clearing the placement of ActingClip %p faulted", self); }
}

static int __fastcall ActingClipBeginHook(void* self, void*) {
    if (self == OutroFindUid(UID_OUTRO_ACTING[0]) || self == OutroFindUid(UID_OUTRO_ACTING[1])) OutroClearPlacement(self);
    return g_actingClipBegin(self);
}

static void PatchOutroTeleport() {
    if (g_keepOutroTeleport) { Log("[outro] DLC_SHAPESHIFTER4_TELEPORT set -- the Corridor03 outro teleport is kept as shipped (fix off)"); return; }
    void** slot = reinterpret_cast<void**>(VT_ACTINGCLIP + 4 * 21);
    if (reinterpret_cast<uintptr_t>(*slot) != ADDR_ACTINGCLIP_BEGIN) { Log("[outro] ActingClip begin slot differs -- not installed"); return; }
    DWORD old;
    if (!VirtualProtect(slot, 4, PAGE_EXECUTE_READWRITE, &old)) return;
    g_actingClipBegin = reinterpret_cast<ClipBeginFn>(*slot);
    *slot = reinterpret_cast<void*>(&ActingClipBeginHook);
    VirtualProtect(slot, 4, old, &old);
    Log("[outro] Corridor03 outro teleport fix installed (ActingClip begin %p)", g_actingClipBegin);
}
