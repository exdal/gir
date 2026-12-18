#ifndef GIR_COMMON_H
#define GIR_COMMON_H

#if defined(__clang__)
#define GIR_COMPILER_CLANG 1
#elif defined(__GNUC__)
#define GIR_COMPILER_GCC 1
#elif defined(_MSC_VER)
#define GIR_COMPILER_MSVC 1
#endif

#if defined(_MSC_VER)
#define GIR_ABI_MSVC 1
#endif

#if defined(__cplusplus)
#define GIR_BOOL                           bool
#define GIR_NULLPTR                        nullptr
#define GIR_STATIC_ASSERT(condition, name) static_assert(condition, #name)
#define GIR_ALIGNOF(T)                     alignof(T)
#else
#define GIR_BOOL                           _Bool
#define GIR_NULLPTR                        0L
#define false                              0
#define true                               1
#define GIR_STATIC_ASSERT(condition, name) _Static_assert(condition, #name)
#define GIR_ALIGNOF(T)                     _Alignof(T)
#endif

#if defined(__cplusplus)
#define GIR_EXTERN_C_BEGIN extern "C" {
#define GIR_EXTERN_C_END   }
#else
#define GIR_EXTERN_C_BEGIN
#define GIR_EXTERN_C_END
#endif

#include <stddef.h>
#include <stdint.h>

// the fixed width types, so a C++ includer's own aliases of them name the same types
typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef size_t usize;
typedef float f32;
typedef double f64;

#define GIR_MIN(a, b) ((a) < (b) ? (a) : (b))
#define GIR_MAX(a, b) ((a) > (b) ? (a) : (b))

#define GIR_KB(n) (((u64)(n)) << 10)
#define GIR_MB(n) (((u64)(n)) << 20)
#define GIR_GB(n) (((u64)(n)) << 30)

GIR_EXTERN_C_BEGIN
void gir_assert_fail(const char *condition, const char *file, i32 line);
GIR_EXTERN_C_END

#if defined(NDEBUG)
#define GIR_ASSERT(condition) ((void)sizeof(!(condition)))
#else
#define GIR_ASSERT(condition)                                                                      \
    ((condition) ? (void)0 : gir_assert_fail(#condition, __FILE__, __LINE__))
#endif

// round v up to the next multiple of pow2 (pow2 must be a power of two)
#define GIR_ALIGN_UP(v, pow2) ((((v) + ((pow2) - 1)) & ~((pow2) - 1)))

#endif
