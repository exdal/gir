#include "drivers/webgpu/gir_wgsl.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// how far a chain of aliases is followed, past any real one and short of a cycle's forever
#define GIR_WGSL_ALIASES 32

typedef struct GirWgslTexture GirWgslTexture;
struct GirWgslTexture {
    const char *name;
    WGPUTextureViewDimension dimension;
    GIR_BOOL is_multisampled;
    GIR_BOOL is_storage;
    // the others name the type they sample
    GIR_BOOL is_depth;
};

static const GirWgslTexture gir_wgsl_textures[] = {
    {"texture_1d", WGPUTextureViewDimension_1D, false, false, false},
    {"texture_2d", WGPUTextureViewDimension_2D, false, false, false},
    {"texture_2d_array", WGPUTextureViewDimension_2DArray, false, false, false},
    {"texture_3d", WGPUTextureViewDimension_3D, false, false, false},
    {"texture_cube", WGPUTextureViewDimension_Cube, false, false, false},
    {"texture_cube_array", WGPUTextureViewDimension_CubeArray, false, false, false},
    {"texture_multisampled_2d", WGPUTextureViewDimension_2D, true, false, false},
    {"texture_storage_1d", WGPUTextureViewDimension_1D, false, true, false},
    {"texture_storage_2d", WGPUTextureViewDimension_2D, false, true, false},
    {"texture_storage_2d_array", WGPUTextureViewDimension_2DArray, false, true, false},
    {"texture_storage_3d", WGPUTextureViewDimension_3D, false, true, false},
    {"texture_depth_2d", WGPUTextureViewDimension_2D, false, false, true},
    {"texture_depth_2d_array", WGPUTextureViewDimension_2DArray, false, false, true},
    {"texture_depth_cube", WGPUTextureViewDimension_Cube, false, false, true},
    {"texture_depth_cube_array", WGPUTextureViewDimension_CubeArray, false, false, true},
    {"texture_depth_multisampled_2d", WGPUTextureViewDimension_2D, true, false, true},
};

typedef struct GirWgslTexel GirWgslTexel;
struct GirWgslTexel {
    const char *name;
    WGPUTextureFormat format;
};

static const GirWgslTexel gir_wgsl_texels[] = {
    {"r8unorm", WGPUTextureFormat_R8Unorm},
    {"r8snorm", WGPUTextureFormat_R8Snorm},
    {"r8uint", WGPUTextureFormat_R8Uint},
    {"r8sint", WGPUTextureFormat_R8Sint},
    {"r16unorm", WGPUTextureFormat_R16Unorm},
    {"r16snorm", WGPUTextureFormat_R16Snorm},
    {"r16uint", WGPUTextureFormat_R16Uint},
    {"r16sint", WGPUTextureFormat_R16Sint},
    {"r16float", WGPUTextureFormat_R16Float},
    {"rg8unorm", WGPUTextureFormat_RG8Unorm},
    {"rg8snorm", WGPUTextureFormat_RG8Snorm},
    {"rg8uint", WGPUTextureFormat_RG8Uint},
    {"rg8sint", WGPUTextureFormat_RG8Sint},
    {"r32uint", WGPUTextureFormat_R32Uint},
    {"r32sint", WGPUTextureFormat_R32Sint},
    {"r32float", WGPUTextureFormat_R32Float},
    {"rg16unorm", WGPUTextureFormat_RG16Unorm},
    {"rg16snorm", WGPUTextureFormat_RG16Snorm},
    {"rg16uint", WGPUTextureFormat_RG16Uint},
    {"rg16sint", WGPUTextureFormat_RG16Sint},
    {"rg16float", WGPUTextureFormat_RG16Float},
    {"rgba8unorm", WGPUTextureFormat_RGBA8Unorm},
    {"rgba8snorm", WGPUTextureFormat_RGBA8Snorm},
    {"rgba8uint", WGPUTextureFormat_RGBA8Uint},
    {"rgba8sint", WGPUTextureFormat_RGBA8Sint},
    {"bgra8unorm", WGPUTextureFormat_BGRA8Unorm},
    {"rgb10a2uint", WGPUTextureFormat_RGB10A2Uint},
    {"rgb10a2unorm", WGPUTextureFormat_RGB10A2Unorm},
    {"rg11b10ufloat", WGPUTextureFormat_RG11B10Ufloat},
    {"rg32uint", WGPUTextureFormat_RG32Uint},
    {"rg32sint", WGPUTextureFormat_RG32Sint},
    {"rg32float", WGPUTextureFormat_RG32Float},
    {"rgba16unorm", WGPUTextureFormat_RGBA16Unorm},
    {"rgba16snorm", WGPUTextureFormat_RGBA16Snorm},
    {"rgba16uint", WGPUTextureFormat_RGBA16Uint},
    {"rgba16sint", WGPUTextureFormat_RGBA16Sint},
    {"rgba16float", WGPUTextureFormat_RGBA16Float},
    {"rgba32uint", WGPUTextureFormat_RGBA32Uint},
    {"rgba32sint", WGPUTextureFormat_RGBA32Sint},
    {"rgba32float", WGPUTextureFormat_RGBA32Float},
};

// the texture builtins that read no filtered texel
static const char *const gir_wgsl_unfiltered[] = {
    "textureLoad",
    "textureDimensions",
    "textureNumLayers",
    "textureNumLevels",
    "textureNumSamples",
};

#define GIR_WGSL_LEN(array) ((u32)(sizeof(array) / sizeof((array)[0])))

static GIR_BOOL
gir_wgsl_is_digit(char c) {
    return c >= '0' && c <= '9';
}

// bytes past ASCII only occur in names, outside comments
static GIR_BOOL
gir_wgsl_is_name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (u8)c >= 0x80;
}

// the end of the blanks and comments at i, where block comments nest
static u32
gir_wgsl_skip_blanks(const char *code, u32 len, u32 i) {
    while (i < len) {
        const char c = code[i];
        const char next = i + 1 < len ? code[i + 1] : '\0';
        if (c == ' ' || (c >= '\t' && c <= '\r') || c == '\0') {
            i++;
        } else if (c == '/' && next == '/') {
            while (i < len && code[i] != '\n') {
                i++;
            }
        } else if (c == '/' && next == '*') {
            u32 depth = 1;
            i += 2;
            while (i < len && depth != 0) {
                const GIR_BOOL is_pair = i + 1 < len;
                if (is_pair && code[i] == '/' && code[i + 1] == '*') {
                    depth++;
                    i += 2;
                } else if (is_pair && code[i] == '*' && code[i + 1] == '/') {
                    depth--;
                    i += 2;
                } else {
                    i++;
                }
            }
        } else {
            break;
        }
    }

    return i;
}

// a sign belongs to the number after its exponent's letter, which in hexadecimal is p alone
static u32
gir_wgsl_number_end(const char *code, u32 len, u32 i) {
    const GIR_BOOL is_hex = i + 1 < len && code[i] == '0' && (code[i + 1] | 0x20) == 'x';
    while (i < len) {
        const char c = code[i];
        const char exponent = i > 0 ? (char)(code[i - 1] | 0x20) : '\0';
        const GIR_BOOL is_signed =
            (c == '+' || c == '-') && (exponent == 'p' || (exponent == 'e' && !is_hex));
        if (!gir_wgsl_is_digit(c) && !gir_wgsl_is_name_start(c) && c != '.' && !is_signed) {
            break;
        }

        i++;
    }

    return i;
}

static void
gir_wgsl_tokenize(Arena *arena, GirWgslModule *module) {
    const char *code = module->code;
    const u32 len = module->code_len;
    // token 0 is no token, so an index of 0 can mean none
    const GirWgslToken none = {.kind = GIR_WGSL_TOKEN_END};
    gir_array_push(arena, &module->tokens, none);
    for (u32 i = gir_wgsl_skip_blanks(code, len, 0); i < len;
         i = gir_wgsl_skip_blanks(code, len, i)) {
        GirWgslToken token = {.kind = GIR_WGSL_TOKEN_SYMBOL, .start = i};
        const GIR_BOOL is_fraction =
            code[i] == '.' && i + 1 < len && gir_wgsl_is_digit(code[i + 1]);
        if (gir_wgsl_is_name_start(code[i])) {
            token.kind = GIR_WGSL_TOKEN_NAME;
            while (i < len && (gir_wgsl_is_name_start(code[i]) || gir_wgsl_is_digit(code[i]))) {
                i++;
            }
        } else if (gir_wgsl_is_digit(code[i]) || is_fraction) {
            token.kind = GIR_WGSL_TOKEN_NUMBER;
            i = gir_wgsl_number_end(code, len, i);
        } else {
            i++;
        }

        token.len = i - token.start;
        gir_array_push(arena, &module->tokens, token);
    }

    const GirWgslToken end = {.kind = GIR_WGSL_TOKEN_END, .start = len};
    gir_array_push(arena, &module->tokens, end);
}

// past the last token is its end token
static const GirWgslToken *
gir_wgsl_token(const GirWgslModule *module, u32 index) {
    return &module->tokens.data[GIR_MIN(index, module->tokens.len - 1)];
}

static GIR_BOOL
gir_wgsl_is(const GirWgslModule *module, u32 index, const char *text) {
    const GirWgslToken *token = gir_wgsl_token(module, index);
    const usize len = strlen(text);

    return token->kind != GIR_WGSL_TOKEN_END && token->len == len &&
           memcmp(module->code + token->start, text, len) == 0;
}

static GIR_BOOL
gir_wgsl_is_same(const GirWgslModule *module, u32 a, u32 b) {
    const GirWgslToken *left = gir_wgsl_token(module, a);
    const GirWgslToken *right = gir_wgsl_token(module, b);

    return left->kind == GIR_WGSL_TOKEN_NAME && right->kind == GIR_WGSL_TOKEN_NAME &&
           left->len == right->len &&
           memcmp(module->code + left->start, module->code + right->start, left->len) == 0;
}

static GIR_BOOL
gir_wgsl_is_end(const GirWgslModule *module, u32 index) {
    return gir_wgsl_token(module, index)->kind == GIR_WGSL_TOKEN_END;
}

// one past the token that closes the bracket at i
static u32
gir_wgsl_skip_brackets(const GirWgslModule *module, u32 i, const char *open, const char *close) {
    u32 depth = 0;
    for (; !gir_wgsl_is_end(module, i); i++) {
        if (gir_wgsl_is(module, i, open)) {
            depth++;
        } else if (gir_wgsl_is(module, i, close)) {
            depth--;
            if (depth == 0) {
                return i + 1;
            }
        }
    }

    return i;
}

// one past the semicolon that ends the declaration at i, which has no body
static u32
gir_wgsl_skip_declaration(const GirWgslModule *module, u32 i) {
    while (!gir_wgsl_is_end(module, i) && !gir_wgsl_is(module, i, ";")) {
        i++;
    }

    return i + 1;
}

typedef struct GirWgslAttributes GirWgslAttributes;
struct GirWgslAttributes {
    GirShaderStage stage;
    GIR_BOOL is_position;
    GIR_BOOL has_group;
    GIR_BOOL has_binding;
    GIR_BOOL has_id;
    u32 group;
    u32 binding;
    u32 id;
};

// a decimal or hexadecimal literal alone in the parentheses at i
static GIR_BOOL
gir_wgsl_literal(GirWgslModule *module, u32 i, u32 *value) {
    const GirWgslToken *token = gir_wgsl_token(module, i + 1);
    const GIR_BOOL is_alone = gir_wgsl_is(module, i + 2, ")") ||
                              (gir_wgsl_is(module, i + 2, ",") && gir_wgsl_is(module, i + 3, ")"));
    if (token->kind != GIR_WGSL_TOKEN_NUMBER || !is_alone) {
        module->error = "@group, @binding and @id must be given as literals";

        return false;
    }

    const char *text = module->code + token->start;
    u32 len = token->len;
    if (text[len - 1] == 'u' || text[len - 1] == 'i') {
        len--;
    }

    const GIR_BOOL is_hex = len > 2 && text[0] == '0' && (text[1] | 0x20) == 'x';
    const u32 base = is_hex ? 16 : 10;
    u64 number = 0;
    for (u32 c = is_hex ? 2 : 0; c < len; c++) {
        const char lower = (char)(text[c] | 0x20);
        const u32 digit =
            gir_wgsl_is_digit(text[c]) ? (u32)(text[c] - '0') : (u32)(lower - 'a') + 10;
        number = number * base + digit;
        if (digit >= base || number > UINT32_MAX) {
            module->error = "an attribute's number is not a u32";

            return false;
        }
    }

    *value = (u32)number;

    return true;
}

// moves i past the attributes at it
static GIR_BOOL
gir_wgsl_parse_attributes(GirWgslModule *module, u32 *i, GirWgslAttributes *attributes) {
    *attributes = (GirWgslAttributes){0};
    while (gir_wgsl_is(module, *i, "@")) {
        const u32 name = *i + 1;
        const u32 argument = *i + 2;
        GIR_BOOL is_valid = true;
        if (gir_wgsl_is(module, name, "vertex")) {
            attributes->stage = GIR_SHADER_STAGE_VERTEX;
        } else if (gir_wgsl_is(module, name, "fragment")) {
            attributes->stage = GIR_SHADER_STAGE_FRAGMENT;
        } else if (gir_wgsl_is(module, name, "compute")) {
            attributes->stage = GIR_SHADER_STAGE_COMPUTE;
        } else if (gir_wgsl_is(module, name, "builtin")) {
            attributes->is_position |= gir_wgsl_is(module, argument + 1, "position");
        } else if (gir_wgsl_is(module, name, "group")) {
            attributes->has_group = true;
            is_valid = gir_wgsl_literal(module, argument, &attributes->group);
        } else if (gir_wgsl_is(module, name, "binding")) {
            attributes->has_binding = true;
            is_valid = gir_wgsl_literal(module, argument, &attributes->binding);
        } else if (gir_wgsl_is(module, name, "id")) {
            attributes->has_id = true;
            is_valid = gir_wgsl_literal(module, argument, &attributes->id);
        }

        if (!is_valid) {
            return false;
        }

        *i = gir_wgsl_is(module, argument, "(") ? gir_wgsl_skip_brackets(module, argument, "(", ")")
                                                : argument;
    }

    return true;
}

// a variable of the module scope, resolved once every alias is known
typedef struct GirWgslVariable GirWgslVariable;
struct GirWgslVariable {
    GirWgslAttributes attributes;
    // tokens, 0 for an address space, access or type it does not name
    u32 name;
    u32 space;
    u32 access;
    u32 type;
};

typedef GIR_ARRAY(GirWgslVariable) GirWgslVariableArray;

// i is at var
static u32
gir_wgsl_parse_variable(
    Arena *arena, GirWgslModule *module, u32 i, const GirWgslAttributes *attributes,
    GirWgslVariableArray *variables
) {
    GirWgslVariable variable = {.attributes = *attributes};
    u32 next = i + 1;
    if (gir_wgsl_is(module, next, "<")) {
        variable.space = next + 1;
        variable.access = gir_wgsl_is(module, next + 2, ",") ? next + 3 : 0;
        next = gir_wgsl_skip_brackets(module, next, "<", ">");
        if (gir_wgsl_is(module, variable.space, "immediate") ||
            gir_wgsl_is(module, variable.space, "push_constant")) {
            gir_array_push(arena, &module->immediates, i);
        }
    }

    variable.name = next;
    variable.type = gir_wgsl_is(module, next + 1, ":") ? next + 2 : 0;
    if (attributes->has_group && attributes->has_binding) {
        gir_array_push(arena, variables, variable);
    }

    return gir_wgsl_skip_declaration(module, next);
}

// i is at fn
static GIR_BOOL
gir_wgsl_parse_function(Arena *arena, GirWgslModule *module, u32 *i, GirShaderStage stage) {
    GirWgslFunction function = {.stage = stage, .name = *i + 1};
    u32 next = gir_wgsl_skip_brackets(module, function.name + 1, "(", ")");
    if (gir_wgsl_is(module, next, "-") && gir_wgsl_is(module, next + 1, ">")) {
        next += 2;
        GirWgslAttributes attributes;
        if (!gir_wgsl_parse_attributes(module, &next, &attributes)) {
            return false;
        }

        function.is_position = attributes.is_position;
        function.result = next;
    }

    while (!gir_wgsl_is_end(module, next) && !gir_wgsl_is(module, next, "{")) {
        next++;
    }

    function.result_end = next;
    function.body = next;
    *i = gir_wgsl_skip_brackets(module, next, "{", "}");
    function.body_end = *i;
    gir_array_push(arena, &module->functions, function);

    return true;
}

// i is at struct
static GIR_BOOL
gir_wgsl_parse_struct(Arena *arena, GirWgslModule *module, u32 *i) {
    GirWgslType type = {.name = *i + 1};
    const u32 body = *i + 2;
    const u32 end = gir_wgsl_skip_brackets(module, body, "{", "}");
    for (u32 next = body + 1; next + 1 < end;) {
        GirWgslAttributes attributes;
        if (!gir_wgsl_parse_attributes(module, &next, &attributes)) {
            return false;
        }

        if (attributes.is_position) {
            type.position = next;
        }

        // the comma after the member, past any in its type
        u32 depth = 0;
        for (; next + 1 < end; next++) {
            if (gir_wgsl_is(module, next, "<") || gir_wgsl_is(module, next, "(")) {
                depth++;
            } else if (gir_wgsl_is(module, next, ">") || gir_wgsl_is(module, next, ")")) {
                depth--;
            } else if (depth == 0 && gir_wgsl_is(module, next, ",")) {
                next++;
                break;
            }
        }
    }

    gir_array_push(arena, &module->types, type);
    *i = end;

    return true;
}

static void
gir_wgsl_parse_requires(GirWgslModule *module, u32 i) {
    const u32 end = gir_wgsl_skip_declaration(module, i);
    for (; i < end; i++) {
        if (gir_wgsl_is(module, i, "immediate_address_space")) {
            module->immediate_feature = i;
        }
    }
}

static GIR_BOOL
gir_wgsl_parse_declaration(
    Arena *arena, GirWgslModule *module, u32 *i, GirWgslVariableArray *variables
) {
    GirWgslAttributes attributes;
    if (!gir_wgsl_parse_attributes(module, i, &attributes)) {
        return false;
    }

    if (gir_wgsl_is(module, *i, "fn")) {
        return gir_wgsl_parse_function(arena, module, i, attributes.stage);
    }

    if (gir_wgsl_is(module, *i, "struct")) {
        return gir_wgsl_parse_struct(arena, module, i);
    }

    if (gir_wgsl_is(module, *i, "var")) {
        *i = gir_wgsl_parse_variable(arena, module, *i, &attributes, variables);

        return true;
    }

    if (gir_wgsl_is(module, *i, "alias")) {
        const GirWgslType type = {.name = *i + 1, .target = *i + 3};
        gir_array_push(arena, &module->types, type);
    } else if (gir_wgsl_is(module, *i, "override") && attributes.has_id) {
        gir_array_push(arena, &module->override_ids, attributes.id);
    } else if (gir_wgsl_is(module, *i, "requires")) {
        gir_wgsl_parse_requires(module, *i);
    }

    *i = gir_wgsl_skip_declaration(module, *i);

    return true;
}

static const GirWgslType *
gir_wgsl_find_type(const GirWgslModule *module, u32 token) {
    for (u32 i = 0; i < module->types.len; i++) {
        if (gir_wgsl_is_same(module, module->types.data[i].name, token)) {
            return &module->types.data[i];
        }
    }

    return GIR_NULLPTR;
}

// the first token of the type at token, past any aliases
static u32
gir_wgsl_resolve(const GirWgslModule *module, u32 token) {
    for (u32 i = 0; i < GIR_WGSL_ALIASES; i++) {
        const GirWgslType *type = gir_wgsl_find_type(module, token);
        if (!type || type->target == 0) {
            break;
        }

        token = type->target;
    }

    return token;
}

// whether every use of the variable is the first argument of a builtin that filters nothing
// a texture handed to one of the module's functions counts as filtered, as that may filter it
static GIR_BOOL
gir_wgsl_is_unfiltered(const GirWgslModule *module, u32 name) {
    for (u32 f = 0; f < module->functions.len; f++) {
        const GirWgslFunction *function = &module->functions.data[f];
        for (u32 i = function->body; i < function->body_end; i++) {
            if (!gir_wgsl_is_same(module, i, name) || gir_wgsl_is(module, i - 1, ".")) {
                continue;
            }

            u32 call = i - 1;
            while (gir_wgsl_is(module, call, "(")) {
                call--;
            }

            GIR_BOOL is_unfiltered = false;
            for (u32 b = 0; b < GIR_WGSL_LEN(gir_wgsl_unfiltered); b++) {
                is_unfiltered |= gir_wgsl_is(module, call, gir_wgsl_unfiltered[b]);
            }

            if (!is_unfiltered) {
                return false;
            }
        }
    }

    return true;
}

static WGPUTextureSampleType
gir_wgsl_sample_type(
    const GirWgslModule *module, const GirWgslTexture *texture, u32 type, u32 name
) {
    if (texture->is_depth) {
        return WGPUTextureSampleType_Depth;
    }

    const u32 sampled = gir_wgsl_resolve(module, type + 2);
    if (gir_wgsl_is(module, sampled, "u32")) {
        return WGPUTextureSampleType_Uint;
    }

    if (gir_wgsl_is(module, sampled, "i32")) {
        return WGPUTextureSampleType_Sint;
    }

    return texture->is_multisampled || gir_wgsl_is_unfiltered(module, name)
               ? WGPUTextureSampleType_UnfilterableFloat
               : WGPUTextureSampleType_Float;
}

static WGPUTextureFormat
gir_wgsl_texel_format(const GirWgslModule *module, u32 token) {
    for (u32 i = 0; i < GIR_WGSL_LEN(gir_wgsl_texels); i++) {
        if (gir_wgsl_is(module, token, gir_wgsl_texels[i].name)) {
            return gir_wgsl_texels[i].format;
        }
    }

    return WGPUTextureFormat_Undefined;
}

static WGPUStorageTextureAccess
gir_wgsl_texture_access(const GirWgslModule *module, u32 token) {
    if (gir_wgsl_is(module, token, "read")) {
        return WGPUStorageTextureAccess_ReadOnly;
    }

    return gir_wgsl_is(module, token, "read_write") ? WGPUStorageTextureAccess_ReadWrite
                                                    : WGPUStorageTextureAccess_WriteOnly;
}

// an entry with nothing set for a type the driver does not know
static WGPUBindGroupLayoutEntry
gir_wgsl_layout_entry(const GirWgslModule *module, const GirWgslVariable *variable) {
    WGPUBindGroupLayoutEntry entry = {.binding = variable->attributes.binding};
    if (variable->space != 0) {
        if (gir_wgsl_is(module, variable->space, "uniform")) {
            entry.buffer.type = WGPUBufferBindingType_Uniform;
        } else if (gir_wgsl_is(module, variable->space, "storage")) {
            const GIR_BOOL is_written =
                variable->access != 0 && gir_wgsl_is(module, variable->access, "read_write");
            entry.buffer.type =
                is_written ? WGPUBufferBindingType_Storage : WGPUBufferBindingType_ReadOnlyStorage;
        }

        return entry;
    }

    const u32 type = gir_wgsl_resolve(module, variable->type);
    if (gir_wgsl_is(module, type, "sampler")) {
        entry.sampler.type = WGPUSamplerBindingType_Filtering;
    } else if (gir_wgsl_is(module, type, "sampler_comparison")) {
        entry.sampler.type = WGPUSamplerBindingType_Comparison;
    }

    for (u32 i = 0; i < GIR_WGSL_LEN(gir_wgsl_textures); i++) {
        const GirWgslTexture *texture = &gir_wgsl_textures[i];
        if (!gir_wgsl_is(module, type, texture->name)) {
            continue;
        }

        if (texture->is_storage) {
            entry.storageTexture = (WGPUStorageTextureBindingLayout){
                .access = gir_wgsl_texture_access(module, type + 4),
                .format = gir_wgsl_texel_format(module, type + 2),
                .viewDimension = texture->dimension,
            };
        } else {
            entry.texture = (WGPUTextureBindingLayout){
                .sampleType = gir_wgsl_sample_type(module, texture, type, variable->name),
                .viewDimension = texture->dimension,
                .multisampled = texture->is_multisampled,
            };
        }
    }

    return entry;
}

GIR_BOOL
gir_wgsl_parse(Arena *arena, const char *code, usize code_len, GirWgslModule *module) {
    *module = (GirWgslModule){.code = code, .code_len = (u32)code_len};
    if (code_len >= UINT32_MAX) {
        module->error = "the code is longer than 4 GiB";

        return false;
    }

    gir_wgsl_tokenize(arena, module);
    GirWgslVariableArray variables = {0};
    for (u32 i = 1; !gir_wgsl_is_end(module, i);) {
        if (!gir_wgsl_parse_declaration(arena, module, &i, &variables)) {
            return false;
        }
    }

    for (u32 i = 0; i < variables.len; i++) {
        const GirWgslVariable *variable = &variables.data[i];
        const GirWgslBinding binding = {
            .entry = gir_wgsl_layout_entry(module, variable),
            .group = variable->attributes.group,
        };
        gir_array_push(arena, &module->bindings, binding);
    }

    return true;
}

const GirWgslBinding *
gir_wgsl_find_binding(const GirWgslModule *module, u32 group, u32 binding) {
    for (u32 i = 0; i < module->bindings.len; i++) {
        const GirWgslBinding *found = &module->bindings.data[i];
        if (found->group == group && found->entry.binding == binding) {
            return found;
        }
    }

    return GIR_NULLPTR;
}

const GirWgslFunction *
gir_wgsl_find_entry(const GirWgslModule *module, GirShaderStage stage, const char *name) {
    for (u32 i = 0; i < module->functions.len; i++) {
        const GirWgslFunction *function = &module->functions.data[i];
        if (function->stage == stage && gir_wgsl_is(module, function->name, name)) {
            return function;
        }
    }

    return GIR_NULLPTR;
}

// text put in place of the code from start to end
typedef struct GirWgslEdit GirWgslEdit;
struct GirWgslEdit {
    u32 start;
    u32 end;
    const char *text;
};

typedef GIR_ARRAY(GirWgslEdit) GirWgslEditArray;

// kept in the order of the code
static void
gir_wgsl_put_edit(Arena *arena, GirWgslEditArray *edits, u32 start, u32 end, const char *text) {
    const GirWgslEdit edit = {.start = start, .end = end, .text = text};
    gir_array_push(arena, edits, edit);
    for (u32 i = edits->len - 1; i > 0 && edits->data[i - 1].start > start; i--) {
        edits->data[i] = edits->data[i - 1];
        edits->data[i - 1] = edit;
    }
}

static u32
gir_wgsl_token_end(const GirWgslModule *module, u32 index) {
    const GirWgslToken *token = gir_wgsl_token(module, index);

    return token->start + token->len;
}

static void
gir_wgsl_replace_tokens(
    Arena *arena, const GirWgslModule *module, GirWgslEditArray *edits, u32 first, u32 last,
    const char *text
) {
    gir_wgsl_put_edit(
        arena,
        edits,
        gir_wgsl_token(module, first)->start,
        gir_wgsl_token_end(module, last),
        text
    );
}

static const char *
gir_wgsl_format(Arena *arena, const char *format, ...) {
    va_list args;
    va_start(args, format);
    va_list counted;
    va_copy(counted, args);
    const int size = vsnprintf(GIR_NULLPTR, 0, format, counted);
    va_end(counted);
    char *text = push_array(arena, char, (usize)size + 1);
    vsnprintf(text, (usize)size + 1, format, args);
    va_end(args);

    return text;
}

// the implementation may not know the feature, which nothing needs once the variables are gone
static void
gir_wgsl_edit_immediates(
    Arena *arena, const GirWgslModule *module, u32 push_group, GirWgslEditArray *edits
) {
    const u32 feature = module->immediate_feature;
    if (feature != 0) {
        u32 first = feature;
        u32 last = feature;
        if (gir_wgsl_is(module, feature + 1, ",")) {
            last = feature + 1;
        } else if (gir_wgsl_is(module, feature - 1, ",")) {
            first = feature - 1;
        }

        // the directive's only feature takes the directive with it
        if (gir_wgsl_is(module, first - 1, "requires") && gir_wgsl_is(module, last + 1, ";")) {
            first--;
            last++;
        }

        gir_wgsl_replace_tokens(arena, module, edits, first, last, "");
    }

    // a storage buffer has the layout rules of immediates, where a uniform one has stricter ones
    const char *variable =
        gir_wgsl_format(arena, "@group(%u) @binding(0) var<storage, read>", push_group);
    for (u32 i = 0; i < module->immediates.len; i++) {
        const u32 var = module->immediates.data[i];
        const u32 end = gir_wgsl_skip_brackets(module, var + 1, "<", ">");
        gir_wgsl_replace_tokens(arena, module, edits, var, end - 1, variable);
    }
}

// wraps what every return of the entry gives, and appends what wraps it
static GIR_BOOL
gir_wgsl_edit_position(
    Arena *arena, const GirWgslModule *module, const GirWgslFunction *entry, GirWgslEditArray *edits
) {
    u32 position = 0;
    if (!entry->is_position) {
        const GirWgslType *type =
            entry->result != 0 ? gir_wgsl_find_type(module, gir_wgsl_resolve(module, entry->result))
                               : GIR_NULLPTR;
        position = type ? type->position : 0;
        if (position == 0) {
            return false;
        }
    }

    for (u32 i = entry->body; i < entry->body_end; i++) {
        if (gir_wgsl_is(module, i, "return")) {
            const u32 end = gir_wgsl_skip_declaration(module, i) - 1;
            const u32 start = gir_wgsl_token_end(module, i);
            gir_wgsl_put_edit(arena, edits, start, start, " gir_scale_y(");
            gir_wgsl_put_edit(
                arena,
                edits,
                gir_wgsl_token(module, end)->start,
                gir_wgsl_token(module, end)->start,
                ")"
            );
        }
    }

    const u32 type_start = gir_wgsl_token(module, entry->result)->start;
    const int type_len = (int)(gir_wgsl_token_end(module, entry->result_end - 1) - type_start);
    const char *type = module->code + type_start;
    const GirWgslToken *member = gir_wgsl_token(module, position);
    const char *text = gir_wgsl_format(
        arena,
        "\n"
        "override " GIR_WGSL_Y_SCALE ": f32 = -1.0;\n"
        "fn gir_scale_y(value: %.*s) -> %.*s {\n"
        "    var scaled = value;\n"
        "    scaled%s%.*s.y *= " GIR_WGSL_Y_SCALE ";\n"
        "    return scaled;\n"
        "}\n",
        type_len,
        type,
        type_len,
        type,
        position != 0 ? "." : "",
        (int)member->len,
        module->code + member->start
    );
    gir_wgsl_put_edit(arena, edits, module->code_len, module->code_len, text);

    return true;
}

const char *
gir_wgsl_rewrite(
    Arena *arena, const GirWgslModule *module, const GirWgslFunction *entry, u32 push_group,
    usize *len
) {
    GirWgslEditArray edits = {0};
    gir_wgsl_edit_immediates(arena, module, push_group, &edits);
    if (entry->stage == GIR_SHADER_STAGE_VERTEX &&
        !gir_wgsl_edit_position(arena, module, entry, &edits)) {
        return GIR_NULLPTR;
    }

    usize size = module->code_len;
    for (u32 i = 0; i < edits.len; i++) {
        size += strlen(edits.data[i].text);
    }

    char *out = push_array_no_zero(arena, char, size + 1);
    usize out_len = 0;
    u32 at = 0;
    for (u32 i = 0; i < edits.len; i++) {
        const GirWgslEdit *edit = &edits.data[i];
        const usize text_len = strlen(edit->text);
        memcpy(out + out_len, module->code + at, edit->start - at);
        out_len += edit->start - at;
        memcpy(out + out_len, edit->text, text_len);
        out_len += text_len;
        at = edit->end;
    }

    memcpy(out + out_len, module->code + at, module->code_len - at);
    out_len += module->code_len - at;
    out[out_len] = '\0';
    *len = out_len;

    return out;
}
