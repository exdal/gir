#include "gir/gir_ir.h"

GirUnderlying
gir_underlying_base(void) {
    return (GirUnderlying){
        .kind = GIR_UNDERLYING_BASE,
    };
}

GirUnderlying
gir_underlying_forwards(GirInstrId value) {
    return (GirUnderlying){
        .kind = GIR_UNDERLYING_FORWARDS,
        .forwards = value,
    };
}

GirUnderlying
gir_underlying_element(GirInstrId value) {
    return (GirUnderlying){
        .kind = GIR_UNDERLYING_ELEMENT,
        .element = value,
    };
}

GirUnderlying
gir_underlying_none(void) {
    return (GirUnderlying){
        .kind = GIR_UNDERLYING_NONE,
    };
}

GirUnderlying
gir_underlying(const GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_CONSTRUCT_BUFFER: {
        return gir_underlying_base();
    }
    case GIR_IR_COPY_BUFFER: {
        return gir_underlying_forwards(ir->copy_buffer.dst);
    }
    case GIR_IR_FILL_BUFFER: {
        return gir_underlying_forwards(ir->fill_buffer.buffer);
    }
    case GIR_IR_ARRAY:
        return ir->array.elements_len > 0 ? gir_underlying_element(ir->array.elements[0])
                                          : gir_underlying_none();
    case GIR_IR_INDEX: return gir_underlying_element(ir->index.array);
    case GIR_IR_EXPORT: return gir_underlying_forwards(ir->export.resource);
    case GIR_IR_PHI:
        return ir->phi.incoming_len > 0 ? gir_underlying_forwards(ir->phi.incoming[0].value)
                                        : gir_underlying_none();
    default:;
    }

    return gir_underlying_none();
}
