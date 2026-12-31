static void DuelProbeTick() {
    static bool done = false;
    if (done) return;
    void* reg = *reinterpret_cast<void**>(EXE(0x00F0E864));
    if (!reg) return;
    typedef void* (__thiscall *FindByUidFn)(void*, uint32_t);
    void* ent = nullptr;
    __try { ent = reinterpret_cast<FindByUidFn>(EXE(0x00534F20))(reg, 0x8DF08066u); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!ent || IsBadReadPtr(ent, 272)) return;
    done = true;
    uint8_t* e = reinterpret_cast<uint8_t*>(ent);
    Log("[duel] MK entity=%p vt=%08x", ent, *reinterpret_cast<uint32_t*>(e));

    // component DArray: PC sub_86B320 walks +128, PS3 +112
    const uint32_t kOffs[2] = { 112, 128 };
    for (int k = 0; k < 2; ++k) {
        uint32_t off = kOffs[k];
        if (IsBadReadPtr(e + off, 8)) continue;
        uint32_t arr = *reinterpret_cast<uint32_t*>(e + off);
        uint32_t pk  = *reinterpret_cast<uint32_t*>(e + off + 4);
        uint32_t n   = pk & 0x3FFF;
        Log("[duel] entity+%u: arr=%08x packed=%08x n=%u", off, arr, pk, n);
        if (!arr || n == 0 || n > 64 || IsBadReadPtr(reinterpret_cast<void*>(arr), n * 4)) continue;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t comp = *reinterpret_cast<uint32_t*>(arr + 4 * i);
            if (!comp || IsBadReadPtr(reinterpret_cast<void*>(comp), 8)) continue;
            uint32_t vt = *reinterpret_cast<uint32_t*>(comp);
            uint32_t desc = 0;
            if (!IsBadReadPtr(reinterpret_cast<void*>(vt + 20), 4)) {
                typedef uint32_t (__thiscall *GetDescFn)(uint32_t);
                uint32_t fn = *reinterpret_cast<uint32_t*>(vt + 20);   // vtable slot 5
                __try { desc = reinterpret_cast<GetDescFn>(fn)(comp); }
                __except (EXCEPTION_EXECUTE_HANDLER) { desc = 0; }
            }
            const char* nm = "?";
            if (desc && !IsBadReadPtr(reinterpret_cast<void*>(desc + 0x20), 4)) {
                const char* c = *reinterpret_cast<const char**>(desc + 0x20);
                if (c && !IsBadStringPtrA(c, 64)) nm = c;
            }
            Log("[duel]   comp[%u]=%08x vt=%08x desc=%08x hash=%08x name=\"%s\"", i, comp, vt, desc,
                (desc && !IsBadReadPtr(reinterpret_cast<void*>(desc + 0x28), 4))
                    ? *reinterpret_cast<uint32_t*>(desc + 0x28) : 0, nm);
            // a CharacterBehavior-derived component: dump enough to find the DuelPack reference (+112)
            if (desc && !IsBadReadPtr(reinterpret_cast<void*>(desc + 0x28), 4)) {
                uint32_t h = *reinterpret_cast<uint32_t*>(desc + 0x28);
                if (h == 0xF193915Cu || h == 0x164D2700u) {   // CharacterBehavior / NPCBehavior
                    for (uint32_t w = 0; w < 132; w += 4) {
                        if (IsBadReadPtr(reinterpret_cast<void*>(comp + w * 4), 16)) break;
                        uint32_t* q = reinterpret_cast<uint32_t*>(comp + w * 4);
                        Log("[duel]     +%4u: %08x %08x %08x %08x",
                            w * 4, q[0], q[1], q[2], q[3]);
                    }
                }
            }
        }
    }
}

// DLCBehaviorAddon::Apply, ported from PS3 sub_51F1B8 (slot 18; the parent DLCManagedObjectAddon's
// slot 13 sub_AC0378 resolves each target uid at +8 and calls slot 18, once per target).
//
// Per target:
//   [1] cbd->DuelPack = NewDuelPack                  ported
//   [2] charBehaviour->+748 = DuelDataAddon          GoDuelDataAddon is not a PC class
//   [3] AdditionalActionBlocks -> Behavior.ActionBlocks@56
//                                                    no such field on PC; spliced into the moveset
//   [4] AdditionalMainCharacterActionBlocks          empty in every DLC addon
//   [5] AdditionalAnimTable -> TargetAnimSet         see MergeAnimTable
// (PS3 Behavior: 148 bytes, ActionBlocks@56, bools 64/65; PC: 128 bytes, bools at 56/57.)
//
// DuelPack location: BhvNPC -> NPCBehavior -> CharacterBehavior -> Behavior, with BhvNPCData inline
// after the parent; CharacterBehaviorData.DuelPack is at +112 (PC sub_842A40 reads it with
// sub_517890(.., 0x3C8945B7 /*BaseDuelPack*/, this+112, ..)).
//   PS3: NPCBehavior=528 -> DuelPack at bhvNPC+640
//   PC:  NPCBehavior=512 -> DuelPack at bhvNPC+624
// The component is found as sub_86B320 does: walk the component DArray at +128, get each descriptor
// through slot 5, and take the one whose RTTI interval [desc+100, desc+102] lies inside
// CharacterBehavior's (descriptor cell 0xE8D66C). The intervals are assigned at registration.
static const uintptr_t ADDR_CHARBHV_CELL = EXE(0x00E8D66C);   // -> CharacterBehavior class descriptor
static const uint32_t  OFF_CBD_DUELPACK  = 112;

static bool g_noMkDuel = false;
typedef uint32_t (__thiscall *GetClassDescFn)(uint32_t self);

// The embedded *Data sub-object follows the parent, so its offset depends on the behaviour class:
//     BhvNPC/BhvLover/BhvTemplar/BhvNPCactor/BhvAhriman ... -> NPCBehavior(512) -> Data@512
//     BhvPrince                                             -> MainBehavior(2384) -> Data@2384
//     BhvTrap and subclasses                                -> Data@1024
//     BhvLever @704, BhvGooPool @704, BhvGeyser @624, ...
// Classes not in the table are refused.
struct BhvDataOff { uint32_t hash; uint32_t off; const char* name; };
static const BhvDataOff kBhvDataOffsets[] = {
    { 0x3B2E24BCu,  512, "BhvNPC"           },
    { 0x63033FAAu,  512, "BhvLover"         },
    { 0xF25F3CDFu,  512, "BhvTemplar"       },
    { 0xB0730F57u,  512, "BhvNPCactor"      },
    { 0xA145B256u,  512, "BhvAhriman"       },
    { 0x309EBD08u,  512, "BhvGooGas"        },
    { 0xD5C1DCECu,  512, "BhvPoison"        },
    { 0x2A701E78u,  512, "BhvGenericObject" },
    { 0x62282978u, 2384, "BhvPrince"        },
    { 0xE3342C67u, 1024, "BhvTrap"          },
    { 0x46E4D33Cu, 1024, "BhvRabbit"        },
    { 0x85FC7C1Fu, 1024, "BhvSwarm"         },
    { 0xAFFF0D21u, 1024, "BhvTentacle"      },
    { 0x9E4FA044u, 1024, "BhvTremor"        },
};
static const BhvDataOff* LookupBhv(uint32_t hash) {
    for (int i = 0; i < static_cast<int>(_countof(kBhvDataOffsets)); ++i)
        if (kBhvDataOffsets[i].hash == hash) return &kBhvDataOffsets[i];
    return nullptr;
}

static uint32_t g_lastBhvHash = 0;

static uint32_t FindCharacterBehavior(uint32_t ent) {
    if (!ent || IsBadReadPtr(reinterpret_cast<void*>(ent + 128), 8)) return 0;
    uint32_t cls = *reinterpret_cast<uint32_t*>(ADDR_CHARBHV_CELL);
    if (!cls || IsBadReadPtr(reinterpret_cast<void*>(cls + 104), 4)) return 0;
    uint16_t clsLo = *reinterpret_cast<uint16_t*>(cls + 100);
    uint16_t clsHi = *reinterpret_cast<uint16_t*>(cls + 102);
    uint32_t arr = *reinterpret_cast<uint32_t*>(ent + 128);
    uint32_t n   = (*reinterpret_cast<uint32_t*>(ent + 132)) & 0x3FFF;
    if (!arr || !n || n > 64 || IsBadReadPtr(reinterpret_cast<void*>(arr), n * 4)) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t comp = *reinterpret_cast<uint32_t*>(arr + 4 * i);
        if (!comp || IsBadReadPtr(reinterpret_cast<void*>(comp), 8)) continue;
        uint32_t vt = *reinterpret_cast<uint32_t*>(comp);
        if (IsBadReadPtr(reinterpret_cast<void*>(vt + 20), 4)) continue;
        uint32_t desc = 0;
        __try { desc = reinterpret_cast<GetClassDescFn>(*reinterpret_cast<uint32_t*>(vt + 20))(comp); }
        __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        if (!desc || IsBadReadPtr(reinterpret_cast<void*>(desc + 104), 4)) continue;
        if (*reinterpret_cast<uint16_t*>(desc + 100) >= clsLo &&
            *reinterpret_cast<uint16_t*>(desc + 102) <= clsHi) {
            g_lastBhvHash = IsBadReadPtr(reinterpret_cast<void*>(desc + 0x28), 4)
                                ? 0 : *reinterpret_cast<uint32_t*>(desc + 0x28);
            return comp;
        }
    }
    return 0;
}

// DLC charge data (ChargeAction), read from the PS3 EBOOT. The mechanic itself runs in
// chargeclash.dll; this keeps the layout and the helpers the host side still uses.
//
//   sub_8D9558  Intro        (state 313)   plays the Intro transitions
//   sub_8E0AF8  Charge enter (315)         AttackerCharge / DefenderWaitCharge, sprint ratio, timer
//   sub_8F2B58  Charge update              looping re-issue, clash distance, input deadline
//   sub_8E2268  ReturnToWait (314)
//   sub_8D3818  Clash                      picks from Attacks[] by the opponent's sub-type
//
// QuickStepTime[], QuickStepTimeWeak[], QuickStepDistance, StunnedDurationSec, DefenderStunned and
// DefenderStunnedToWait are authored but read by no code: the shipped charge has no dodge or stun.
//
// ChargeAction is embedded in DuelPackAddon at +1836; field address = pack + CHARGE_BASE + CA_xxx.
enum : uint32_t { CHARGE_BASE = 1836 };

enum : uint32_t {
    // 19 embedded DuelAction descriptors, 36 bytes each
    CA_AttIntro         = 4,   CA_AttIntro_Back    = 40,  CA_AttIntro_Left   = 76,
    CA_AttIntro_Right   = 112, CA_AttIntro_Weak    = 148, CA_AttIntro_BackW  = 184,
    CA_AttIntro_LeftW   = 220, CA_AttIntro_RightW  = 256,
    CA_AttRTW_Left      = 292, CA_AttRTW_Right     = 328,
    CA_AttRTW_LeftW     = 364, CA_AttRTW_RightW    = 400,
    CA_DefIntro         = 436, CA_DefIntro_Weak    = 472, CA_DefRTW          = 508,
    CA_AttackerCharge   = 544, CA_DefWaitCharge    = 580,
    CA_DefStunned       = 616, CA_DefStunnedToWait = 652,   // never consumed on PS3
    // arrays + scalars
    CA_QuickStepTime    = 688, CA_QuickStepTimeW   = 712,   // never consumed on PS3
    CA_InputTimerLimit  = 736, CA_StunnedDuration  = 740,   // StunnedDuration never consumed
    CA_TriggerClashDist = 744, CA_MinSprintDist    = 748,
    CA_MinSprintSlow    = 752, CA_MinSprintTime    = 756,
    CA_QuickStepDist    = 760,                              // never consumed on PS3
    CA_Attacks          = 764
};

// DuelAction descriptor: +8 default action, +28 variant array, +32 packed count (sub_7DDD40)
enum : uint32_t { DA_DEFAULT = 8, DA_VARIANTS = 28, DA_COUNT = 32 };

static bool ChargeReadU32(uint32_t addr, uint32_t* out) {
    if (!addr || IsBadReadPtr(reinterpret_cast<void*>(addr), 4)) return false;
    __try { *out = *reinterpret_cast<uint32_t*>(addr); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}
static bool ChargeReadF32(uint32_t addr, float* out) {
    uint32_t v;
    if (!ChargeReadU32(addr, &v)) return false;
    *out = *reinterpret_cast<float*>(&v);
    return true;
}

// PC's sub-type getter sub_58BC40 is `mov eax,[ecx+8]; retn`, called on entity+0xC4, so the code
// is *(entity + 196 + 8) (PS3: entity+180)
static bool ChargeDirCode(uint32_t entity, uint32_t* out) {
    uint32_t raw;
    if (!ChargeReadU32(entity + 196 + 8, &raw)) return false;
    // sub_7DDD40's remap (0x7DDD58..0x7DDD7D)
    if (raw == 15 || raw == 16 || raw == 17) raw = 8;
    else if (raw == 13 || raw == 18)         raw = 13;
    *out = raw;
    return true;
}

// sub_7DDD40 (PC) / sub_565950 (PS3): the field's default action unless a variant matches the
// target's sub-type. Variant elements are pointers: code at +4, action at +8. Count = packed & 0x3FFF
// (PS3: packed >> 18).
static uint32_t ChargeResolveAction(uint32_t pack, uint32_t caOffset, uint32_t targetEntity) {
    uint32_t field = pack + CHARGE_BASE + caOffset;
    uint32_t action = 0;
    if (!ChargeReadU32(field + DA_DEFAULT, &action)) return 0;
    uint32_t code;
    if (!targetEntity || !ChargeDirCode(targetEntity, &code)) return action;
    uint32_t arr = 0, packed = 0;
    if (!ChargeReadU32(field + DA_VARIANTS, &arr))  return action;
    if (!ChargeReadU32(field + DA_COUNT,    &packed)) return action;
    uint32_t n = packed & 0x3FFF;
    for (uint32_t i = 0; i < n && i < 4096; ++i) {
        uint32_t elem = 0, ecode = 0, eact = 0;
        if (!ChargeReadU32(arr + 4 * i, &elem) || !elem) continue;
        if (!ChargeReadU32(elem + 4, &ecode)) continue;
        if (ecode != code) continue;
        if (ChargeReadU32(elem + DA_DEFAULT, &eact) && eact) return eact;
        break;
    }
    return action;
}

// DLC_NO_CHARGE_PLAY disables playback

// Diagnostic: name an object's class. DuelAction+8 is a plain u32 id (DuelAction::Deserialize
// sub_83B3B0: `this[2] = **(_DWORD **)(stream+16)`), not a pointer.
static void ChargeLogClass(const char* what, uint32_t obj) {
    if (!obj || IsBadReadPtr(reinterpret_cast<void*>(obj), 4)) {
        Log("[charge]   %s=%08x unreadable", what, obj); return;
    }
    uint32_t vt = *reinterpret_cast<uint32_t*>(obj);
    const char* nm = "?";
    __try {
        if (vt >= 0x00C00000u && vt <= 0x00F50000u && !IsBadReadPtr(reinterpret_cast<void*>(vt + 20), 4)) {
            uint32_t fn = *reinterpret_cast<uint32_t*>(vt + 20);        // slot 5 = descriptor getter
            if (fn >= 0x00401000u && fn < 0x00D25000u) {
                uint32_t desc = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(fn)(obj);
                if (desc && !IsBadReadPtr(reinterpret_cast<void*>(desc + 0x20), 4)) {
                    const char* c = *reinterpret_cast<const char**>(desc + 0x20);
                    if (c && !IsBadStringPtrA(c, 64)) nm = c;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { nm = "<threw>"; }
    Log("[charge]   %s=%08x vt=%08x class=\"%s\"", what, obj, vt, nm);
}

// Diagnostic: name every component in the entity's DArray at +128 (slot 5 -> descriptor+0x20).
// Read-only, once per entity.
static void ChargeDumpComponents(uint32_t ent) {
    static uint32_t done[8] = {0};
    static int doneN = 0;
    if (!ent || IsBadReadPtr(reinterpret_cast<void*>(ent), 132)) return;
    for (int i = 0; i < doneN; ++i) if (done[i] == ent) return;
    if (doneN < 8) done[doneN++] = ent;

    uint32_t arr = 0, packed = 0;
    if (!ChargeReadU32(ent + 128, &arr) || !ChargeReadU32(ent + 132, &packed)) return;
    uint32_t n = packed & 0x3FFF;
    Log("[charge] components of entity %08x: arr=%08x packed=%08x count=%u", ent, arr, packed, n);
    if (!arr || n == 0 || n > 256) return;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t c = 0;
        if (!ChargeReadU32(arr + 4 * i, &c) || !c) continue;
        if (IsBadReadPtr(reinterpret_cast<void*>(c), 4)) continue;
        uint32_t vt = *reinterpret_cast<uint32_t*>(c);
        const char* nm = "?";
        uint32_t size = 0;
        __try {
            if (vt >= 0x00C00000u && vt <= 0x00F50000u &&
                !IsBadReadPtr(reinterpret_cast<void*>(vt + 20), 4)) {
                uint32_t fn = *reinterpret_cast<uint32_t*>(vt + 20);
                if (fn >= 0x00401000u && fn < 0x00D25000u) {
                    uint32_t d = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(fn)(c);
                    if (d && !IsBadReadPtr(reinterpret_cast<void*>(d + 0x30), 4)) {
                        const char* q = *reinterpret_cast<const char**>(d + 0x20);
                        if (q && !IsBadStringPtrA(q, 64)) nm = q;
                        size = *reinterpret_cast<uint32_t*>(d + 0x2C);
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { nm = "<threw>"; }
        // does slot 25 look like code?
        uint32_t s25 = 0;
        if (vt >= 0x00C00000u && vt <= 0x00F50000u &&
            !IsBadReadPtr(reinterpret_cast<void*>(vt + 0x64), 4))
            s25 = *reinterpret_cast<uint32_t*>(vt + 0x64);
        Log("[charge]   [%2u] %08x vt=%08x size=%-5u slot25=%08x%s  class=\"%s\"",
            i, c, vt, size, s25,
            (s25 >= 0x00401000u && s25 < 0x00D25000u) ? " (code)" : "        ", nm);
    }
}

static const uint32_t  VT_ACTIONCOMPONENT  = EXE(0x00D940C8);

// the entity's ActionComponent, found by vtable in the component DArray at +128
static uint32_t ChargeTypeHash(uint32_t obj);

// Does this entity carry a behaviour of the given class? state+108 is an Entity, so its own type
// hash is always Entity's; the Prince is identified by his behaviour component.
static uint32_t ChargeFindBehaviour(uint32_t ent, uint32_t wantHash) {
    if (!ent || IsBadReadPtr(reinterpret_cast<void*>(ent), 136)) return 0;
    uint32_t arr = 0, packed = 0;
    if (!ChargeReadU32(ent + 128, &arr) || !ChargeReadU32(ent + 132, &packed)) return 0;
    uint32_t n = packed & 0x3FFF;
    if (!arr || n == 0 || n > 256) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t c = 0;
        if (!ChargeReadU32(arr + 4 * i, &c) || !c) continue;
        if (ChargeTypeHash(c) == wantHash) return c;
    }
    return 0;
}

static bool ChargeEntityHasBehaviour(uint32_t ent, uint32_t wantHash) {
    return ChargeFindBehaviour(ent, wantHash) != 0;
}

static uint32_t ChargeFindActionComponent(uint32_t ent) {
    if (!ent || IsBadReadPtr(reinterpret_cast<void*>(ent), 136)) return 0;
    uint32_t arr = 0, packed = 0;
    if (!ChargeReadU32(ent + 128, &arr) || !ChargeReadU32(ent + 132, &packed)) return 0;
    uint32_t n = packed & 0x3FFF;
    if (!arr || n == 0 || n > 256) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t c = 0;
        if (!ChargeReadU32(arr + 4 * i, &c) || !c) continue;
        if (IsBadReadPtr(reinterpret_cast<void*>(c), 4)) continue;
        if (*reinterpret_cast<uint32_t*>(c) == VT_ACTIONCOMPONENT) return c;
    }
    return 0;
}

// slot 6 is GetTypeHash on every RTTI class (Entity 0984415E, BhvPrince 62282978,
// ActionComponent BADD286C)
typedef uint32_t (__thiscall* GetTypeHashFn)(void* self);
static uint32_t ChargeTypeHash(uint32_t obj) {
    if (!obj || IsBadReadPtr(reinterpret_cast<void*>(obj), 4)) return 0;
    uint32_t vt = *reinterpret_cast<uint32_t*>(obj);
    if (vt < 0x00C00000u || vt > 0x00F50000u) return 0;
    if (IsBadReadPtr(reinterpret_cast<void*>(vt + 0x18), 4)) return 0;
    uint32_t fn = *reinterpret_cast<uint32_t*>(vt + 0x18);
    if (fn < 0x00401000u || fn >= 0x00D25000u) return 0;
    uint32_t h = 0;
    __try { h = reinterpret_cast<GetTypeHashFn>(fn)(reinterpret_cast<void*>(obj)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { h = 0; }
    return h;
}
enum : uint32_t { HASH_BHVPRINCE = 0x62282978u };

struct ChargeActor { uint32_t ent; uint32_t bhv; uint32_t pack; uint32_t bhvHash; };
static ChargeActor g_chargeActors[8] = {0};
static int         g_chargeActorN = 0;
static void ChargeNoteParticipant(uint32_t ent, uint32_t bhv, uint32_t pack) {
    if (!ent || !pack) return;
    for (int i = 0; i < g_chargeActorN; ++i) if (g_chargeActors[i].ent == ent) return;
    if (g_chargeActorN >= 8) return;
    // only packs that carry charge transitions
    uint32_t probe = 0;
    if (!ChargeReadU32(pack + CHARGE_BASE + CA_AttackerCharge + DA_DEFAULT, &probe) || !probe) return;
    uint32_t h = ChargeTypeHash(bhv);
    g_chargeActors[g_chargeActorN].ent     = ent;
    g_chargeActors[g_chargeActorN].bhv     = bhv;
    g_chargeActors[g_chargeActorN].pack    = pack;
    g_chargeActors[g_chargeActorN].bhvHash = h;
    ++g_chargeActorN;
    Log("[charge] participant #%d ent=%08x bhv=%08x pack=%08x bhvHash=%08x%s (AttackerCharge=%08x)",
        g_chargeActorN - 1, ent, bhv, pack, h,
        h == HASH_BHVPRINCE ? " = BhvPrince (the PLAYER)" : " = NPC", probe);
    ChargeDumpComponents(ent);
    ChargeDumpMoveset(ent);
}

// sub_A57150 -> sub_A56F50 ends with
//     if (this[21]) { v8 = sub_A22A50(this[21], actionId); if (v8) sub_A56790(v8, ...); }
// and sub_A22A50 looks the id up in the actor's action blocks: binary search of each block's sorted
// {id, action} table (block+24, count block+28 & 0x3FFF) over the DArray at moveset+0x2C/+0x30, then
// the reference DArray at moveset+0x10/+0x14. An unknown id silently plays nothing. The DLC's
// AdditionalActionBlocks belong in the moveset (ActionComponent+0x18 -> resolved -> +0x54).
static const uintptr_t ADDR_ACTION_LOOKUP = EXE(0x00A22A50);   // __thiscall(moveset, id) -> action
typedef uint32_t (__thiscall* ActionLookupFn)(void* moveset, uint32_t id);

// resolve a reference as the engine does: obj if the resolved bit is set, else 0
static uint32_t ChargeResolveRef(uint32_t ref) {
    if (!ref || IsBadReadPtr(reinterpret_cast<void*>(ref), 12)) return 0;
    uint32_t flags = *reinterpret_cast<uint32_t*>(ref + 8);
    if (!(flags & 0x10000000u)) return 0;
    return *reinterpret_cast<uint32_t*>(ref);
}

static void ChargeDumpMoveset(uint32_t ent) {
    static uint32_t done[8] = {0}; static int doneN = 0;
    for (int i = 0; i < doneN; ++i) if (done[i] == ent) return;
    if (doneN < 8) done[doneN++] = ent;

    uint32_t comp = ChargeFindActionComponent(ent);
    if (!comp) { Log("[charge] moveset: entity %08x has no ActionComponent", ent); return; }
    uint32_t ref = 0, cache = 0;
    ChargeReadU32(comp + 0x18, &ref);
    ChargeReadU32(comp + 0x54, &cache);
    uint32_t ms = cache ? cache : ChargeResolveRef(ref);
    Log("[charge] moveset: comp=%08x  +0x18ref=%08x  +0x54cache=%08x  -> moveset=%08x",
        comp, ref, cache, ms);
    if (!ms || IsBadReadPtr(reinterpret_cast<void*>(ms), 0x34)) {
        Log("[charge] moveset: NOT RESOLVED -- sub_A56F50 bails before the lookup, so every play "
            "call is a silent no-op");
        return;
    }
    uint32_t a1 = 0, c1 = 0, a2 = 0, c2 = 0;
    ChargeReadU32(ms + 0x10, &a1); ChargeReadU32(ms + 0x14, &c1);
    ChargeReadU32(ms + 0x2C, &a2); ChargeReadU32(ms + 0x30, &c2);
    Log("[charge] moveset %08x: blockRefs@+0x10=%08x n=%u   blocks@+0x2C=%08x n=%u",
        ms, a1, c1 & 0x3FFF, a2, c2 & 0x3FFF);

    // ask the engine whether our ids are known
    static const uint32_t kOff[5] = { CA_AttIntro, CA_AttackerCharge, CA_DefWaitCharge,
                                      CA_DefIntro, CA_AttRTW_Right };
    static const char* kNm[5] = { "AttackerIntro", "AttackerCharge", "DefenderWaitCharge",
                                  "DefenderIntro", "AttReturnToWaitRight" };
    for (int i = 0; i < g_chargeActorN; ++i) {
        if (g_chargeActors[i].ent != ent) continue;
        for (int q = 0; q < 5; ++q) {
            uint32_t id = ChargeResolveAction(g_chargeActors[i].pack, kOff[q], ent);
            uint32_t found = 0;
            __try { found = reinterpret_cast<ActionLookupFn>(ADDR_ACTION_LOOKUP)(
                                reinterpret_cast<void*>(ms), id); }
            __except (EXCEPTION_EXECUTE_HANDLER) { found = 0xFFFFFFFFu; }
            Log("[charge]   lookup %-22s id=%08x -> %s", kNm[q], id,
                found == 0xFFFFFFFFu ? "<threw>" : (found ? "FOUND" : "NOT IN ANY ACTION BLOCK"));
        }
        break;
    }
}

// the DLC's AdditionalActionBlocks, captured where the addon is applied
static uint32_t g_dlcBlockRefs[8] = {0};
static int      g_dlcBlockRefN = 0;
static void ChargeNoteBlockRef(uint32_t ref) {
    for (int i = 0; i < g_dlcBlockRefN; ++i) if (g_dlcBlockRefs[i] == ref) return;
    if (g_dlcBlockRefN < 8) g_dlcBlockRefs[g_dlcBlockRefN++] = ref;
}

// Splice the DLC blocks into the moveset's reference DArray at +0x10/+0x14 (the second list
// sub_A22A50 searches). Packing: count in the low 14 bits, capacity in the next 14 (sub_A56720).
// A fresh buffer is allocated; ptr is published before count.
//
// DLCBehaviorAddon step 5: merge AdditionalAnimTable into TargetAnimSet. An AnimPair is 8 bytes,
// two Animation references (SourceAnimation, TargetAnimation; AnimPair::Deserialize sub_9D4590 reads
// two 0x0FA3067F uids), so the table is an animation remap. Layouts (field offset = encoded >> 18):
//     addon+60      TargetAnimSet          (AnimSet reference)
//     addon+64/68   AdditionalAnimTable    (AnimPair[], ptr + packed)
//     AnimSet+12/16 AnimTable              (AnimPair[], ptr + packed)   name hash b10ff38e
// Ref slot = {obj, refcount, flags, uid}.
static uint32_t RefSlotUid(uint32_t slot) {
    uint32_t v = 0;
    return (slot && !IsBadReadPtr(reinterpret_cast<void*>(slot), 16) && ChargeReadU32(slot + 12, &v)) ? v : 0;
}
static uint32_t RefSlotObj(uint32_t slot) {
    uint32_t v = 0, fl = 0;
    if (!slot || IsBadReadPtr(reinterpret_cast<void*>(slot), 16) || !ChargeReadU32(slot + 8, &fl) ||
        !(fl & 0x10000000u)) return 0;
    return ChargeReadU32(slot, &v) ? v : 0;
}
// an object's uid through the registry slot its +4 indexes (sub_5137B0 / sub_513680)
static uint32_t ObjUidOf(uint32_t obj) {
    __try {
        uint32_t packed = 0, pages = 0, page = 0, uid = 0;
        if (!obj || !ChargeReadU32(obj + 4, &packed)) return 0;
        const uint32_t idx = (packed & 0xE3FFFFFFu) - 1;
        if (idx == 0xFFFFFFFFu || !ChargeReadU32(EXE(0x00E483B0) + 112, &pages) || !pages) return 0;
        if (!ChargeReadU32(pages + 12 * (idx >> 14), &page) || !page) return 0;
        return ChargeReadU32(page + 16 * (idx & 0x3FFF) + 12, &uid) ? uid : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static uint32_t g_animMerged[8] = {0};
static int      g_animMergedN = 0;

static bool ChargeMergeAnimTable(uint32_t addon) {
    if (!addon || IsBadReadPtr(reinterpret_cast<void*>(addon), 72)) return false;

    uint32_t pairsPtr = *reinterpret_cast<uint32_t*>(addon + 64);
    uint32_t pairsPk  = *reinterpret_cast<uint32_t*>(addon + 68);
    uint32_t nPairs   = pairsPk & 0x3FFF;
    if (!nPairs) {                       // nothing to merge -- five of six resources
        if (g_animMergedN < 8) g_animMerged[g_animMergedN++] = addon;
        return true;
    }
    uint32_t setRef = *reinterpret_cast<uint32_t*>(addon + 60);
    uint32_t animSet = ChargeResolveRef(setRef);
    if (!animSet) {
        // the reference is not resolved yet at addon-apply time; the tick retries
        static int n = 0;
        if (n++ < 4)
            Log("[charge] animtable: addon %08x has %u AnimPairs but TargetAnimSet ref %08x is not "
                "resolved yet -- will retry", addon, nPairs, setRef);
        return false;
    }
    static uint32_t s_quietLogged[8] = {0}; static int s_quietN = 0;
    auto once = [&](void) -> bool {
        for (int i = 0; i < s_quietN; ++i) if (s_quietLogged[i] == addon) return false;
        if (s_quietN < 8) s_quietLogged[s_quietN++] = addon;
        return true;
    };
    if (IsBadReadPtr(reinterpret_cast<void*>(animSet), 20) || !pairsPtr ||
        IsBadReadPtr(reinterpret_cast<void*>(pairsPtr), nPairs * 8)) {
        if (once()) Log("[charge] animtable: addon %08x AnimSet %08x / pairs %08x unreadable -- not merged",
                        addon, animSet, pairsPtr);
        return false;
    }

    uint32_t dstPtr = *reinterpret_cast<uint32_t*>(animSet + 12);
    uint32_t dstPk  = *reinterpret_cast<uint32_t*>(animSet + 16);
    uint32_t nDst   = dstPk & 0x3FFF;
    if (nDst > 4096) {
        if (once()) Log("[charge] animtable: addon %08x AnimSet %08x table count %u implausible -- not merged",
                        addon, animSet, nDst);
        return false;
    }
    // check that the DLC pairs are in the table, not that we merged once: a save load can rebuild the
    // AnimSet's table
    if (dstPtr && nDst && !IsBadReadPtr(reinterpret_cast<void*>(dstPtr), nDst * 8)) {
        for (uint32_t i = 0; i < nDst; ++i)
            if (memcmp(reinterpret_cast<void*>(dstPtr + i * 8), reinterpret_cast<void*>(pairsPtr), 8) == 0) {
                if (once()) {
                    Log("[charge] animtable: addon %08x -- AnimSet %08x (uid %08x) already holds its first pair at "
                        "[%u] of %u; %u pairs:", addon, animSet, ObjUidOf(animSet), i, nDst, nPairs);
                    for (uint32_t k = 0; k < nPairs && k < 12; ++k) {
                        const uint32_t sr = *reinterpret_cast<uint32_t*>(pairsPtr + k * 8);
                        const uint32_t dr = *reinterpret_cast<uint32_t*>(pairsPtr + k * 8 + 4);
                        Log("[charge]   pair[%u] src ref %08x (uid %08x obj %08x) -> dst ref %08x (uid %08x obj %08x)", k,
                            sr, RefSlotUid(sr), RefSlotObj(sr), dr, RefSlotUid(dr), RefSlotObj(dr));
                    }
                }
                return true;
            }
    }
    uint32_t total = nDst + nPairs;
    void* buf = EngineAlloc(total * 8);
    if (!buf) { Log("[charge] animtable: EngineAlloc(%u) failed", total * 8); return false; }

    __try {
        uint8_t* dst = reinterpret_cast<uint8_t*>(buf);
        if (dstPtr && nDst) memcpy(dst, reinterpret_cast<void*>(dstPtr), nDst * 8);
        memcpy(dst + nDst * 8, reinterpret_cast<void*>(pairsPtr), nPairs * 8);
        // both arrays now share the reference objects: take a count on each one copied
        for (uint32_t i = 0; i < nPairs; ++i) {
            for (int k = 0; k < 2; ++k) {
                uint32_t r = *reinterpret_cast<uint32_t*>(dst + (nDst + i) * 8 + k * 4);
                if (r && !IsBadWritePtr(reinterpret_cast<void*>(r + 4), 4))
                    InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(r + 4), 1);
            }
        }
        *reinterpret_cast<uint32_t*>(animSet + 12) = reinterpret_cast<uint32_t>(buf);
        *reinterpret_cast<uint32_t*>(animSet + 16) = total | (total << 14);
        if (g_animMergedN < 8) g_animMerged[g_animMergedN++] = addon;
        Log("[charge] MERGED %u AnimPairs into AnimSet %08x (%u -> %u entries, buf %08x -> %p) "
            "-- addon %08x", nPairs, animSet, nDst, total, dstPtr, buf, addon);
        for (uint32_t i = 0; i < nPairs && i < 12; ++i)
            Log("[charge]   pair[%u] src=%08x dst=%08x", i,
                *reinterpret_cast<uint32_t*>(pairsPtr + i * 8),
                *reinterpret_cast<uint32_t*>(pairsPtr + i * 8 + 4));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[charge] animtable: merge FAULTED (%08X)", GetExceptionCode());
        return false;
    }
}

// addons whose anim table still waits for TargetAnimSet to resolve
static uint32_t g_animPending[8] = {0};
static int      g_animPendingN = 0;
static void ChargeNoteAnimAddon(uint32_t addon) {
    for (int i = 0; i < g_animPendingN; ++i) if (g_animPending[i] == addon) return;
    if (g_animPendingN < 8) g_animPending[g_animPendingN++] = addon;
}
static void ChargeAnimTableTick() {
    for (int i = 0; i < g_animPendingN; ++i)
        if (g_animPending[i]) { if (ChargeMergeAnimTable(g_animPending[i])) g_animPending[i] = 0; }
}

// Per moveset: each duellist has its own. Called for each live duellist as soon as the duel shows
// it, since the addon's target is not the entity fighting.

// cleared on ChargeBegin so re-entering the charge replays its transitions
// bypass the (holder, action, loop) cache for one call on this actor only

// EnemySpawnEvent.StartWithClash sightings: the authored trigger
struct ClashEvent { uint32_t obj; uint32_t arena; uint8_t shifter; };
static ClashEvent g_clashEvents[16] = {0};
static int        g_clashEventN = 0;
static void ChargeNoteClashEvent(uint32_t obj, uint32_t arena, bool shifter) {
    for (int i = 0; i < g_clashEventN; ++i) if (g_clashEvents[i].obj == obj) return;
    if (g_clashEventN < 16) {
        g_clashEvents[g_clashEventN].obj = obj;
        g_clashEvents[g_clashEventN].arena = arena;
        g_clashEvents[g_clashEventN].shifter = shifter ? 1 : 0;
        ++g_clashEventN;
    }
    Log("[charge] StartWithClash AUTHORED on EnemySpawnEvent %08x (arena=%08x shifter=%u) -- "
        "this fight is meant to open with a clash", obj, arena, shifter ? 1u : 0u);
}

// Jump press source for the charge mash. sub_8F2B58's deadline is a button-mash detector
// (InputTimerLimitSec 0.25 s per press); PS3 tests the press with sub_6438F0(inputState, buttonId).
// The engine's per-device button bytes are read (see the pad-state block):
//     device + 0x20 + button   live      device + 0x10 + button   previous frame
// indexed by Pad::PadButton. Button1 (index 0) is jump, as PS3's sub_6438F0(inputObj, 0). Every
// device is scanned.
static const int PAD_BUTTON_JUMP   = 0;          // Pad::PadButton::Button1 (Leg / Jump / A / Space)
static const int PAD_BUTTON_ATTACK = 1;          // Pad::PadButton::Button2 (Sword / Attack / X / LMB)
#define PAD_BUTTON_JUMP_ASM 0                  // same value, usable from __asm

static bool PadAnyDown(int button);            // defined with the pad block, below
static uint32_t PadDeviceTable(uint32_t* countOut);   // same block
static uint32_t PadDevice(uint32_t idx);              // same block

// "Jump pressed since the last look": a sticky flag, as PS3 asks once per update; a counter
// built a backlog at our tick rate.
static volatile LONG g_jumpPressedSticky = 0;
static volatile LONG g_attackPressedSticky = 0;
// raised while a charge or its QTE runs (DLC_NO_JUMP_CONSUME disables it)
static volatile LONG g_chargeOwnsJump = 0;
// Diagnostic counters: edges seen by the sampler vs mash updates
static volatile LONG g_samplerPresses = 0;
static volatile LONG g_samplerPolls   = 0;
// Distance overrides (0 = authored). dlc_dll.cfg:
//     DLC_CHARGE_DIST=12.5    minimum range to start a charge (authored: TriggerClash+MinSprint)
//     DLC_CLASH_DIST=4.0      range at which the charge becomes the clash (TriggerClashDistance)
static float g_chargeDistOverride = 0.0f;
static float g_clashDistOverride  = 0.0f;

// Sprint-ratio band, from sub_8E0AF8's TOC constants (TOC base .toc + 0x8000 = 0x013A1578):
//     TOC-23516 = 0x0139B99C = 0.3      ratio low bound
//     TOC-23528 = 0x0139B990 = 1.0      ratio high bound
//     TOC-23512 = 0x0139B9A0 = 30000.0  time units per second (7530h in sub_5289B0)
//     TOC-23504 = 0x0139B9A8 = 448.0    deadline minimum
//
//     if (dist < TriggerClash + MinSprint) {
//         ratio = (dist - TriggerClash) / MinSprint;
//         if (ratio <= 0.3f || ratio >= 1.0f) clash immediately;
//         else sprint, slowed by the ratio;
//     }
//     // dist >= TriggerClash + MinSprint: full-speed sprint
//
// With TriggerClash 6.25 and MinSprint 3.00: <= 6.25 no charge, 6.25..7.15 immediate clash,
// 7.15..9.25 slowed sprint, >= 9.25 full sprint.
static const float CHARGE_RATIO_LO = 0.3f;
static const float CHARGE_RATIO_HI = 1.0f;

// The mash is sampled on its own 200 Hz thread: our tick (~8 Hz) is slower than the 0.25 s window.
// It reads the engine's live pad byte; no engine writes.
static HANDLE g_inputThread = nullptr;

// Counts 0->1 transitions of the live byte itself; the engine's own `!prev && cur` edge would repeat
// at 200 Hz.
//
// PadConsume clears the live byte (device+0x20) for a button; not used (see below).
static void PadConsume(int button) {
    if (button < 0 || button >= 16) return;
    uint32_t cnt = 0;
    uint32_t arr = PadDeviceTable(&cnt);
    if (!arr) return;
    for (uint32_t d = 0; d < cnt && d < 8; ++d) {
        uint32_t dev = PadDevice(d);
        if (!dev) continue;
        __try { *reinterpret_cast<uint8_t*>(dev + 0x20 + button) = 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}

static DWORD WINAPI ChargeInputThread(LPVOID) {
    bool prevDownJump = false;
    bool prevDownAttack = false;
    for (;;) {
        InterlockedIncrement(&g_samplerPolls);
        bool downJump = PadAnyDown(PAD_BUTTON_JUMP);
        if (downJump && !prevDownJump) {
            InterlockedExchange(&g_jumpPressedSticky, 1);
            InterlockedIncrement(&g_samplerPresses);
        }
        prevDownJump = downJump;

        bool downAttack = PadAnyDown(PAD_BUTTON_ATTACK);
        if (downAttack && !prevDownAttack) {
            InterlockedExchange(&g_attackPressedSticky, 1);
            InterlockedIncrement(&g_samplerPresses);
        }
        prevDownAttack = downAttack;

        // not called: clearing the live byte also hid presses from PadAnyDown. Suppressing sub_528800
        // already stops locomotion from acting on jump.
        (void)&PadConsume;   // kept for reference; deliberately not called
        Sleep(5);
    }
}
static void ChargeStartInputThread() {
    if (g_inputThread) return;
    g_inputThread = CreateThread(nullptr, 0, &ChargeInputThread, nullptr, 0, nullptr);
    Log("[charge] jump/attack sampler thread %s (200 Hz -- the game tick is ~8 Hz, far too slow for a "
        "%.2fs mash window)", g_inputThread ? "started" : "FAILED TO START", 0.25f);
}

static void ChargeSampleInput() {
    ChargeStartInputThread();
}
// "Jump pressed since the last ask?" One press answers yes once.
static bool ChargeTakePress() {
    return InterlockedExchange(&g_jumpPressedSticky, 0) != 0;
}
static bool ChargeTakeAttackPress() {
    return InterlockedExchange(&g_attackPressedSticky, 0) != 0;
}

// set by a jump during a StartWithClash fight; the engine's dash state that follows is the charge

// The ComplexCharge graph states PC never shipped. PC's CharacterGraphStateType enum ends where the
// DLC's begins:
//     PC :  309 CGST_Any   310 CGST_Root   311 CGST_COUNT
//     PS3:  310 CGST_Root
//           311 CGST_ComplexCharge_Instigator   312 CGST_ComplexCharge_Defender
//           313 CGST_ComplexCharge_Start        314 CGST_ComplexCharge_Stop
//           315 CGST_ComplexCharge_Sprint       316 CGST_ComplexCharge_Stunned
//           317..322 CGST_ShapeShift*           323 CGST_COUNT
// The DLC's camera/FX rules (GraphRuleBook "DLC_Sprint_Clash", e0d74152) key on 311/312.
// The tree is built in code; the builder's get-or-create is
//     sub_5EB910(container /*ecx*/, &id) -> slot     (20-byte node, id at +0)
// and a node is {id, children ptr, children count, ...}, so its child container is node+4.
// Path: Root -> Fight -> <state> -> <phase>, e.g. sub_812770 calls
// sub_6BBF90(entity+196, 150, 156, 144) = Fight/Attack/Enter; PS3's charge uses (150, 311, 313).
// (150 Fight, 156 Attack, 144 Enter, 309 Any.)
static const uintptr_t ADDR_CGST_CONTAINER = EXE(0x00F37F7C);   // holds the root container object
static const uintptr_t ADDR_CGST_GETADD    = EXE(0x005EB910);   // __thiscall(container, &id) -> node
// __thiscall(manager, entity+196, Fight, state, phase), retn 10h. Call site in sub_812770:
//     mov edx,[esi+6Ch] / push 90h(144 Enter) / push 9Dh(157) / push 96h(150 Fight)
//     add edx,0C4h / push edx / mov ecx, dword_F37F28 / call sub_6BBF90
typedef void* (__thiscall* CgstGetAddFn)(void* container, uint32_t* id);

enum : uint32_t {
    CGST_ENTER = 144, CGST_FIGHT = 150, CGST_ATTACK = 156, CGST_ANY = 309, CGST_ROOT = 310,
    CGST_CC_INSTIGATOR = 311, CGST_CC_DEFENDER = 312, CGST_CC_START = 313,
    CGST_CC_STOP = 314, CGST_CC_SPRINT = 315, CGST_CC_STUNNED = 316,
    CGST_COMPLEXATTACK = 159, CGST_EXIT = 149,
    // sub_7EA8A0 sets Fight/ComplexAttack/260 for mode 4 and /300 for mode 3; the DLC's "Clash
    // Instigator" book keys on 260
    CGST_CA_QTE = 260, CGST_CA_MASH = 300
};

// sub_5EB910 returns the array slot, not the node
// (`result = *this; while (**result != *a2) ++result; return result;`), so the container is scanned
// here and sub_5EB910 is only used to allocate
static void* ChargeCgstFind(void* container, uint32_t id) {
    if (!container || IsBadReadPtr(container, 8)) return nullptr;
    uint32_t arr = *reinterpret_cast<uint32_t*>(container);
    uint32_t packed = *(reinterpret_cast<uint32_t*>(container) + 1);
    uint32_t n = packed & 0x3FFF;
    if (!arr || n > 4096 || IsBadReadPtr(reinterpret_cast<void*>(arr), n * 4)) return nullptr;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t node = *reinterpret_cast<uint32_t*>(arr + 4 * i);
        if (!node || IsBadReadPtr(reinterpret_cast<void*>(node), 4)) continue;
        if (*reinterpret_cast<uint32_t*>(node) == id) return reinterpret_cast<void*>(node);
    }
    return nullptr;
}

// a new node only has its id written (sub_5EB910: `*v7 = *v2`); zero the rest
static void* ChargeCgstChild(void* container, uint32_t id, bool* created) {
    void* n = ChargeCgstFind(container, id);
    if (n) return n;
    uint32_t desc = id;
    __try { reinterpret_cast<CgstGetAddFn>(ADDR_CGST_GETADD)(container, &desc); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    n = ChargeCgstFind(container, id);
    if (!n) return nullptr;
    if (created) *created = true;
    __try {
        uint32_t* w = reinterpret_cast<uint32_t*>(n);
        w[1] = 0; w[2] = 0; w[3] = 0; w[4] = 0;    // empty child list + clean tail
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}

static bool g_cgstReady = false;
static void ChargeEnsureCgstNodes() {
    if (g_cgstReady) {
        // re-check every 2 s that 311 is still under Root -> Fight; a load can rebuild the tree
        static DWORD s_next = 0;
        DWORD now = GetTickCount();
        if (now < s_next) return;
        s_next = now + 2000;
        void* rc = *reinterpret_cast<void**>(ADDR_CGST_CONTAINER);
        void* r  = ChargeCgstFind(rc, CGST_ROOT);
        void* f  = r ? ChargeCgstFind(reinterpret_cast<uint8_t*>(r) + 4, CGST_FIGHT) : nullptr;
        void* s  = f ? ChargeCgstFind(reinterpret_cast<uint8_t*>(f) + 4, CGST_CC_INSTIGATOR) : nullptr;
        if (s) return;
        g_cgstReady = false;
        Log("[charge] CGST: ComplexCharge nodes are gone (root=%p fight=%p) -- rebuilding", r, f);
    }
    void* rootC = *reinterpret_cast<void**>(ADDR_CGST_CONTAINER);
    if (!rootC || IsBadReadPtr(rootC, 8)) return;      // graph not built yet

    bool made = false;
    void* nRoot = ChargeCgstFind(rootC, CGST_ROOT);
    if (!nRoot) return;                       // graph not built yet -- retry next tick, quietly
    void* nFight = ChargeCgstChild(reinterpret_cast<uint8_t*>(nRoot) + 4, CGST_FIGHT, &made);
    if (!nFight) {
        static int n = 0;
        if (n++ < 3) {
            uint32_t* rc = reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(nRoot) + 4);
            Log("[charge] CGST: cannot reach CGST_Fight under Root -- Root node=%p children "
                "ptr=%08x count=%u", nRoot, rc[0], rc[1] & 0x3FFF);
        }
        return;
    }

    static const uint32_t kSides[2] = { CGST_CC_INSTIGATOR, CGST_CC_DEFENDER };
    // include the generic phases: a state ends by firing its Exit phase, which needs a node
    static const uint32_t kPhases[6] = { CGST_CC_START, CGST_CC_STOP, CGST_CC_SPRINT,
                                         CGST_CC_STUNNED, CGST_ENTER, CGST_EXIT };
    int createdN = 0;
    for (int i = 0; i < 2; ++i) {
        bool c1 = false;
        void* side = ChargeCgstChild(reinterpret_cast<uint8_t*>(nFight) + 4, kSides[i], &c1);
        if (!side) { Log("[charge] CGST: failed to create node %u", kSides[i]); return; }
        if (c1) ++createdN;
        for (int k = 0; k < 6; ++k) {
            bool c2 = false;
            if (ChargeCgstChild(reinterpret_cast<uint8_t*>(side) + 4, kPhases[k], &c2) && c2)
                ++createdN;
        }
    }
    // The DLC's clash presentation keys on CGST_ComplexAttack (159). GraphRuleBook "Clash Instigator"
    // (e9308072) triples:
    //     150/311/309   150/159/144   150/159/144   150/159/260
    //     150/159/260   150/159/161   150/159/260   150/159/160
    // i.e. Fight -> ComplexAttack -> Enter / Defeat(160) / Survival(161) / 260.
    static const uint32_t kCaPhases[6] = { CGST_ENTER, 160, 161, 260, CGST_ANY, CGST_EXIT };
    bool cca = false;
    void* nCA = ChargeCgstChild(reinterpret_cast<uint8_t*>(nFight) + 4, CGST_COMPLEXATTACK, &cca);
    if (nCA) {
        if (cca) ++createdN;
        for (int k = 0; k < 6; ++k) {
            bool c3 = false;
            if (ChargeCgstChild(reinterpret_cast<uint8_t*>(nCA) + 4, kCaPhases[k], &c3) && c3)
                ++createdN;
        }
    } else {
        Log("[charge] CGST: could not reach CGST_ComplexAttack(159) under Fight");
    }
    g_cgstReady = true;
    Log("[charge] CGST: ComplexCharge graph nodes ready under Root(310)->Fight(150) -- %d node(s) "
        "created (311/312 x 313/314/315/316). The DLC's DLC_Sprint_Clash rules key on 311/312.",
        createdN);
}

// sub_8D3818 picks the clash attack from Attacks[] by sub-type; here the code is at +0 (variants: +4).
//
// The fight manager:
//   mgr = *(u32*)0x00F38130
//   mgr+64   -> Ref*  one participant   (sub_812770)
//   mgr+672  -> Ref*  the other, the enemy side (sub_7CCEF0 -> sub_58BC40)
//   Ref: object +0, flags +8, resolved when (flags & 0x10000000).
//   sub_7CCC80(mgr, entity, 1) -> that entity's duellist slot; slot+592 is the attack selector
//   (sub_7218A0): +8 counter, +12 current DuelAttackData, +16 pending, +20 previous. Slot 4 promotes
//   pending -> current (sub_654910), slot 5 returns pending (sub_812770 stores it at duelState+816).
//   AI selector: vtable 0xD506F8, 24 bytes, slot 5 `return this[4]`; player's: vtable 0xD681D0,
//   36 bytes, slot 5 `return *this[4]`.
static const uintptr_t ADDR_DUELMGR_PTR = EXE(0x00F38130);

static uint32_t ChargeDuelMgr() {
    uint32_t m = 0;
    if (!ChargeReadU32(static_cast<uint32_t>(ADDR_DUELMGR_PTR), &m)) return 0;
    return m;
}

// mgr+off holds a pointer to a Ref; return the resolved object
static uint32_t ChargeMgrEntity(uint32_t mgr, uint32_t off) {
    uint32_t ref = 0, flags = 0, obj = 0;
    if (!mgr || !ChargeReadU32(mgr + off, &ref) || !ref) return 0;
    if (!ChargeReadU32(ref + 8, &flags) || !(flags & 0x10000000)) return 0;
    if (!ChargeReadU32(ref, &obj)) return 0;
    return obj;
}

// both duellists; the Prince identified by his behaviour
static bool ChargeLiveDuellists(uint32_t* prince, uint32_t* enemy) {
    uint32_t mgr = ChargeDuelMgr();
    if (!mgr) return false;
    uint32_t a = ChargeMgrEntity(mgr, 64);
    uint32_t b = ChargeMgrEntity(mgr, 672);
    if (!a && !b) return false;
    bool pa = a && ChargeEntityHasBehaviour(a, HASH_BHVPRINCE);
    bool pb = b && ChargeEntityHasBehaviour(b, HASH_BHVPRINCE);
    if (pa)      { *prince = a; *enemy = b; return b != 0; }
    if (pb)      { *prince = b; *enemy = a; return a != 0; }
    return false;
}

// the enemy's duel object, which the clash QTE runs on (ChargeClashDuel)
// DLC_NO_KING_WAIT: leave the defender's duel in its current sub-state
// DuelEventType_WaitForDuelNodeStart goes to the defender as well, as on console; without it the
// King slaps the Prince out of the jump (16 JumpStep -> 19 Slapping). DLC_WAITNODE_ATTACKER_ONLY
// sends it to the attacker alone.
// while non-zero, Duel::EnterSlapping is refused for this duel object (ChargeSlapHook)

static float ChargeScalar(uint32_t pack, uint32_t off, float fallback) {
    float v;
    if (ChargeReadF32(pack + CHARGE_BASE + off, &v)) return v;
    return fallback;
}

// the states

// Parking the duel in ComplexAttack during the sprint (DLC_OWN_DUEL, off). A new duel state cannot
// be added: sub_82F240 registers each at a fixed offset in the manager:
//     lea ecx, [esi+1878h]; push offset sub_8028C0; push esi; call [edx+10h]   // enter/exit
//     lea ecx, [esi+1830h]; call sub_5C3EC0
//     lea ecx, [esi+1898h]; push offset sub_802A40; push esi; call [edx+0Ch]   // update
//     lea ecx, [esi+1830h]; call sub_929090
// ComplexAttack with duel+824 null is inert (sub_802A40 returns at once), but the engine leaves it
// within a frame.

// Current/next graph state pair. PopStateRuleCondition (names from the PS3 field table):
//     [0] CharacterType          PAISCT: Prince 0 / Lover 1 / CurrentEnemy 2   @+8
//     [1] CharacterCurrentState  PopCharacterGraphStateDescription             @+12
//     [2] CharacterNextState     PopCharacterGraphStateDescription             @+36
// Test (vtable 0xD5AF20 slot 11 = sub_6D1850):
//     next = sub_6A2E50(mgr, ct);    // ((DWORD*)mgr[66])[ct]  -> mgr+264
//     cur  = sub_6A2E70(mgr, ct);    // ((DWORD*)mgr[68])[ct]  -> mgr+272
//     return next && cur && sub_6CEE10(cond+12, cur + 80) && sub_6CEE10(cond+36, next + 80);
// The graph-state manager (dword_F37F28) keeps per-character channels: +272 current path, +264 next
// path. SprintAttack_Start (which shows the button glyph) needs current {150,311,313} and next
// {150,311,315} at the same time. sub_6CEE10 compares element-wise with 309 (Any) as a wildcard on
// either side; a channel's path is at channel+84, packed count at +88. (PS3's mash writes +20 on the
// +264 channels through sub_7EC5A8.)

// Clash element (ChargeAction field 28 "Attacks", element typehash d357417d):
//   AttackByEnemy  (12 bytes)
//       +0  TargetNPCSubType   enum 8f6d3e72   (sub_38BF98 / PC sub_58BC40)
//       +4  TargetDuelPack     Ref<DuelPack>
//       +8  Attack             Ref* -> DuelAttackData (51a14fc8)
// so Attacks is a table of clash attacks keyed by the enemy's sub-type.
//   DuelAttackData (96 bytes, 23 fields)
//       +0x10 ActionID (array)   +0x18 AttackID     +0x1c/+0x20 AttackMoveStance*
//       +0x30 AttackType  enum 708ceb82 = DuelAttackType: Invalid/Modifier/Complex/Acrobatic/
//                                          Grab/Lover/Sword
//       +0x50 ButtonCancelSlowdown (array of button enum 26176692)
// PS3 hands it to the selector (`vtable[3](character+0x354, data)`, PC slot+592); here it is parked
// as the pending attack, which slot 4 promotes and duelState+816 carries.

// Running the ComplexAttack state ourselves (PC's duel HSM never enters it in this fight), with the
// engine's functions in the engine's order:
//   sub_812E00(duel)   Duel::EnterComplexAttack: sub-state 4, mode 0 via slot 108, event 59
//                      (ComplexAttackStart) at both duellists, sub_844160(20) (camera mode broadcast)
//   sub_8028C0(duel)   child enter: pending attack off the selector (slot+592, vtable[5]) into
//                      duel+824, ComplexAttackType to dword_F37F28+340, promote (vtable[4]), play
//                      EngageActionID (+0x60), snap onto the opponent
//   sub_802A40(duel)   the update: Engage -> WooActionID (+0x64, the mash) -> replay Woo per
//                      accepted mash -> slow motion via sub_9035F0
//   sub_7E9DE0(duel)   the exit
// The mash gate is duel+724, set by sub_7EA8A0 = slot 108 (+0x1B0) of off_D6D238, the vtable at
// duel+104 (installed by sub_809BE0); its this+620 is duel+724:
//     1 = success   -> duel event 8  (ComplexAttackSuccess)
//     2 = failure   -> duel event 9  (ComplexAttackFailed)
//     3 = mash accepted -> sub_6BBF90(entity+196, 150, 159, 300)
//     4 = QTE active    -> sub_6BBF90(entity+196, 150, 159, 260)  + sub_65A770 (slow-mo)
// Mode 4 dereferences *(DWORD*)(*(DWORD*)(duel+828) + 252); only used when duel+828 is set.

// DLC_CA_MANUAL: the old hand-played Engage + forced mode 4, for comparison
// Clash runs through the response/struggle path (sub_803440 + sub_803600). The native Engage/Woo QTE
// (DLC_CA_NATIVE_QTE) runs, but nothing found yet takes the duel out of sub-state 4 afterwards.


// The sprint's mash prompt is CGST 150/159/260 (mode 4's state; mode 3 = 150/159/300).
// PS3's sub_8F2B58 also publishes the sustain result every update:
//     chan = sub_7EC5A8(graphMgr, sub_7EF038(entityMgr, playerEntity + 180));
//     if (chan) *(DWORD *)(chan + 20) = <1 on an accepted press, 0 otherwise>;
// with sub_7EC5A8(mgr, i) = ((DWORD *)mgr[264])[i], the same channel array.

// Input magnitude. sub_7E0370 (duel+104 vtable slot 121, +0x1E4) is the DashMvtSideTypes getter:
//     if (*(float *)(this + 328) < 0.25f || the vector at (this + 296) is all zeros) return 0;
//     angle = sub_528D80(this + 296, &forward, &up);
//     if (fabs(angle) <= 0.7853982f) return <toward: 0, or 2/3 when byte[this+62]>;
//     if (angle < -0.7853982f && angle > -2.3561945f) return 2;   // left
//     if (angle >  0.7853982f && angle <  2.3561945f) return 3;   // right
//     return 1;                                                    // away
// 0 means toward or nothing held, so the same 0.25 magnitude is required as well.
static const float    DMVT_MIN_MAG     = 0.25f;

// Diagnostic: dump the authored charge parameters of every captured DuelPackAddon.
//
// Duel sub-states. A new duel state cannot be added (the delegate at duelState+0x1230 is a fixed
// two-callback holder; registrar sub_731060, invokers sub_58EF20 / sub_58EF00), so the charge
// substitutes the action inside an existing enter. Both commits:
//     008128d6  call sub_7DDD40        ; pick the DuelAction variant
//     008128df  mov  edi,[eax+8]       ; chosen action id
//     008128ec  mov  [esi+380h],edi    ; commit (6 bytes, no branch targets)
//     0081292c  call sub_7EA390
//     0081293f  call sub_7D0990
// sub_813D60 commits the same way at 0x813E3D.
//
// The duel object's sub-state is at +140 (DuelSubState table 0xE4D7A8, 12-byte {name, id, hash}):
//     0 None            1 CounterAttack   2 Attack        3 JumpAttack
//     4 ComplexAttack   5 ComplexAttackDefense           6 Strafe        7 Wait
//     8 WaitSpecial     9 Hurt           10 Block        11 Deflect      12 Deflected
//    13 BlockCounterAttack              14 Repulsion     15 Death        16 JumpStep
//    17 Dummy           18 ProjectedOnIngredient         19 Slapping     20 InterruptedAttack
//    21 InterruptOpponentAttack         22 KnockedDown   23 WaitAttitudeIntro
//    24 DeflectAttack
// Enters (all registered from sub_82F240; each writes its id to +140):
//     1 -> 0x811910   2 -> 0x8125D0   3 -> 0x813D60   4 -> 0x812E00   5 -> 0x8134D0
//     6 -> 0x811F00   7 -> 0x811A10   8 -> 0x811D80   9 -> 0x813550  10 -> 0x812F20
//    11 -> 0x813210  12 -> 0x813A90  13 -> 0x812CF0  14 -> 0x812B60  15 -> 0x8139D0
//    16 -> 0x8123F0  17 -> 0x811970  18 -> 0x826330  19 -> 0x813C50  20 -> 0x812D40
//    21 -> 0x813B70  22 -> 0x813740  23 -> 0x811E20  24 -> 0x813400
// sub_812770 is the shared enter of the Attack family (2 / 1 / 24). state+108 is the owner entity,
// state+112 the opponent (both enters pass +112 to sub_7DDD40).
// PS3 range test: sprint while dist^2 > (TriggerClashDistance + MinimumSprintDistance)^2;
// sub_8D9558 clashes at once if dist^2 < TriggerClashDistance^2.
// PS3's ComplexCharge init sub_8D85F0 is gated on *(u8*)(FightManager + 0xBA2), which sub_5E9904
// sets to FindByTypeHash(list, 0xB98B6142 = CRC32("DLCWorldComponent")) != nullptr.
// Direction from the JumpStep enter sub_8123F0:
//     edi = this + 0x68
//     eax = [[this+0x68] + 0x1E4]        ; vtable offset 484
//     ecx = edi ; call eax               ; __thiscall(this+104) -> int
// DashMvtSideTypes (enum 0xE5A578): 0 Up (toward, or nothing held), 1 Down, 2 Left, 3 Right.
static const char* kDashSide[4] = { "Up/none", "Down", "Left", "Right" };

// The engine's pad state. UserInputCondition (5b6ab63f, desc 0xEB35F8) holds an InputReader at +8;
// its Test (vtable 0xD82030 slot 11 = sub_90FC90):
//     reader = *(this + 8);  if (!reader) return 0;
//     value  = (*(float (__thiscall **)(int))(*(DWORD *)reader + 36))(reader);   // slot 9
//     pressed = fabs(value) > 0.0005f;
// PadButtonReader (2f01f1a1, vtable 0xD8A624) overrides slot 9 with sub_9725D0, which walks
// Buttons[] (+1904, count +1908) with one of three queries by the press type at +1916, combined by
// +1912 (AND/OR) and inverted by +1924:
//     sub_528800  __thiscall(binding, int button, int ctx)              retn 8    !prev && cur
//     sub_528860  __thiscall(binding, int button, int ctx)              retn 8     prev && !cur
//     sub_5289B0  __thiscall(binding, int button, float secs, int ctx)  retn 0Ch   cur && held>=secs
// All three resolve the pad state the same way:
//     mgr    = *(DWORD*)(*(DWORD*)0x00F0E804 + 4);
//     arr    = *(DWORD*)(mgr + 0x24);
//     count  = *(DWORD*)(mgr + 0x28) & 0x3FFF;
//     device = arr[padIndex];
//     prev   = *(BYTE*)(device + 0x10 + button);
//     cur    = *(BYTE*)(device + 0x20 + button);
// `button` is a Pad::PadButton (enum 26176692, table 0xE46378):
//     Button1..Button4 = 0..3,  PadDown 4, PadLeft 5, PadUp 6, PadRight 7,
//     Select 8, Start 9, ShoulderLeft1 10, ShoulderLeft2 11, ShoulderRight1 12,
//     ShoulderRight2 13, StickLeft 14, StickRight 15.

static const uintptr_t ADDR_INPUT_ROOT = EXE(0x00F0E804);

static const char* const kPadButtonNames[16] = {
    "Button1","Button2","Button3","Button4","PadDown","PadLeft","PadUp","PadRight",
    "Select","Start","ShoulderL1","ShoulderL2","ShoulderR1","ShoulderR2","StickL","StickR"
};

static bool g_padLogged = false;

// the device table, resolved as sub_528800 does
static uint32_t PadDeviceTable(uint32_t* countOut) {
    if (countOut) *countOut = 0;
    if (IsBadReadPtr(reinterpret_cast<void*>(ADDR_INPUT_ROOT), 4)) return 0;
    uint32_t root = *reinterpret_cast<uint32_t*>(ADDR_INPUT_ROOT);
    if (!root || IsBadReadPtr(reinterpret_cast<void*>(root), 8)) return 0;
    uint32_t mgr = *reinterpret_cast<uint32_t*>(root + 4);
    if (!mgr || IsBadReadPtr(reinterpret_cast<void*>(mgr), 0x2C)) return 0;
    uint32_t arr = *reinterpret_cast<uint32_t*>(mgr + 0x24);
    uint32_t cnt = (*reinterpret_cast<uint32_t*>(mgr + 0x28)) & 0x3FFF;
    if (!arr || cnt > 64 || IsBadReadPtr(reinterpret_cast<void*>(arr), 4 * cnt)) return 0;
    if (countOut) *countOut = cnt;
    return arr;
}

static uint32_t PadDevice(uint32_t idx) {
    uint32_t cnt = 0;
    uint32_t arr = PadDeviceTable(&cnt);
    if (!arr || idx >= cnt) return 0;
    uint32_t dev = *reinterpret_cast<uint32_t*>(arr + 4 * idx);
    if (!dev || IsBadReadPtr(reinterpret_cast<void*>(dev), 0x30)) return 0;
    return dev;
}

// any device: works for keyboard and pad alike
static bool PadAnyDown(int button) {
    if (button < 0 || button >= 16) return false;
    uint32_t cnt = 0;
    uint32_t arr = PadDeviceTable(&cnt);
    if (!arr) return false;
    for (uint32_t d = 0; d < cnt && d < 8; ++d) {
        uint32_t dev = PadDevice(d);
        if (dev && *reinterpret_cast<uint8_t*>(dev + 0x20 + button)) return true;
    }
    return false;
}

// Diagnostic: dump every device's buttons on change
static void PadProbeTick() {
    uint32_t cnt = 0;
    uint32_t arr = PadDeviceTable(&cnt);
    if (!arr) return;
    if (!g_padLogged) {
        g_padLogged = true;
        Log("[pad] engine input table found: root=%08x devices=%u "
            "(state bytes at device+0x20, previous at +0x10, Pad::PadButton index)",
            *reinterpret_cast<uint32_t*>(ADDR_INPUT_ROOT), cnt);
    }
    for (uint32_t d = 0; d < cnt && d < 8; ++d) {
        uint32_t dev = PadDevice(d);
        if (!dev) continue;
        static uint16_t lastMask[8] = {0};
        uint16_t mask = 0;
        for (int b = 0; b < 16; ++b)
            if (*reinterpret_cast<uint8_t*>(dev + 0x20 + b)) mask |= static_cast<uint16_t>(1u << b);
        if (mask == lastMask[d]) continue;
        lastMask[d] = mask;
        char buf[256]; buf[0] = 0;
        for (int b = 0; b < 16; ++b) {
            if (!(mask & (1u << b))) continue;
            if (buf[0]) strncat_s(buf, sizeof(buf), " ", _TRUNCATE);
            strncat_s(buf, sizeof(buf), kPadButtonNames[b], _TRUNCATE);
        }
        Log("[pad] device %u (%08x) buttons DOWN: %s   mask=%04x", d, dev,
            buf[0] ? buf : "(none)", mask);
    }
}

// range history for the closing gate: ~400 ms, sampled while no charge runs
static const float CHARGE_CLOSING_MIN = 0.05f;   // over the whole window, not per sample

// chargeclash.dll host side: load it, pass the callbacks, tick it. Everything else it reads from the
// exe directly (fixed base). Callbacks:
//   LogV           shared log file
//   GetDuellists   the Prince and the current enemy, tracked here
//   TakeJumpPress  edges from this DLL's 200 Hz pad sampler (PC's input leaf is not mapped)
//   CfgHas         shared config
static HMODULE            g_ccModule   = nullptr;
static ChargeClashTickFn  g_ccTick     = nullptr;
static bool               g_ccTried    = false;
