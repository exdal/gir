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

#if defined(__SIZE_TYPE__)
#define GIR_SIZE_TYPE __SIZE_TYPE__
#elif defined(_WIN64)
#define GIR_SIZE_TYPE unsigned long long
#elif defined(__LP64__) || defined(_LP64)
#define GIR_SIZE_TYPE unsigned long
#else
#define GIR_SIZE_TYPE unsigned int
#endif

typedef signed char i8;
typedef signed short i16;
typedef signed int i32;
typedef signed long long i64;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef GIR_SIZE_TYPE usize;
typedef float f32;
typedef double f64;

#define GIR_MIN(a, b) ((a) < (b) ? (a) : (b))
#define GIR_MAX(a, b) ((a) > (b) ? (a) : (b))

#define GIR_KB(n) (((u64)(n)) << 10)
#define GIR_MB(n) (((u64)(n)) << 20)
#define GIR_GB(n) (((u64)(n)) << 30)

void gir_assert_fail(const char *condition, const char *file, i32 line);

#if defined(NDEBUG)
#define GIR_ASSERT(condition) ((void)0)
#else
#define GIR_ASSERT(condition)                                                                      \
    ((condition) ? (void)0 : gir_assert_fail(#condition, __FILE__, __LINE__))
#endif

// round v up to the next multiple of pow2 (pow2 must be a power of two)
#define GIR_ALIGN_UP(v, pow2) ((((v) + ((pow2) - 1)) & ~((pow2) - 1)))

#endif
