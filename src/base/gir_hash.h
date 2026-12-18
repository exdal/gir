#ifndef GIR_HASH_H
#define GIR_HASH_H

#include "gir/gir_common.h"

#define GIR_HASH_SEED 0xcbf29ce484222325ull

// FNV-1a
static inline u64
gir_hash_bytes(u64 hash, const void *data, usize len) {
    const u8 *bytes = data;
    for (usize i = 0; i < len; i++) {
        hash = (hash ^ bytes[i]) * 0x100000001b3ull;
    }

    return hash;
}

static inline u64
gir_hash_u64(u64 hash, u64 value) {
    return gir_hash_bytes(hash, &value, sizeof(value));
}

static inline u64
gir_hash_str(const char *str) {
    u64 hash = GIR_HASH_SEED;
    for (; *str; str++) {
        hash = (hash ^ (u8)*str) * 0x100000001b3ull;
    }

    return hash;
}

// murmur3 finalizer, spreads keys that differ only in low bits
static inline u64
gir_hash_mix(u64 x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;

    return x;
}

#endif
