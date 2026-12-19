use gir_sys::*;

// a module records and compiles through the static library
#[test]
fn a_module_compiles() {
    unsafe {
        let module = gir_module_new();
        assert!(!module.is_null());
        let info = GirBufferInfo {
            size: 256,
            ..Default::default()
        };
        let buffer = gir_transient_buffer(module, &info);
        assert_ne!(buffer, GIR_INVALID_VALUE);
        gir_fill_buffer(module, buffer, 7, 0, GIR_WHOLE_SIZE);
        gir_with_domain(module, GIR_DOMAIN_TRANSFER);
        gir_keep(module, buffer);
        let program = gir_module_compile(module, core::ptr::null());
        assert!(!program.is_null());
        gir_program_free(program);
        gir_module_free(module);
    }
}
