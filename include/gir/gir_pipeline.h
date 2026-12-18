#ifndef GIR_PIPELINE_H
#define GIR_PIPELINE_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_geom.h"
#include "gir/gir_types.h"

typedef u32 GirPipelineId;

#define GIR_INVALID_PIPELINE (~(GirPipelineId)0)

enum GirDescriptorType {
    GIR_DESCRIPTOR_TYPE_SAMPLER,
    GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
    GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
    GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    GIR_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
    GIR_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
    GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
    GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
    GIR_DESCRIPTOR_TYPE_INPUT_ATTACHMENT,
    GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE,
};
typedef enum GirDescriptorType GirDescriptorType;

enum GirDescriptorUsage {
    GIR_DESCRIPTOR_USAGE_NONE,
    GIR_DESCRIPTOR_USAGE_READ,
    GIR_DESCRIPTOR_USAGE_READ_WRITE,
    GIR_DESCRIPTOR_USAGE_SAMPLED,
    GIR_DESCRIPTOR_USAGE_UNIFORM,
    GIR_DESCRIPTOR_USAGE_ACCELERATION_STRUCTURE,
    GIR_DESCRIPTOR_USAGE_INPUT_ATTACHMENT,
};
typedef enum GirDescriptorUsage GirDescriptorUsage;

typedef struct GirDescriptorBinding GirDescriptorBinding;
struct GirDescriptorBinding {
    u32 set;
    u32 binding;
    GirDescriptorType type;
    u32 count;
    GIR_BOOL is_variable_count;
    GirShaderStage stages;
    GirDescriptorUsage usage;
    // derived from usage and stages when the pipeline is declared
    GirAccess access;
};

// What a module is compiled against: the reflected bindings of the pipelines it binds.
typedef struct GirPipelineBindings GirPipelineBindings;
struct GirPipelineBindings {
    const void *user;
    // Returns GIR_NULLPTR for an unknown pipeline.
    const GirDescriptorBinding *(*bindings)(const void *user, GirPipelineId pipeline, u32 *len);
    // Returns false when the pipeline has no bindless set.
    GIR_BOOL (*bindless_set)(const void *user, GirPipelineId pipeline, u32 *set);
};

typedef struct GirShaderInfo GirShaderInfo;
struct GirShaderInfo {
    // a single stage
    GirShaderStage stage;
    // in the form the driver takes, SPIR-V for Vulkan
    const void *code;
    usize code_size;
    // GIR_NULLPTR is "main"
    const char *entry_point;
};

typedef struct GirVertexBinding GirVertexBinding;
struct GirVertexBinding {
    u32 binding;
    u32 stride;
    GIR_BOOL is_per_instance;
};

typedef struct GirVertexAttribute GirVertexAttribute;
struct GirVertexAttribute {
    u32 location;
    u32 binding;
    GirFormat format;
    u32 offset;
};

// A descriptor set the user creates and fills, which the driver only binds: a
// VkDescriptorSetLayout and a VkDescriptorSet for Vulkan.
typedef struct GirExternalDescriptorSet GirExternalDescriptorSet;
struct GirExternalDescriptorSet {
    u64 layout;
    u64 handle;
};

// A shader field of a ray tracing shader group that names no shader.
#define GIR_SHADER_UNUSED (~(u32)0)

enum GirShaderGroupType {
    // general names one ray generation, miss or callable shader
    GIR_SHADER_GROUP_TYPE_GENERAL,
    // closest_hit and any_hit, either of which may be GIR_SHADER_UNUSED, for triangles
    GIR_SHADER_GROUP_TYPE_TRIANGLES_HIT,
    // intersection, with optional closest_hit and any_hit, for AABBs
    GIR_SHADER_GROUP_TYPE_PROCEDURAL_HIT,
};
typedef enum GirShaderGroupType GirShaderGroupType;

// A ray tracing shader group. The shader fields are indices into GirPipelineInfo.shaders, and the
// fields a type does not list are ignored.
typedef struct GirShaderGroup GirShaderGroup;
struct GirShaderGroup {
    GirShaderGroupType type;
    u32 general;
    u32 closest_hit;
    u32 any_hit;
    u32 intersection;
};

// What a driver makes a pipeline from. The stages decide its kind: compute, a ray tracing pipeline
// when they are ray tracing stages, or graphics otherwise. The rest of the graphics state comes
// from each pass that binds the pipeline.
typedef struct GirPipelineInfo GirPipelineInfo;
struct GirPipelineInfo {
    const char *name;
    u32 shaders_len;
    const GirShaderInfo *shaders;
    // The driver fills in access from usage and stages. Outside the bindless set a binding holds
    // one descriptor, as a module writes one per binding.
    u32 bindings_len;
    const GirDescriptorBinding *bindings;
    // bytes, seen by every stage of the pipeline
    u32 push_constant_size;
    u32 vertex_bindings_len;
    const GirVertexBinding *vertex_bindings;
    u32 vertex_attributes_len;
    const GirVertexAttribute *vertex_attributes;
    // The workgroup size of a compute shader. Component i is the value of specialization constant
    // local_size_spec_ids[i] instead when bit i of local_size_spec_mask is set and the pass
    // specializes it.
    u32 local_size[3];
    u32 local_size_spec_mask;
    u32 local_size_spec_ids[3];
    // Needs GIR_EXECUTION_MODEL_BINDLESS. The set's bindings are among bindings as well, and a
    // module may not write them.
    GIR_BOOL has_bindless_set;
    u32 bindless_set;
    GirExternalDescriptorSet bindless;
    // Ray tracing only. A trace starts at the one group whose shader is a ray generation shader.
    // Miss indices count the miss groups in the order given, hit group offsets (an instance's
    // offset plus a trace's record offset and stride) count the hit groups in order, and callable
    // indices count the callable groups in order.
    u32 groups_len;
    const GirShaderGroup *groups;
    // how deeply traces may nest, 0 means 1
    u32 max_recursion_depth;
};

enum GirIndexType {
    GIR_INDEX_TYPE_U32,
    GIR_INDEX_TYPE_U16,
    GIR_INDEX_TYPE_U8,
};
typedef enum GirIndexType GirIndexType;

enum GirPrimitiveTopology {
    GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
    GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN,
    GIR_PRIMITIVE_TOPOLOGY_LINE_LIST,
    GIR_PRIMITIVE_TOPOLOGY_LINE_STRIP,
    GIR_PRIMITIVE_TOPOLOGY_POINT_LIST,
    GIR_PRIMITIVE_TOPOLOGY_PATCH_LIST,
};
typedef enum GirPrimitiveTopology GirPrimitiveTopology;

enum GirPolygonMode {
    GIR_POLYGON_MODE_FILL,
    GIR_POLYGON_MODE_LINE,
    GIR_POLYGON_MODE_POINT,
};
typedef enum GirPolygonMode GirPolygonMode;

enum GirCullMode {
    GIR_CULL_MODE_NONE = 0,
    GIR_CULL_MODE_FRONT = 1 << 0,
    GIR_CULL_MODE_BACK = 1 << 1,
    GIR_CULL_MODE_FRONT_AND_BACK = GIR_CULL_MODE_FRONT | GIR_CULL_MODE_BACK,
};
typedef enum GirCullMode GirCullMode;

// The winding of a triangle as it lands in the framebuffer, whose y points down.
enum GirFrontFace {
    GIR_FRONT_FACE_COUNTER_CLOCKWISE,
    GIR_FRONT_FACE_CLOCKWISE,
};
typedef enum GirFrontFace GirFrontFace;

enum GirCompareOp {
    GIR_COMPARE_OP_ALWAYS,
    GIR_COMPARE_OP_NEVER,
    GIR_COMPARE_OP_LESS,
    GIR_COMPARE_OP_EQUAL,
    GIR_COMPARE_OP_LESS_OR_EQUAL,
    GIR_COMPARE_OP_GREATER,
    GIR_COMPARE_OP_NOT_EQUAL,
    GIR_COMPARE_OP_GREATER_OR_EQUAL,
};
typedef enum GirCompareOp GirCompareOp;

enum GirStencilOp {
    GIR_STENCIL_OP_KEEP,
    GIR_STENCIL_OP_ZERO,
    GIR_STENCIL_OP_REPLACE,
    GIR_STENCIL_OP_INCREMENT_AND_CLAMP,
    GIR_STENCIL_OP_DECREMENT_AND_CLAMP,
    GIR_STENCIL_OP_INVERT,
    GIR_STENCIL_OP_INCREMENT_AND_WRAP,
    GIR_STENCIL_OP_DECREMENT_AND_WRAP,
};
typedef enum GirStencilOp GirStencilOp;

enum GirBlendFactor {
    GIR_BLEND_FACTOR_ZERO,
    GIR_BLEND_FACTOR_ONE,
    GIR_BLEND_FACTOR_SRC_COLOR,
    GIR_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
    GIR_BLEND_FACTOR_DST_COLOR,
    GIR_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
    GIR_BLEND_FACTOR_SRC_ALPHA,
    GIR_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
    GIR_BLEND_FACTOR_DST_ALPHA,
    GIR_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
    GIR_BLEND_FACTOR_CONSTANT,
    GIR_BLEND_FACTOR_ONE_MINUS_CONSTANT,
    GIR_BLEND_FACTOR_SRC_ALPHA_SATURATED,
};
typedef enum GirBlendFactor GirBlendFactor;

enum GirBlendOp {
    GIR_BLEND_OP_ADD,
    GIR_BLEND_OP_SUBTRACT,
    GIR_BLEND_OP_REVERSE_SUBTRACT,
    GIR_BLEND_OP_MIN,
    GIR_BLEND_OP_MAX,
};
typedef enum GirBlendOp GirBlendOp;

enum GirColorComponent {
    GIR_COLOR_COMPONENT_NONE = 0,
    GIR_COLOR_COMPONENT_R = 1 << 0,
    GIR_COLOR_COMPONENT_G = 1 << 1,
    GIR_COLOR_COMPONENT_B = 1 << 2,
    GIR_COLOR_COMPONENT_A = 1 << 3,
    GIR_COLOR_COMPONENT_ALL = GIR_COLOR_COMPONENT_R | GIR_COLOR_COMPONENT_G |
        GIR_COLOR_COMPONENT_B | GIR_COLOR_COMPONENT_A,
};
typedef enum GirColorComponent GirColorComponent;

enum GirDynamicState {
    GIR_DYNAMIC_STATE_NONE = 0,
    GIR_DYNAMIC_STATE_VIEWPORT = 1 << 0,
    GIR_DYNAMIC_STATE_SCISSOR = 1 << 1,
    GIR_DYNAMIC_STATE_DEPTH_BIAS = 1 << 2,
};
typedef enum GirDynamicState GirDynamicState;

// Every driver uses Vulkan's orientation: the framebuffer's origin is its top-left corner and y
// points down, so clip space y of -1 is the top of the viewport. A driver whose API differs flips
// to match.
typedef struct GirViewport GirViewport;
struct GirViewport {
    GirRect2DSpec rect;
    f32 min_depth;
    f32 max_depth;
};

typedef struct GirResolvedViewport GirResolvedViewport;
struct GirResolvedViewport {
    f32 x;
    f32 y;
    f32 width;
    f32 height;
    f32 min_depth;
    f32 max_depth;
};

#define GIR_VIEWPORT_FRAMEBUFFER ((GirViewport){.max_depth = 1.0f})

typedef struct GirDepthState GirDepthState;
struct GirDepthState {
    GIR_BOOL is_test_enabled;
    GIR_BOOL is_write_enabled;
    GirCompareOp compare_op;
};

typedef struct GirStencilFaceState GirStencilFaceState;
struct GirStencilFaceState {
    GirStencilOp fail_op;
    GirStencilOp pass_op;
    GirStencilOp depth_fail_op;
    GirCompareOp compare_op;
    u32 compare_mask;
    u32 write_mask;
    u32 reference;
};

typedef struct GirStencilState GirStencilState;
struct GirStencilState {
    GIR_BOOL is_test_enabled;
    GirStencilFaceState front;
    GirStencilFaceState back;
};

typedef struct GirRasterizationState GirRasterizationState;
struct GirRasterizationState {
    GirPolygonMode polygon_mode;
    GirCullMode cull_mode;
    GirFrontFace front_face;
    // zero means 1
    f32 line_width;
    GIR_BOOL is_depth_clamp_enabled;
    GIR_BOOL is_rasterizer_discard_enabled;
    GIR_BOOL is_depth_bias_enabled;
    f32 depth_bias_constant;
    f32 depth_bias_clamp;
    f32 depth_bias_slope;
    GIR_BOOL is_conservative;
};

typedef struct GirColorBlendState GirColorBlendState;
struct GirColorBlendState {
    GIR_BOOL is_blend_enabled;
    GirBlendFactor src_color_factor;
    GirBlendFactor dst_color_factor;
    GirBlendOp color_op;
    GirBlendFactor src_alpha_factor;
    GirBlendFactor dst_alpha_factor;
    GirBlendOp alpha_op;
    GirColorComponent write_mask;
};

enum GirBlendPreset {
    GIR_BLEND_PRESET_OFF,
    GIR_BLEND_PRESET_ALPHA_BLEND,
    GIR_BLEND_PRESET_PREMULTIPLIED_ALPHA_BLEND,
    GIR_BLEND_PRESET_ADDITIVE,
};
typedef enum GirBlendPreset GirBlendPreset;

enum GirSpecValueKind {
    GIR_SPEC_VALUE_BOOL,
    GIR_SPEC_VALUE_U32,
    GIR_SPEC_VALUE_I32,
    GIR_SPEC_VALUE_F32,
    GIR_SPEC_VALUE_F64,
};
typedef enum GirSpecValueKind GirSpecValueKind;

typedef struct GirSpecValue GirSpecValue;
struct GirSpecValue {
    GirSpecValueKind kind;
    union {
        GIR_BOOL b;
        u32 u32;
        i32 i32;
        f32 f32;
        f64 f64;
    };
};

typedef struct GirSpecEntry GirSpecEntry;
struct GirSpecEntry {
    u32 id;
    GirSpecValue value;
};

// A draw or dispatch count that is either known now or held by a value when the program runs.
typedef struct GirCount GirCount;
struct GirCount {
    GirValueId value;
    u32 literal;
};

#define GIR_COLOR_BLEND_OFF                                                                        \
    ((GirColorBlendState){                                                                         \
        .src_color_factor = GIR_BLEND_FACTOR_ONE,                                                  \
        .src_alpha_factor = GIR_BLEND_FACTOR_ONE,                                                  \
        .write_mask = GIR_COLOR_COMPONENT_ALL,                                                     \
    })

#define GIR_COUNT(n)        ((GirCount){GIR_INVALID_VALUE, (n)})
#define GIR_COUNT_VALUE(id) ((GirCount){(id), 0})

#endif
