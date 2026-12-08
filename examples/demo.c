#include "gir_arena.h"
#include "gir_module.h"

#include <stdio.h>
#include <string.h>

static int
check(int cond, const char *what) {
    if (!cond) {
        fprintf(stderr, "gir-demo: FAILED: %s\n", what);
    }
    return cond;
}

int
main(void) {
    Arena *arena = ARENA_ALLOC();
    int ok = 1;

    // zeroed push via helper macro
    {
        Temp t = temp_begin(arena);
        u32 *values = push_array(arena, u32, 1024);
        for (u32 i = 0; i < 1024; ++i)
            values[i] = i * 3;
        ok &= check(values[1023] == 1023 * 3, "push_array");
        ok &= check(arena_pos(arena) >= ARENA_HEADER_SIZE + 1024 * sizeof(u32), "arena_pos");
        temp_end(t);
    }

    // allocation crossing the initial commit boundary (31MB committed, 32MB reserved)
    {
        u64 size = GIR_MB(31) + GIR_KB(512);
        u8 *buf = arena_push(arena, size, 64, 1);
        buf[0] = 0x41;
        buf[size - 1] = 0x42;
        ok &= check(buf[0] == 0x41 && buf[size - 1] == 0x42, "commit boundary");
        arena_pop(arena, size);
        ok &= check(arena_pos(arena) == ARENA_HEADER_SIZE, "arena_pop");
    }

    // allocation large enough to force a chained block
    {
        u64 size = GIR_MB(40);
        u8 *buf = arena_push(arena, size, 64, 0);
        buf[0] = 0x43;
        buf[size - 1] = 0x44;
        ok &= check(buf[0] == 0x43 && buf[size - 1] == 0x44, "chained block");
        ok &= check(arena_pos(arena) >= GIR_MB(32) + size, "chained arena_pos");
    }

    // pop back to the header and release
    arena_clear(arena);
    ok &= check(arena_pos(arena) == ARENA_HEADER_SIZE, "arena_clear");
    arena_release(arena);

    GirModule *module = gir_module_new();
    const GirInstrId ty = gir_module_lower_type(module, GIR_TYPE_U32);
    const GirInstrId value = gir_module_lower_u32(module, 42);
    const GirInstrId elements[] = {value, value};
    const GirInstrId array = gir_module_lower_array(module, ty, 2, elements);
    const GirInstrId index = gir_module_lower_u32(module, 0);
    const GirInstrId root = gir_module_lower_index(module, array, index);
    const GirInstrId condition = gir_module_lower_variable(module, 0, GIR_TYPE_BOOL, "condition");
    gir_module_lower_branch_conditional(module, condition, 0, 1, 2);
    gir_module_lower_noop(module);
    const GirInstrId unused_type = gir_module_lower_type(module, GIR_TYPE_BOOL);

    const GirInstrId roots[] = {root, root};
    const GirInstrId expected[] = {ty, value, array, index, root, condition, unused_type};
    GirProgram *program = gir_module_compile(module, 2, roots);
    ok &= check(program != GIR_NULLPTR, "module compile");
    if (program) {
        ok &= check(
            program->instructions_len == sizeof expected / sizeof expected[0] &&
                memcmp(program->instructions, expected, sizeof expected) == 0,
            "module dependency order"
        );
        gir_program_free(program);
    }
    gir_module_free(module);

    if (ok)
        printf("gir-demo: OK\n");
    return ok ? 0 : 1;
}
