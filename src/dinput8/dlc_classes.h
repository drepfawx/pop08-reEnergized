// Plain data description of the 29 DLC classes to register. Kept separate from the exact
// binary ClassDescriptor/FieldDesc layout (see dllmain.cpp) so the generated data file stays
// simple and doesn't need to know about byte-level struct packing at all -- dllmain.cpp is
// solely responsible for laying these out to match what sub_50A2B0 actually expects.
#pragma once
#include <cstdint>

// Mirrors the PC exe's own 32-byte FieldDesc exactly (verified against the compiled tables for
// ContentPackage / ContentElement / WorldContentElement).
//   w4 = the field's byte offset inside the object, SHIFTED LEFT BY 2. This is load-bearing:
//        it is where the engine stores anything it deserializes into the field, and 0 is what
//        the real tables use to mean "not stored" (every non-serialized entry carries 0).
//        Emitting 0 for serialized fields -- which this generator did until 2026-08-26 -- left
//        the engine with nowhere to put deserialized values.
//   w5/w6 = per-field callbacks. Only array fields (kind 0x1e) use them; the PC exe fills those
//        with nullsub_1 rather than null.
struct FieldDesc {
    uint32_t fl;
    uint32_t nh;
    uint32_t fth;
    uint32_t tr;
    uint32_t w4, w5, w6, w7;
};

struct DlcClassInfo {
    const char* name;
    uint32_t ownHash;
    uint32_t parentHash;
    uint32_t objectSize;
    uint32_t flags;
    FieldDesc* fields;
    uint32_t fieldCount;
};

extern DlcClassInfo g_dlc_classes[];
extern const int g_dlc_class_count;
