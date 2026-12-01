#ifndef GIR_HASH_H
#define GIR_HASH_H

#include <stdint.h>

#include "gir/gir_common.h"

typedef struct GirHashSeed GirHashSeed;
struct GirHashSeed {
    u64 k0;
    u64 k1;
};

#define GIR_HASH_SEED 0xcbf29ce484222325ull

static inline u64
gir_hash_u8(u64 hash, u8 value) {
    return (hash ^ value) * 0x100000001b3ull;
}

static inline u64
gir_hash_u16(u64 hash, u16 value) {
    return gir_hash_u8(gir_hash_u8(hash, (u8)value), (u8)(value >> 8));
}

static inline u64
gir_hash_u32(u64 hash, u32 value) {
    return gir_hash_u16(gir_hash_u16(hash, (u16)value), (u16)(value >> 16));
}

static inline u64
gir_hash_u64(u64 hash, u64 value) {
    return gir_hash_u32(gir_hash_u32(hash, (u32)value), (u32)(value >> 32));
}

static inline u64
gir_hash_bytes(u64 hash, const void *data, usize length) {
    for (usize i = 0; i < length; i++) {
        hash = gir_hash_u8(hash, ((const u8 *)data)[i]);
    }
    return hash;
}

static inline u64
gir_hash_key(const void *key) {
    return (u64)(uintptr_t)key;
}

static inline u64
gir_hash_pointer(u64 hash, const void *pointer) {
    return gir_hash_u64(hash, gir_hash_key(pointer));
}

#endif
