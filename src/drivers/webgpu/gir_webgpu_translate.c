#include "drivers/webgpu/gir_webgpu.h"
#include "ir/gir_ir.h"

WGPUStringView
gir_webgpu_string(const char *str) {
    return (WGPUStringView){.data = str, .length = WGPU_STRLEN};
}

// the three channel formats are vertex formats alone
WGPUTextureFormat
gir_webgpu_format(GirFormat format) {
    switch (format) {
    case GIR_FORMAT_R8_UNORM: return WGPUTextureFormat_R8Unorm;
    case GIR_FORMAT_R8_SNORM: return WGPUTextureFormat_R8Snorm;
    case GIR_FORMAT_R8_UINT: return WGPUTextureFormat_R8Uint;
    case GIR_FORMAT_R8_SINT: return WGPUTextureFormat_R8Sint;
    case GIR_FORMAT_RG8_UNORM: return WGPUTextureFormat_RG8Unorm;
    case GIR_FORMAT_RG8_SNORM: return WGPUTextureFormat_RG8Snorm;
    case GIR_FORMAT_RG8_UINT: return WGPUTextureFormat_RG8Uint;
    case GIR_FORMAT_RG8_SINT: return WGPUTextureFormat_RG8Sint;
    case GIR_FORMAT_RGBA8_UNORM: return WGPUTextureFormat_RGBA8Unorm;
    case GIR_FORMAT_RGBA8_SRGB: return WGPUTextureFormat_RGBA8UnormSrgb;
    case GIR_FORMAT_RGBA8_SNORM: return WGPUTextureFormat_RGBA8Snorm;
    case GIR_FORMAT_RGBA8_UINT: return WGPUTextureFormat_RGBA8Uint;
    case GIR_FORMAT_RGBA8_SINT: return WGPUTextureFormat_RGBA8Sint;
    case GIR_FORMAT_BGRA8_UNORM: return WGPUTextureFormat_BGRA8Unorm;
    case GIR_FORMAT_BGRA8_SRGB: return WGPUTextureFormat_BGRA8UnormSrgb;
    case GIR_FORMAT_RGB10A2_UNORM: return WGPUTextureFormat_RGB10A2Unorm;
    case GIR_FORMAT_RGB10A2_UINT: return WGPUTextureFormat_RGB10A2Uint;
    case GIR_FORMAT_RG11B10_UFLOAT: return WGPUTextureFormat_RG11B10Ufloat;
    case GIR_FORMAT_RGB9E5_UFLOAT: return WGPUTextureFormat_RGB9E5Ufloat;
    case GIR_FORMAT_R16_UNORM: return WGPUTextureFormat_R16Unorm;
    case GIR_FORMAT_R16_SNORM: return WGPUTextureFormat_R16Snorm;
    case GIR_FORMAT_R16_UINT: return WGPUTextureFormat_R16Uint;
    case GIR_FORMAT_R16_SINT: return WGPUTextureFormat_R16Sint;
    case GIR_FORMAT_R16_FLOAT: return WGPUTextureFormat_R16Float;
    case GIR_FORMAT_RG16_UNORM: return WGPUTextureFormat_RG16Unorm;
    case GIR_FORMAT_RG16_SNORM: return WGPUTextureFormat_RG16Snorm;
    case GIR_FORMAT_RG16_UINT: return WGPUTextureFormat_RG16Uint;
    case GIR_FORMAT_RG16_SINT: return WGPUTextureFormat_RG16Sint;
    case GIR_FORMAT_RG16_FLOAT: return WGPUTextureFormat_RG16Float;
    case GIR_FORMAT_RGBA16_UNORM: return WGPUTextureFormat_RGBA16Unorm;
    case GIR_FORMAT_RGBA16_SNORM: return WGPUTextureFormat_RGBA16Snorm;
    case GIR_FORMAT_RGBA16_UINT: return WGPUTextureFormat_RGBA16Uint;
    case GIR_FORMAT_RGBA16_SINT: return WGPUTextureFormat_RGBA16Sint;
    case GIR_FORMAT_RGBA16_FLOAT: return WGPUTextureFormat_RGBA16Float;
    case GIR_FORMAT_R32_UINT: return WGPUTextureFormat_R32Uint;
    case GIR_FORMAT_R32_SINT: return WGPUTextureFormat_R32Sint;
    case GIR_FORMAT_R32_FLOAT: return WGPUTextureFormat_R32Float;
    case GIR_FORMAT_RG32_UINT: return WGPUTextureFormat_RG32Uint;
    case GIR_FORMAT_RG32_SINT: return WGPUTextureFormat_RG32Sint;
    case GIR_FORMAT_RG32_FLOAT: return WGPUTextureFormat_RG32Float;
    case GIR_FORMAT_RGBA32_UINT: return WGPUTextureFormat_RGBA32Uint;
    case GIR_FORMAT_RGBA32_SINT: return WGPUTextureFormat_RGBA32Sint;
    case GIR_FORMAT_RGBA32_FLOAT: return WGPUTextureFormat_RGBA32Float;
    case GIR_FORMAT_D16_UNORM: return WGPUTextureFormat_Depth16Unorm;
    case GIR_FORMAT_D24_PLUS: return WGPUTextureFormat_Depth24Plus;
    case GIR_FORMAT_D24_PLUS_S8_UINT: return WGPUTextureFormat_Depth24PlusStencil8;
    case GIR_FORMAT_D32_FLOAT: return WGPUTextureFormat_Depth32Float;
    case GIR_FORMAT_D32_FLOAT_S8_UINT: return WGPUTextureFormat_Depth32FloatStencil8;
    case GIR_FORMAT_S8_UINT: return WGPUTextureFormat_Stencil8;
    case GIR_FORMAT_BC1_RGBA_UNORM: return WGPUTextureFormat_BC1RGBAUnorm;
    case GIR_FORMAT_BC1_RGBA_SRGB: return WGPUTextureFormat_BC1RGBAUnormSrgb;
    case GIR_FORMAT_BC2_RGBA_UNORM: return WGPUTextureFormat_BC2RGBAUnorm;
    case GIR_FORMAT_BC2_RGBA_SRGB: return WGPUTextureFormat_BC2RGBAUnormSrgb;
    case GIR_FORMAT_BC3_RGBA_UNORM: return WGPUTextureFormat_BC3RGBAUnorm;
    case GIR_FORMAT_BC3_RGBA_SRGB: return WGPUTextureFormat_BC3RGBAUnormSrgb;
    case GIR_FORMAT_BC4_R_UNORM: return WGPUTextureFormat_BC4RUnorm;
    case GIR_FORMAT_BC4_R_SNORM: return WGPUTextureFormat_BC4RSnorm;
    case GIR_FORMAT_BC5_RG_UNORM: return WGPUTextureFormat_BC5RGUnorm;
    case GIR_FORMAT_BC5_RG_SNORM: return WGPUTextureFormat_BC5RGSnorm;
    case GIR_FORMAT_BC6H_RGB_UFLOAT: return WGPUTextureFormat_BC6HRGBUfloat;
    case GIR_FORMAT_BC6H_RGB_FLOAT: return WGPUTextureFormat_BC6HRGBFloat;
    case GIR_FORMAT_BC7_RGBA_UNORM: return WGPUTextureFormat_BC7RGBAUnorm;
    case GIR_FORMAT_BC7_RGBA_SRGB: return WGPUTextureFormat_BC7RGBAUnormSrgb;
    case GIR_FORMAT_ETC2_RGB8_UNORM: return WGPUTextureFormat_ETC2RGB8Unorm;
    case GIR_FORMAT_ETC2_RGB8_SRGB: return WGPUTextureFormat_ETC2RGB8UnormSrgb;
    case GIR_FORMAT_ETC2_RGB8A1_UNORM: return WGPUTextureFormat_ETC2RGB8A1Unorm;
    case GIR_FORMAT_ETC2_RGB8A1_SRGB: return WGPUTextureFormat_ETC2RGB8A1UnormSrgb;
    case GIR_FORMAT_ETC2_RGBA8_UNORM: return WGPUTextureFormat_ETC2RGBA8Unorm;
    case GIR_FORMAT_ETC2_RGBA8_SRGB: return WGPUTextureFormat_ETC2RGBA8UnormSrgb;
    case GIR_FORMAT_EAC_R11_UNORM: return WGPUTextureFormat_EACR11Unorm;
    case GIR_FORMAT_EAC_R11_SNORM: return WGPUTextureFormat_EACR11Snorm;
    case GIR_FORMAT_EAC_RG11_UNORM: return WGPUTextureFormat_EACRG11Unorm;
    case GIR_FORMAT_EAC_RG11_SNORM: return WGPUTextureFormat_EACRG11Snorm;
    case GIR_FORMAT_ASTC_4X4_UNORM: return WGPUTextureFormat_ASTC4x4Unorm;
    case GIR_FORMAT_ASTC_4X4_SRGB: return WGPUTextureFormat_ASTC4x4UnormSrgb;
    case GIR_FORMAT_ASTC_5X4_UNORM: return WGPUTextureFormat_ASTC5x4Unorm;
    case GIR_FORMAT_ASTC_5X4_SRGB: return WGPUTextureFormat_ASTC5x4UnormSrgb;
    case GIR_FORMAT_ASTC_5X5_UNORM: return WGPUTextureFormat_ASTC5x5Unorm;
    case GIR_FORMAT_ASTC_5X5_SRGB: return WGPUTextureFormat_ASTC5x5UnormSrgb;
    case GIR_FORMAT_ASTC_6X5_UNORM: return WGPUTextureFormat_ASTC6x5Unorm;
    case GIR_FORMAT_ASTC_6X5_SRGB: return WGPUTextureFormat_ASTC6x5UnormSrgb;
    case GIR_FORMAT_ASTC_6X6_UNORM: return WGPUTextureFormat_ASTC6x6Unorm;
    case GIR_FORMAT_ASTC_6X6_SRGB: return WGPUTextureFormat_ASTC6x6UnormSrgb;
    case GIR_FORMAT_ASTC_8X5_UNORM: return WGPUTextureFormat_ASTC8x5Unorm;
    case GIR_FORMAT_ASTC_8X5_SRGB: return WGPUTextureFormat_ASTC8x5UnormSrgb;
    case GIR_FORMAT_ASTC_8X6_UNORM: return WGPUTextureFormat_ASTC8x6Unorm;
    case GIR_FORMAT_ASTC_8X6_SRGB: return WGPUTextureFormat_ASTC8x6UnormSrgb;
    case GIR_FORMAT_ASTC_8X8_UNORM: return WGPUTextureFormat_ASTC8x8Unorm;
    case GIR_FORMAT_ASTC_8X8_SRGB: return WGPUTextureFormat_ASTC8x8UnormSrgb;
    case GIR_FORMAT_ASTC_10X5_UNORM: return WGPUTextureFormat_ASTC10x5Unorm;
    case GIR_FORMAT_ASTC_10X5_SRGB: return WGPUTextureFormat_ASTC10x5UnormSrgb;
    case GIR_FORMAT_ASTC_10X6_UNORM: return WGPUTextureFormat_ASTC10x6Unorm;
    case GIR_FORMAT_ASTC_10X6_SRGB: return WGPUTextureFormat_ASTC10x6UnormSrgb;
    case GIR_FORMAT_ASTC_10X8_UNORM: return WGPUTextureFormat_ASTC10x8Unorm;
    case GIR_FORMAT_ASTC_10X8_SRGB: return WGPUTextureFormat_ASTC10x8UnormSrgb;
    case GIR_FORMAT_ASTC_10X10_UNORM: return WGPUTextureFormat_ASTC10x10Unorm;
    case GIR_FORMAT_ASTC_10X10_SRGB: return WGPUTextureFormat_ASTC10x10UnormSrgb;
    case GIR_FORMAT_ASTC_12X10_UNORM: return WGPUTextureFormat_ASTC12x10Unorm;
    case GIR_FORMAT_ASTC_12X10_SRGB: return WGPUTextureFormat_ASTC12x10UnormSrgb;
    case GIR_FORMAT_ASTC_12X12_UNORM: return WGPUTextureFormat_ASTC12x12Unorm;
    case GIR_FORMAT_ASTC_12X12_SRGB: return WGPUTextureFormat_ASTC12x12UnormSrgb;
    default:;
    }

    return WGPUTextureFormat_Undefined;
}

GirWebgpuNumber
gir_webgpu_number(GirFormat format) {
    switch (format) {
    case GIR_FORMAT_R8_UINT:
    case GIR_FORMAT_RG8_UINT:
    case GIR_FORMAT_RGBA8_UINT:
    case GIR_FORMAT_RGB10A2_UINT:
    case GIR_FORMAT_R16_UINT:
    case GIR_FORMAT_RG16_UINT:
    case GIR_FORMAT_RGBA16_UINT:
    case GIR_FORMAT_R32_UINT:
    case GIR_FORMAT_RG32_UINT:
    case GIR_FORMAT_RGBA32_UINT: return GIR_WEBGPU_NUMBER_UINT;
    case GIR_FORMAT_R8_SINT:
    case GIR_FORMAT_RG8_SINT:
    case GIR_FORMAT_RGBA8_SINT:
    case GIR_FORMAT_R16_SINT:
    case GIR_FORMAT_RG16_SINT:
    case GIR_FORMAT_RGBA16_SINT:
    case GIR_FORMAT_R32_SINT:
    case GIR_FORMAT_RG32_SINT:
    case GIR_FORMAT_RGBA32_SINT: return GIR_WEBGPU_NUMBER_SINT;
    default:;
    }

    return GIR_WEBGPU_NUMBER_FLOAT;
}

GIR_BOOL
gir_webgpu_is_compressed(GirFormat format) {
    return format >= GIR_FORMAT_BC1_RGBA_UNORM && format < GIR_FORMAT_COUNT;
}

GirWebgpuBlock
gir_webgpu_block(GirFormat format, GirAspect aspect) {
    const GIR_BOOL is_stencil = aspect == GIR_ASPECT_STENCIL;
    switch (format) {
    case GIR_FORMAT_D24_PLUS: return (GirWebgpuBlock){1, 1, 0};
    case GIR_FORMAT_D24_PLUS_S8_UINT: return (GirWebgpuBlock){1, 1, is_stencil ? 1 : 0};
    case GIR_FORMAT_D32_FLOAT_S8_UINT: return (GirWebgpuBlock){1, 1, is_stencil ? 1 : 4};
    case GIR_FORMAT_BC1_RGBA_UNORM:
    case GIR_FORMAT_BC1_RGBA_SRGB:
    case GIR_FORMAT_BC4_R_UNORM:
    case GIR_FORMAT_BC4_R_SNORM:
    case GIR_FORMAT_ETC2_RGB8_UNORM:
    case GIR_FORMAT_ETC2_RGB8_SRGB:
    case GIR_FORMAT_ETC2_RGB8A1_UNORM:
    case GIR_FORMAT_ETC2_RGB8A1_SRGB:
    case GIR_FORMAT_EAC_R11_UNORM:
    case GIR_FORMAT_EAC_R11_SNORM: return (GirWebgpuBlock){4, 4, 8};
    case GIR_FORMAT_BC2_RGBA_UNORM:
    case GIR_FORMAT_BC2_RGBA_SRGB:
    case GIR_FORMAT_BC3_RGBA_UNORM:
    case GIR_FORMAT_BC3_RGBA_SRGB:
    case GIR_FORMAT_BC5_RG_UNORM:
    case GIR_FORMAT_BC5_RG_SNORM:
    case GIR_FORMAT_BC6H_RGB_UFLOAT:
    case GIR_FORMAT_BC6H_RGB_FLOAT:
    case GIR_FORMAT_BC7_RGBA_UNORM:
    case GIR_FORMAT_BC7_RGBA_SRGB:
    case GIR_FORMAT_ETC2_RGBA8_UNORM:
    case GIR_FORMAT_ETC2_RGBA8_SRGB:
    case GIR_FORMAT_EAC_RG11_UNORM:
    case GIR_FORMAT_EAC_RG11_SNORM:
    case GIR_FORMAT_ASTC_4X4_UNORM:
    case GIR_FORMAT_ASTC_4X4_SRGB: return (GirWebgpuBlock){4, 4, 16};
    case GIR_FORMAT_ASTC_5X4_UNORM:
    case GIR_FORMAT_ASTC_5X4_SRGB: return (GirWebgpuBlock){5, 4, 16};
    case GIR_FORMAT_ASTC_5X5_UNORM:
    case GIR_FORMAT_ASTC_5X5_SRGB: return (GirWebgpuBlock){5, 5, 16};
    case GIR_FORMAT_ASTC_6X5_UNORM:
    case GIR_FORMAT_ASTC_6X5_SRGB: return (GirWebgpuBlock){6, 5, 16};
    case GIR_FORMAT_ASTC_6X6_UNORM:
    case GIR_FORMAT_ASTC_6X6_SRGB: return (GirWebgpuBlock){6, 6, 16};
    case GIR_FORMAT_ASTC_8X5_UNORM:
    case GIR_FORMAT_ASTC_8X5_SRGB: return (GirWebgpuBlock){8, 5, 16};
    case GIR_FORMAT_ASTC_8X6_UNORM:
    case GIR_FORMAT_ASTC_8X6_SRGB: return (GirWebgpuBlock){8, 6, 16};
    case GIR_FORMAT_ASTC_8X8_UNORM:
    case GIR_FORMAT_ASTC_8X8_SRGB: return (GirWebgpuBlock){8, 8, 16};
    case GIR_FORMAT_ASTC_10X5_UNORM:
    case GIR_FORMAT_ASTC_10X5_SRGB: return (GirWebgpuBlock){10, 5, 16};
    case GIR_FORMAT_ASTC_10X6_UNORM:
    case GIR_FORMAT_ASTC_10X6_SRGB: return (GirWebgpuBlock){10, 6, 16};
    case GIR_FORMAT_ASTC_10X8_UNORM:
    case GIR_FORMAT_ASTC_10X8_SRGB: return (GirWebgpuBlock){10, 8, 16};
    case GIR_FORMAT_ASTC_10X10_UNORM:
    case GIR_FORMAT_ASTC_10X10_SRGB: return (GirWebgpuBlock){10, 10, 16};
    case GIR_FORMAT_ASTC_12X10_UNORM:
    case GIR_FORMAT_ASTC_12X10_SRGB: return (GirWebgpuBlock){12, 10, 16};
    case GIR_FORMAT_ASTC_12X12_UNORM:
    case GIR_FORMAT_ASTC_12X12_SRGB: return (GirWebgpuBlock){12, 12, 16};
    default:;
    }

    return (GirWebgpuBlock){1, 1, gir_format_size(format)};
}

// every pair is the linear format followed by the sRGB one
GirFormat
gir_webgpu_srgb_pair(GirFormat format) {
    switch (format) {
    case GIR_FORMAT_RGBA8_UNORM:
    case GIR_FORMAT_BGRA8_UNORM:
    case GIR_FORMAT_BC1_RGBA_UNORM:
    case GIR_FORMAT_BC2_RGBA_UNORM:
    case GIR_FORMAT_BC3_RGBA_UNORM:
    case GIR_FORMAT_BC7_RGBA_UNORM:
    case GIR_FORMAT_ETC2_RGB8_UNORM:
    case GIR_FORMAT_ETC2_RGB8A1_UNORM:
    case GIR_FORMAT_ETC2_RGBA8_UNORM:
    case GIR_FORMAT_ASTC_4X4_UNORM:
    case GIR_FORMAT_ASTC_5X4_UNORM:
    case GIR_FORMAT_ASTC_5X5_UNORM:
    case GIR_FORMAT_ASTC_6X5_UNORM:
    case GIR_FORMAT_ASTC_6X6_UNORM:
    case GIR_FORMAT_ASTC_8X5_UNORM:
    case GIR_FORMAT_ASTC_8X6_UNORM:
    case GIR_FORMAT_ASTC_8X8_UNORM:
    case GIR_FORMAT_ASTC_10X5_UNORM:
    case GIR_FORMAT_ASTC_10X6_UNORM:
    case GIR_FORMAT_ASTC_10X8_UNORM:
    case GIR_FORMAT_ASTC_10X10_UNORM:
    case GIR_FORMAT_ASTC_12X10_UNORM:
    case GIR_FORMAT_ASTC_12X12_UNORM: return (GirFormat)(format + 1);
    case GIR_FORMAT_RGBA8_SRGB:
    case GIR_FORMAT_BGRA8_SRGB:
    case GIR_FORMAT_BC1_RGBA_SRGB:
    case GIR_FORMAT_BC2_RGBA_SRGB:
    case GIR_FORMAT_BC3_RGBA_SRGB:
    case GIR_FORMAT_BC7_RGBA_SRGB:
    case GIR_FORMAT_ETC2_RGB8_SRGB:
    case GIR_FORMAT_ETC2_RGB8A1_SRGB:
    case GIR_FORMAT_ETC2_RGBA8_SRGB:
    case GIR_FORMAT_ASTC_4X4_SRGB:
    case GIR_FORMAT_ASTC_5X4_SRGB:
    case GIR_FORMAT_ASTC_5X5_SRGB:
    case GIR_FORMAT_ASTC_6X5_SRGB:
    case GIR_FORMAT_ASTC_6X6_SRGB:
    case GIR_FORMAT_ASTC_8X5_SRGB:
    case GIR_FORMAT_ASTC_8X6_SRGB:
    case GIR_FORMAT_ASTC_8X8_SRGB:
    case GIR_FORMAT_ASTC_10X5_SRGB:
    case GIR_FORMAT_ASTC_10X6_SRGB:
    case GIR_FORMAT_ASTC_10X8_SRGB:
    case GIR_FORMAT_ASTC_10X10_SRGB:
    case GIR_FORMAT_ASTC_12X10_SRGB:
    case GIR_FORMAT_ASTC_12X12_SRGB: return (GirFormat)(format - 1);
    default:;
    }

    return format;
}

// the 16 bit normalized formats are let through, as implementations have features of their own for
// them, and a device without one reports the texture
GIR_BOOL
gir_webgpu_has_format(const GirWebgpuContext *context, GirFormat format) {
    if (gir_webgpu_format(format) == WGPUTextureFormat_Undefined) {
        return false;
    }

    if (format == GIR_FORMAT_D32_FLOAT_S8_UINT) {
        return wgpuDeviceHasFeature(context->device, WGPUFeatureName_Depth32FloatStencil8);
    }

    if (!gir_webgpu_is_compressed(format)) {
        return true;
    }

    WGPUFeatureName feature = WGPUFeatureName_TextureCompressionASTC;
    if (format < GIR_FORMAT_ETC2_RGB8_UNORM) {
        feature = WGPUFeatureName_TextureCompressionBC;
    } else if (format < GIR_FORMAT_ASTC_4X4_UNORM) {
        feature = WGPUFeatureName_TextureCompressionETC2;
    }

    return wgpuDeviceHasFeature(context->device, feature);
}

GIR_BOOL
gir_webgpu_is_renderable(const GirWebgpuContext *context, GirFormat format) {
    switch (format) {
    case GIR_FORMAT_R8_SNORM:
    case GIR_FORMAT_RG8_SNORM:
    case GIR_FORMAT_RGBA8_SNORM:
    case GIR_FORMAT_R16_UNORM:
    case GIR_FORMAT_R16_SNORM:
    case GIR_FORMAT_RG16_UNORM:
    case GIR_FORMAT_RG16_SNORM:
    case GIR_FORMAT_RGBA16_UNORM:
    case GIR_FORMAT_RGBA16_SNORM:
        return wgpuDeviceHasFeature(context->device, WGPUFeatureName_TextureFormatsTier1);
    case GIR_FORMAT_RG11B10_UFLOAT:
        return wgpuDeviceHasFeature(context->device, WGPUFeatureName_RG11B10UfloatRenderable);
    case GIR_FORMAT_RGB9E5_UFLOAT: return false;
    default:;
    }

    return gir_webgpu_format(format) != WGPUTextureFormat_Undefined &&
           !gir_webgpu_is_compressed(format);
}

// texel buffers have no equivalent, so their usage is left to the binding to fail
WGPUBufferUsage
gir_webgpu_buffer_usage(GirBufferUsage usage) {
    // the driver itself writes and reads back any buffer
    WGPUBufferUsage flags = WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
    flags |= (usage & GIR_BUFFER_USAGE_UNIFORM) ? WGPUBufferUsage_Uniform : 0;
    flags |= (usage & GIR_BUFFER_USAGE_STORAGE) ? WGPUBufferUsage_Storage : 0;
    flags |= (usage & GIR_BUFFER_USAGE_INDEX) ? WGPUBufferUsage_Index : 0;
    flags |= (usage & GIR_BUFFER_USAGE_VERTEX) ? WGPUBufferUsage_Vertex : 0;
    flags |= (usage & GIR_BUFFER_USAGE_INDIRECT) ? WGPUBufferUsage_Indirect : 0;

    return flags;
}

WGPUTextureUsage
gir_webgpu_image_usage(GirImageUsage usage) {
    const GirImageUsage attachment =
        GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT;
    WGPUTextureUsage flags = 0;
    flags |= (usage & GIR_IMAGE_USAGE_TRANSFER_SRC) ? WGPUTextureUsage_CopySrc : 0;
    flags |= (usage & GIR_IMAGE_USAGE_TRANSFER_DST) ? WGPUTextureUsage_CopyDst : 0;
    flags |= (usage & GIR_IMAGE_USAGE_SAMPLED) ? WGPUTextureUsage_TextureBinding : 0;
    flags |= (usage & GIR_IMAGE_USAGE_STORAGE) ? WGPUTextureUsage_StorageBinding : 0;
    flags |= (usage & attachment) ? WGPUTextureUsage_RenderAttachment : 0;

    return flags;
}

WGPUTextureDimension
gir_webgpu_image_dimension(GirImageType type) {
    switch (type) {
    case GIR_IMAGE_TYPE_1D: return WGPUTextureDimension_1D;
    case GIR_IMAGE_TYPE_2D: return WGPUTextureDimension_2D;
    case GIR_IMAGE_TYPE_3D: return WGPUTextureDimension_3D;
    }

    return WGPUTextureDimension_2D;
}

WGPUVertexFormat
gir_webgpu_vertex_format(GirFormat format) {
    switch (format) {
    case GIR_FORMAT_R8_UNORM: return WGPUVertexFormat_Unorm8;
    case GIR_FORMAT_R8_SNORM: return WGPUVertexFormat_Snorm8;
    case GIR_FORMAT_R8_UINT: return WGPUVertexFormat_Uint8;
    case GIR_FORMAT_R8_SINT: return WGPUVertexFormat_Sint8;
    case GIR_FORMAT_RG8_UNORM: return WGPUVertexFormat_Unorm8x2;
    case GIR_FORMAT_RG8_SNORM: return WGPUVertexFormat_Snorm8x2;
    case GIR_FORMAT_RG8_UINT: return WGPUVertexFormat_Uint8x2;
    case GIR_FORMAT_RG8_SINT: return WGPUVertexFormat_Sint8x2;
    case GIR_FORMAT_RGBA8_UNORM: return WGPUVertexFormat_Unorm8x4;
    case GIR_FORMAT_RGBA8_SNORM: return WGPUVertexFormat_Snorm8x4;
    case GIR_FORMAT_RGBA8_UINT: return WGPUVertexFormat_Uint8x4;
    case GIR_FORMAT_RGBA8_SINT: return WGPUVertexFormat_Sint8x4;
    case GIR_FORMAT_BGRA8_UNORM: return WGPUVertexFormat_Unorm8x4BGRA;
    case GIR_FORMAT_RGB10A2_UNORM: return WGPUVertexFormat_Unorm10_10_10_2;
    case GIR_FORMAT_R16_UNORM: return WGPUVertexFormat_Unorm16;
    case GIR_FORMAT_R16_SNORM: return WGPUVertexFormat_Snorm16;
    case GIR_FORMAT_R16_UINT: return WGPUVertexFormat_Uint16;
    case GIR_FORMAT_R16_SINT: return WGPUVertexFormat_Sint16;
    case GIR_FORMAT_R16_FLOAT: return WGPUVertexFormat_Float16;
    case GIR_FORMAT_RG16_UNORM: return WGPUVertexFormat_Unorm16x2;
    case GIR_FORMAT_RG16_SNORM: return WGPUVertexFormat_Snorm16x2;
    case GIR_FORMAT_RG16_UINT: return WGPUVertexFormat_Uint16x2;
    case GIR_FORMAT_RG16_SINT: return WGPUVertexFormat_Sint16x2;
    case GIR_FORMAT_RG16_FLOAT: return WGPUVertexFormat_Float16x2;
    case GIR_FORMAT_RGBA16_UNORM: return WGPUVertexFormat_Unorm16x4;
    case GIR_FORMAT_RGBA16_SNORM: return WGPUVertexFormat_Snorm16x4;
    case GIR_FORMAT_RGBA16_UINT: return WGPUVertexFormat_Uint16x4;
    case GIR_FORMAT_RGBA16_SINT: return WGPUVertexFormat_Sint16x4;
    case GIR_FORMAT_RGBA16_FLOAT: return WGPUVertexFormat_Float16x4;
    case GIR_FORMAT_R32_UINT: return WGPUVertexFormat_Uint32;
    case GIR_FORMAT_R32_SINT: return WGPUVertexFormat_Sint32;
    case GIR_FORMAT_R32_FLOAT: return WGPUVertexFormat_Float32;
    case GIR_FORMAT_RG32_UINT: return WGPUVertexFormat_Uint32x2;
    case GIR_FORMAT_RG32_SINT: return WGPUVertexFormat_Sint32x2;
    case GIR_FORMAT_RG32_FLOAT: return WGPUVertexFormat_Float32x2;
    case GIR_FORMAT_RGB32_UINT: return WGPUVertexFormat_Uint32x3;
    case GIR_FORMAT_RGB32_SINT: return WGPUVertexFormat_Sint32x3;
    case GIR_FORMAT_RGB32_FLOAT: return WGPUVertexFormat_Float32x3;
    case GIR_FORMAT_RGBA32_UINT: return WGPUVertexFormat_Uint32x4;
    case GIR_FORMAT_RGBA32_SINT: return WGPUVertexFormat_Sint32x4;
    case GIR_FORMAT_RGBA32_FLOAT: return WGPUVertexFormat_Float32x4;
    default:;
    }

    return (WGPUVertexFormat)0;
}

WGPUShaderStage
gir_webgpu_shader_stages(GirShaderStage stages) {
    WGPUShaderStage flags = 0;
    flags |= (stages & GIR_SHADER_STAGE_VERTEX) ? WGPUShaderStage_Vertex : 0;
    flags |= (stages & GIR_SHADER_STAGE_FRAGMENT) ? WGPUShaderStage_Fragment : 0;
    flags |= (stages & GIR_SHADER_STAGE_COMPUTE) ? WGPUShaderStage_Compute : 0;

    return flags;
}

WGPUCompareFunction
gir_webgpu_compare_op(GirCompareOp op) {
    switch (op) {
    case GIR_COMPARE_OP_ALWAYS: return WGPUCompareFunction_Always;
    case GIR_COMPARE_OP_NEVER: return WGPUCompareFunction_Never;
    case GIR_COMPARE_OP_LESS: return WGPUCompareFunction_Less;
    case GIR_COMPARE_OP_EQUAL: return WGPUCompareFunction_Equal;
    case GIR_COMPARE_OP_LESS_OR_EQUAL: return WGPUCompareFunction_LessEqual;
    case GIR_COMPARE_OP_GREATER: return WGPUCompareFunction_Greater;
    case GIR_COMPARE_OP_NOT_EQUAL: return WGPUCompareFunction_NotEqual;
    case GIR_COMPARE_OP_GREATER_OR_EQUAL: return WGPUCompareFunction_GreaterEqual;
    }

    return WGPUCompareFunction_Undefined;
}

WGPUStencilOperation
gir_webgpu_stencil_op(GirStencilOp op) {
    switch (op) {
    case GIR_STENCIL_OP_KEEP: return WGPUStencilOperation_Keep;
    case GIR_STENCIL_OP_ZERO: return WGPUStencilOperation_Zero;
    case GIR_STENCIL_OP_REPLACE: return WGPUStencilOperation_Replace;
    case GIR_STENCIL_OP_INCREMENT_AND_CLAMP: return WGPUStencilOperation_IncrementClamp;
    case GIR_STENCIL_OP_DECREMENT_AND_CLAMP: return WGPUStencilOperation_DecrementClamp;
    case GIR_STENCIL_OP_INVERT: return WGPUStencilOperation_Invert;
    case GIR_STENCIL_OP_INCREMENT_AND_WRAP: return WGPUStencilOperation_IncrementWrap;
    case GIR_STENCIL_OP_DECREMENT_AND_WRAP: return WGPUStencilOperation_DecrementWrap;
    }

    return WGPUStencilOperation_Undefined;
}

WGPUBlendFactor
gir_webgpu_blend_factor(GirBlendFactor factor) {
    switch (factor) {
    case GIR_BLEND_FACTOR_ZERO: return WGPUBlendFactor_Zero;
    case GIR_BLEND_FACTOR_ONE: return WGPUBlendFactor_One;
    case GIR_BLEND_FACTOR_SRC_COLOR: return WGPUBlendFactor_Src;
    case GIR_BLEND_FACTOR_ONE_MINUS_SRC_COLOR: return WGPUBlendFactor_OneMinusSrc;
    case GIR_BLEND_FACTOR_DST_COLOR: return WGPUBlendFactor_Dst;
    case GIR_BLEND_FACTOR_ONE_MINUS_DST_COLOR: return WGPUBlendFactor_OneMinusDst;
    case GIR_BLEND_FACTOR_SRC_ALPHA: return WGPUBlendFactor_SrcAlpha;
    case GIR_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA: return WGPUBlendFactor_OneMinusSrcAlpha;
    case GIR_BLEND_FACTOR_DST_ALPHA: return WGPUBlendFactor_DstAlpha;
    case GIR_BLEND_FACTOR_ONE_MINUS_DST_ALPHA: return WGPUBlendFactor_OneMinusDstAlpha;
    case GIR_BLEND_FACTOR_CONSTANT: return WGPUBlendFactor_Constant;
    case GIR_BLEND_FACTOR_ONE_MINUS_CONSTANT: return WGPUBlendFactor_OneMinusConstant;
    case GIR_BLEND_FACTOR_SRC_ALPHA_SATURATED: return WGPUBlendFactor_SrcAlphaSaturated;
    }

    return WGPUBlendFactor_Undefined;
}

WGPUBlendOperation
gir_webgpu_blend_op(GirBlendOp op) {
    switch (op) {
    case GIR_BLEND_OP_ADD: return WGPUBlendOperation_Add;
    case GIR_BLEND_OP_SUBTRACT: return WGPUBlendOperation_Subtract;
    case GIR_BLEND_OP_REVERSE_SUBTRACT: return WGPUBlendOperation_ReverseSubtract;
    case GIR_BLEND_OP_MIN: return WGPUBlendOperation_Min;
    case GIR_BLEND_OP_MAX: return WGPUBlendOperation_Max;
    }

    return WGPUBlendOperation_Undefined;
}

WGPUColorWriteMask
gir_webgpu_color_components(GirColorComponent components) {
    WGPUColorWriteMask flags = 0;
    flags |= (components & GIR_COLOR_COMPONENT_R) ? WGPUColorWriteMask_Red : 0;
    flags |= (components & GIR_COLOR_COMPONENT_G) ? WGPUColorWriteMask_Green : 0;
    flags |= (components & GIR_COLOR_COMPONENT_B) ? WGPUColorWriteMask_Blue : 0;
    flags |= (components & GIR_COLOR_COMPONENT_A) ? WGPUColorWriteMask_Alpha : 0;

    return flags;
}
