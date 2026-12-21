#ifndef GIR_TYPES_H
#define GIR_TYPES_H

#include "gir/gir_common.h"
#include "gir/gir_geom.h"

GIR_EXTERN_C_BEGIN

// ids and opaque handles

typedef u32 GirValueId;

#define GIR_INVALID_VALUE (~(GirValueId)0)

typedef struct GirModule GirModule;
typedef struct GirProgram GirProgram;

typedef struct GirRecorder GirRecorder;

typedef void (*GirCallbackFn)(void *user, GirRecorder *recorder);

typedef u64 GirCommandList;

// results and sync

enum GirResult {
    GIR_SUCCESS,
    GIR_ERROR_OUT_OF_MEMORY,
    GIR_ERROR_DEVICE_LOST,
    GIR_ERROR_INVALID_PROGRAM,
    GIR_ERROR_UNSUPPORTED,
    GIR_ERROR_DRIVER,
    GIR_ERROR_INVALID_PIPELINE,
    GIR_ERROR_OUT_OF_DATE,
    GIR_SUBOPTIMAL,
    // the sync point was not reached within the timeout
    GIR_TIMEOUT,
};
typedef enum GirResult GirResult;

#define GIR_WAIT_FOREVER UINT64_MAX

// a position on one of the driver's queues, reached once the queue's work up to it is done
// points on one queue are ordered by value, points on different queues are not
typedef struct GirSyncPoint GirSyncPoint;
struct GirSyncPoint {
    // the driver's index, several domains may share a queue
    u32 queue;
    // 0 names nothing and is always reached
    u64 value;
};

// enums

enum GirShaderStage {
    GIR_SHADER_STAGE_NONE = 0,
    GIR_SHADER_STAGE_VERTEX = 1 << 0,
    GIR_SHADER_STAGE_TESSELLATION_CONTROL = 1 << 1,
    GIR_SHADER_STAGE_TESSELLATION_EVALUATION = 1 << 2,
    GIR_SHADER_STAGE_GEOMETRY = 1 << 3,
    GIR_SHADER_STAGE_FRAGMENT = 1 << 4,
    GIR_SHADER_STAGE_COMPUTE = 1 << 5,
    GIR_SHADER_STAGE_TASK = 1 << 6,
    GIR_SHADER_STAGE_MESH = 1 << 7,
    GIR_SHADER_STAGE_RAY_GENERATION = 1 << 8,
    GIR_SHADER_STAGE_ANY_HIT = 1 << 9,
    GIR_SHADER_STAGE_CLOSEST_HIT = 1 << 10,
    GIR_SHADER_STAGE_MISS = 1 << 11,
    GIR_SHADER_STAGE_INTERSECTION = 1 << 12,
    GIR_SHADER_STAGE_CALLABLE = 1 << 13,
};
typedef enum GirShaderStage GirShaderStage;

enum GirFormat {
    GIR_FORMAT_UNDEFINED,

    GIR_FORMAT_R8_UNORM,
    GIR_FORMAT_R8_SNORM,
    GIR_FORMAT_R8_UINT,
    GIR_FORMAT_R8_SINT,
    GIR_FORMAT_RG8_UNORM,
    GIR_FORMAT_RG8_SNORM,
    GIR_FORMAT_RG8_UINT,
    GIR_FORMAT_RG8_SINT,
    GIR_FORMAT_RGBA8_UNORM,
    GIR_FORMAT_RGBA8_SRGB,
    GIR_FORMAT_RGBA8_SNORM,
    GIR_FORMAT_RGBA8_UINT,
    GIR_FORMAT_RGBA8_SINT,
    GIR_FORMAT_BGRA8_UNORM,
    GIR_FORMAT_BGRA8_SRGB,

    GIR_FORMAT_RGB10A2_UNORM,
    GIR_FORMAT_RGB10A2_UINT,
    GIR_FORMAT_RG11B10_UFLOAT,
    GIR_FORMAT_RGB9E5_UFLOAT,

    GIR_FORMAT_R16_UNORM,
    GIR_FORMAT_R16_SNORM,
    GIR_FORMAT_R16_UINT,
    GIR_FORMAT_R16_SINT,
    GIR_FORMAT_R16_FLOAT,
    GIR_FORMAT_RG16_UNORM,
    GIR_FORMAT_RG16_SNORM,
    GIR_FORMAT_RG16_UINT,
    GIR_FORMAT_RG16_SINT,
    GIR_FORMAT_RG16_FLOAT,
    GIR_FORMAT_RGBA16_UNORM,
    GIR_FORMAT_RGBA16_SNORM,
    GIR_FORMAT_RGBA16_UINT,
    GIR_FORMAT_RGBA16_SINT,
    GIR_FORMAT_RGBA16_FLOAT,

    GIR_FORMAT_R32_UINT,
    GIR_FORMAT_R32_SINT,
    GIR_FORMAT_R32_FLOAT,
    GIR_FORMAT_RG32_UINT,
    GIR_FORMAT_RG32_SINT,
    GIR_FORMAT_RG32_FLOAT,
    GIR_FORMAT_RGB32_UINT,
    GIR_FORMAT_RGB32_SINT,
    GIR_FORMAT_RGB32_FLOAT,
    GIR_FORMAT_RGBA32_UINT,
    GIR_FORMAT_RGBA32_SINT,
    GIR_FORMAT_RGBA32_FLOAT,

    GIR_FORMAT_D16_UNORM,
    // at least 24 bits of depth, the driver picks the closest supported format
    GIR_FORMAT_D24_PLUS,
    GIR_FORMAT_D24_PLUS_S8_UINT,
    GIR_FORMAT_D32_FLOAT,
    GIR_FORMAT_D32_FLOAT_S8_UINT,
    GIR_FORMAT_S8_UINT,

    GIR_FORMAT_BC1_RGBA_UNORM,
    GIR_FORMAT_BC1_RGBA_SRGB,
    GIR_FORMAT_BC2_RGBA_UNORM,
    GIR_FORMAT_BC2_RGBA_SRGB,
    GIR_FORMAT_BC3_RGBA_UNORM,
    GIR_FORMAT_BC3_RGBA_SRGB,
    GIR_FORMAT_BC4_R_UNORM,
    GIR_FORMAT_BC4_R_SNORM,
    GIR_FORMAT_BC5_RG_UNORM,
    GIR_FORMAT_BC5_RG_SNORM,
    GIR_FORMAT_BC6H_RGB_UFLOAT,
    GIR_FORMAT_BC6H_RGB_FLOAT,
    GIR_FORMAT_BC7_RGBA_UNORM,
    GIR_FORMAT_BC7_RGBA_SRGB,

    GIR_FORMAT_ETC2_RGB8_UNORM,
    GIR_FORMAT_ETC2_RGB8_SRGB,
    GIR_FORMAT_ETC2_RGB8A1_UNORM,
    GIR_FORMAT_ETC2_RGB8A1_SRGB,
    GIR_FORMAT_ETC2_RGBA8_UNORM,
    GIR_FORMAT_ETC2_RGBA8_SRGB,
    GIR_FORMAT_EAC_R11_UNORM,
    GIR_FORMAT_EAC_R11_SNORM,
    GIR_FORMAT_EAC_RG11_UNORM,
    GIR_FORMAT_EAC_RG11_SNORM,

    GIR_FORMAT_ASTC_4X4_UNORM,
    GIR_FORMAT_ASTC_4X4_SRGB,
    GIR_FORMAT_ASTC_5X4_UNORM,
    GIR_FORMAT_ASTC_5X4_SRGB,
    GIR_FORMAT_ASTC_5X5_UNORM,
    GIR_FORMAT_ASTC_5X5_SRGB,
    GIR_FORMAT_ASTC_6X5_UNORM,
    GIR_FORMAT_ASTC_6X5_SRGB,
    GIR_FORMAT_ASTC_6X6_UNORM,
    GIR_FORMAT_ASTC_6X6_SRGB,
    GIR_FORMAT_ASTC_8X5_UNORM,
    GIR_FORMAT_ASTC_8X5_SRGB,
    GIR_FORMAT_ASTC_8X6_UNORM,
    GIR_FORMAT_ASTC_8X6_SRGB,
    GIR_FORMAT_ASTC_8X8_UNORM,
    GIR_FORMAT_ASTC_8X8_SRGB,
    GIR_FORMAT_ASTC_10X5_UNORM,
    GIR_FORMAT_ASTC_10X5_SRGB,
    GIR_FORMAT_ASTC_10X6_UNORM,
    GIR_FORMAT_ASTC_10X6_SRGB,
    GIR_FORMAT_ASTC_10X8_UNORM,
    GIR_FORMAT_ASTC_10X8_SRGB,
    GIR_FORMAT_ASTC_10X10_UNORM,
    GIR_FORMAT_ASTC_10X10_SRGB,
    GIR_FORMAT_ASTC_12X10_UNORM,
    GIR_FORMAT_ASTC_12X10_SRGB,
    GIR_FORMAT_ASTC_12X12_UNORM,
    GIR_FORMAT_ASTC_12X12_SRGB,

    GIR_FORMAT_COUNT,
};
typedef enum GirFormat GirFormat;

enum GirSamples {
    GIR_SAMPLES_1 = 1,
    GIR_SAMPLES_2 = 2,
    GIR_SAMPLES_4 = 4,
    GIR_SAMPLES_8 = 8,
    GIR_SAMPLES_16 = 16,
};
typedef enum GirSamples GirSamples;

enum GirImageType {
    GIR_IMAGE_TYPE_2D,
    GIR_IMAGE_TYPE_1D,
    GIR_IMAGE_TYPE_3D,
};
typedef enum GirImageType GirImageType;

enum GirImageViewType {
    GIR_IMAGE_VIEW_TYPE_AUTO,
    GIR_IMAGE_VIEW_TYPE_1D,
    GIR_IMAGE_VIEW_TYPE_2D,
    GIR_IMAGE_VIEW_TYPE_3D,
    GIR_IMAGE_VIEW_TYPE_CUBE,
    GIR_IMAGE_VIEW_TYPE_1D_ARRAY,
    GIR_IMAGE_VIEW_TYPE_2D_ARRAY,
    GIR_IMAGE_VIEW_TYPE_CUBE_ARRAY,
};
typedef enum GirImageViewType GirImageViewType;

enum GirImageUsage {
    GIR_IMAGE_USAGE_NONE = 0,
    GIR_IMAGE_USAGE_TRANSFER_SRC = 1 << 0,
    GIR_IMAGE_USAGE_TRANSFER_DST = 1 << 1,
    GIR_IMAGE_USAGE_SAMPLED = 1 << 2,
    GIR_IMAGE_USAGE_STORAGE = 1 << 3,
    GIR_IMAGE_USAGE_COLOR_ATTACHMENT = 1 << 4,
    GIR_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT = 1 << 5,
    GIR_IMAGE_USAGE_INPUT_ATTACHMENT = 1 << 6,
    GIR_IMAGE_USAGE_TRANSIENT_ATTACHMENT = 1 << 7,
};
typedef enum GirImageUsage GirImageUsage;

enum GirImageFlags {
    GIR_IMAGE_FLAGS_NONE = 0,
    GIR_IMAGE_CUBE_COMPATIBLE = 1 << 0,
    GIR_IMAGE_MUTABLE_FORMAT = 1 << 1,
    GIR_IMAGE_2D_ARRAY_COMPATIBLE = 1 << 2,
};
typedef enum GirImageFlags GirImageFlags;

enum GirBufferUsage {
    GIR_BUFFER_USAGE_NONE = 0,
    GIR_BUFFER_USAGE_TRANSFER_SRC = 1 << 0,
    GIR_BUFFER_USAGE_TRANSFER_DST = 1 << 1,
    GIR_BUFFER_USAGE_UNIFORM = 1 << 2,
    GIR_BUFFER_USAGE_STORAGE = 1 << 3,
    GIR_BUFFER_USAGE_UNIFORM_TEXEL = 1 << 4,
    GIR_BUFFER_USAGE_STORAGE_TEXEL = 1 << 5,
    GIR_BUFFER_USAGE_INDEX = 1 << 6,
    GIR_BUFFER_USAGE_VERTEX = 1 << 7,
    GIR_BUFFER_USAGE_INDIRECT = 1 << 8,
};
typedef enum GirBufferUsage GirBufferUsage;

enum GirMemoryLocation {
    GIR_MEMORY_LOCATION_UNKNOWN,
    GIR_MEMORY_LOCATION_GPU_ONLY,
    GIR_MEMORY_LOCATION_CPU_TO_GPU,
    GIR_MEMORY_LOCATION_GPU_TO_CPU,
};
typedef enum GirMemoryLocation GirMemoryLocation;

enum GirFilter {
    GIR_FILTER_NEAREST,
    GIR_FILTER_LINEAR,
};
typedef enum GirFilter GirFilter;

enum GirAspect {
    GIR_ASPECT_NONE = 0,
    GIR_ASPECT_COLOR = 1 << 0,
    GIR_ASPECT_DEPTH = 1 << 1,
    GIR_ASPECT_STENCIL = 1 << 2,
};
typedef enum GirAspect GirAspect;

enum GirQueryType {
    GIR_QUERY_TYPE_TIMESTAMP,
    GIR_QUERY_TYPE_OCCLUSION,
    GIR_QUERY_TYPE_PIPELINE_STATISTICS,
    GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE,
    GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE,
    GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE,
};
typedef enum GirQueryType GirQueryType;

enum GirAccelerationStructureAddressKind {
    GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES,
    GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH,
    GIR_ACCELERATION_STRUCTURE_ADDRESS_INDICES,
    GIR_ACCELERATION_STRUCTURE_ADDRESS_TRANSFORM,
    GIR_ACCELERATION_STRUCTURE_ADDRESS_AABBS,
    GIR_ACCELERATION_STRUCTURE_ADDRESS_INSTANCES,
};
typedef enum GirAccelerationStructureAddressKind GirAccelerationStructureAddressKind;

enum GirAccelerationStructureCopyMode {
    GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT,
    GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE,
};
typedef enum GirAccelerationStructureCopyMode GirAccelerationStructureCopyMode;

// ranges

typedef struct GirOffset3D GirOffset3D;
struct GirOffset3D {
    i32 x;
    i32 y;
    i32 z;
};

#define GIR_REMAINING (~(u32)0)

#define GIR_WHOLE_SIZE (~(u64)0)

typedef struct GirSubresource GirSubresource;
struct GirSubresource {
    u32 base_level;
    u32 level_count;
    u32 base_layer;
    u32 layer_count;
};

#define GIR_SUBRESOURCE_WHOLE ((GirSubresource){0, GIR_REMAINING, 0, GIR_REMAINING})

// external handles

typedef struct GirExternalBuffer GirExternalBuffer;
struct GirExternalBuffer {
    u64 handle;
    u64 driver_data;
};

typedef struct GirExternalImage GirExternalImage;
struct GirExternalImage {
    u64 handle;
    u64 view;
    u64 driver_data;
};

typedef struct GirExternalSwapchain GirExternalSwapchain;
struct GirExternalSwapchain {
    u64 handle;
    u64 driver_data;
};

typedef struct GirExternalSampler GirExternalSampler;
struct GirExternalSampler {
    u64 handle;
};

typedef struct GirExternalBufferView GirExternalBufferView;
struct GirExternalBufferView {
    u64 handle;
};

typedef struct GirExternalAccelerationStructure GirExternalAccelerationStructure;
struct GirExternalAccelerationStructure {
    u64 handle;
};

typedef struct GirExternalQueryPool GirExternalQueryPool;
struct GirExternalQueryPool {
    u64 handle;
    u64 driver_data;
};

// resource infos

typedef struct GirBufferInfo GirBufferInfo;
struct GirBufferInfo {
    u64 size;
    GirBufferUsage usage;
    GirMemoryLocation location;
    u64 alignment;
    const char *name;
};

typedef struct GirImageInfo GirImageInfo;
struct GirImageInfo {
    GirExtent3D extent;
    GirFormat format;
    GirImageUsage usage;
    GirImageType image_type;
    GirImageViewType view_type;
    GirImageFlags flags;
    u32 mip_levels;
    u32 array_layers;
    GirSamples samples;
    GirMemoryLocation location;
    u32 view_formats_len;
    const GirFormat *view_formats;
    GIR_BOOL is_concurrent;
    const char *name;
};

// resources

typedef struct GirBuffer GirBuffer;
struct GirBuffer {
    GirExternalBuffer external;
    u64 offset;
    u64 size;
    // the host's address of offset, null when not host visible or wrapped from outside
    void *mapped;
};

typedef struct GirImage GirImage;
struct GirImage {
    GirExternalImage external;
    GirExtent3D extent;
    GirFormat format;
    GirSamples samples;
    GirImageType image_type;
    GirImageViewType view_type;
    GirImageUsage usage;
    u32 base_level;
    u32 level_count;
    u32 base_layer;
    u32 layer_count;
    // made with concurrent sharing, so it moves between queue families without ownership transfers
    // and is not handed back to graphics at the end of a frame that used it on another queue
    GIR_BOOL is_concurrent;
};

typedef struct GirImageView GirImageView;
struct GirImageView {
    GirImage image;
    // absolute within the image, not relative to the image's own base level and layer
    GirSubresource range;
    GirFormat format;
    GirImageViewType view_type;
};

typedef struct GirQueryPool GirQueryPool;
struct GirQueryPool {
    GirExternalQueryPool external;
    GirQueryType type;
    u32 count;
};

// copies and clears

typedef struct GirBufferCopy GirBufferCopy;
struct GirBufferCopy {
    u64 src_offset;
    u64 dst_offset;
    u64 size;
};

typedef struct GirBufferImageCopy GirBufferImageCopy;
struct GirBufferImageCopy {
    u64 buffer_offset;
    u32 buffer_row_length;
    u32 buffer_image_height;
    GirOffset3D image_offset;
    GirExtent3D image_extent;
    u32 mip_level;
    u32 base_layer;
    u32 layer_count;
    GirAspect aspect;
};

typedef struct GirImageCopy GirImageCopy;
struct GirImageCopy {
    u32 src_mip;
    u32 dst_mip;
    u32 src_layer;
    u32 dst_layer;
    u32 layer_count;
    GirOffset3D src_offset;
    GirOffset3D dst_offset;
    GirExtent3D extent;
};

typedef union GirClearValue GirClearValue;
union GirClearValue {
    f32 color_f32[4];
    u32 color_u32[4];
    i32 color_i32[4];
    struct {
        f32 depth;
        u32 stencil;
    } depth_stencil;
};

// acceleration structures

typedef struct GirAccelerationStructureAddress GirAccelerationStructureAddress;
struct GirAccelerationStructureAddress {
    u32 build_index;
    u32 geometry_index;
    GirAccelerationStructureAddressKind kind;
    GirValueId buffer;
    u64 offset;
};

GIR_EXTERN_C_END

#endif
