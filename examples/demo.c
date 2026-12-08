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

static int
check_control_flow(void) {
    enum { ENTRY = 10, THEN = 20, ELSE = 30, MERGE = 40 };
    GirModule *module = gir_module_new();
    const GirInstrId entry = gir_module_lower_label(module, ENTRY);
    const GirInstrId bool_ty = gir_module_lower_type(module, GIR_TYPE_BOOL);
    const GirInstrId condition = gir_module_lower_variable(module, 0, GIR_TYPE_BOOL, "condition");
    const GirInstrId selection = gir_module_lower_selection_merge(module, MERGE);
    const GirInstrId branch =
        gir_module_lower_branch_conditional(module, condition, MERGE, THEN, ELSE);

    const GirInstrId then_label = gir_module_lower_label(module, THEN);
    const GirInstrId ty = gir_module_lower_type(module, GIR_TYPE_U32);
    const GirInstrId zero = gir_module_lower_u32(module, 0);
    const GirInstrId one = gir_module_lower_u32(module, 1);
    const GirInstrId elements[] = {zero, one};
    const GirInstrId array = gir_module_lower_array(module, ty, 2, elements);
    const GirInstrId then_value = gir_module_lower_index(module, array, zero);
    gir_module_lower_noop(module);
    const GirInstrId then_exit = gir_module_lower_branch(module, MERGE);

    const GirInstrId else_label = gir_module_lower_label(module, ELSE);
    const GirInstrId else_value = gir_module_lower_index(module, array, one);
    const GirInstrId else_exit = gir_module_lower_branch(module, MERGE);

    const GirInstrId merge = gir_module_lower_label(module, MERGE);
    const GirPhiIncoming incoming[] = {{else_value, ELSE}, {then_value, THEN}};
    const GirInstrId phi = gir_module_emit_phi(module, 2, incoming);
    const GirInstrId ret = gir_module_lower_return(module);

    GirProgram *program = gir_module_compile(module, 1, &phi);
    int ok = check(program != GIR_NULLPTR, "compile control flow");
    if (program) {
        const GirInstrId expected[] = {
            ty,
            zero,
            one,
            array,
            bool_ty,
            condition,
            entry,
            selection,
            branch,
            then_label,
            then_value,
            then_exit,
            else_label,
            else_value,
            else_exit,
            merge,
            phi,
            ret,
        };
        u32 merge_index;
        ok &= check(
            program->instructions_len == sizeof expected / sizeof expected[0] &&
                memcmp(program->instructions, expected, sizeof expected) == 0,
            "lay out blocks in module order"
        );
        ok &= check(
            gir_program_label_index(program, MERGE, &merge_index) &&
                program->instructions[merge_index] == merge,
            "resolve a forward branch target"
        );
        gir_program_free(program);
    }
    gir_module_free(module);
    return ok;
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
    gir_module_lower_noop(module);
    const GirInstrId unused_type = gir_module_lower_type(module, GIR_TYPE_BOOL);

    const GirInstrId roots[] = {root, root};
    const GirInstrId expected[] = {ty, value, array, index, root, unused_type};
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

    ok &= check_control_flow();

    if (ok)
        printf("gir-demo: OK\n");
    return ok ? 0 : 1;
}
