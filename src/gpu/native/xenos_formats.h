#pragma once

#include <cstdint>
#include <plume_render_interface_types.h>

namespace n09::xenos {

struct XenosDeclElement {
    uint16_t stream = 0;
    uint16_t offset = 0;
    uint32_t type = 0;
    uint8_t method = 0;
    uint8_t usage = 0;
    uint8_t usage_index = 0;
    uint8_t pad = 0;
};

struct DecodedVertexFormat {
    plume::RenderFormat format = plume::RenderFormat::UNKNOWN;
    uint32_t byte_size = 0;
    uint32_t swap_unit = 4;     // 1, 2, or 4 bytes per element swap
    bool is_r11g11b10 = false;
    bool known = false;
    // Software unpack to float4/float2 for formats D3D12/Vulkan cannot fetch as float directly
    // (all ReXGlue shadergen vertex inputs have integer=false -> float4):
    // 0=none, 1=UBYTE4, 2=BYTE4, 3=SHORT2, 4=SHORT4, 5=DEC3N(s10/10/10),
    // 6=UDEC3(u10/10/10), 7=HEND3N(s10/11/11), 8=DHEN3N(s11/11/10)
    uint8_t unpack_kind = 0;
};

struct DecodedTexFormat {
    plume::RenderFormat format = plume::RenderFormat::UNKNOWN;
    uint32_t block_size = 1;       // 1 for linear, 4 for BCn
    uint32_t bytes_per_block = 4;
    uint32_t default_endian = 0;   // 0=none, 1=8in16, 2=8in32
    bool known = false;
};

struct XenosTexFetch {
    bool tiled = false;
    bool packed_mips = false;
    uint32_t pitch_texels = 0;
    uint32_t endian = 0;
    uint32_t sign_x = 0;
    uint32_t sign_y = 0;
    uint32_t sign_z = 0;
    uint32_t sign_w = 0;
    uint32_t data_format = 0;
    uint32_t guest_va = 0;
    uint32_t mip_va = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depth = 1;
    uint32_t dimension = 1;  // 0=1D, 1=2D, 2=3D, 3=Cube
    uint32_t mip_min_level = 0;
    uint32_t mip_max_level = 0;
    uint32_t aniso_filter = 0;
    uint32_t mip_filter = 0;
    uint32_t border_color = 0;
    int32_t exp_adjust = 0;
    int32_t lod_bias = 0;
    plume::RenderComponentMapping swizzle;
};

inline const char* UsageSemanticName(uint8_t usage) {
    static constexpr const char* kSemantics[14] = {
        "POSITION",
        "BLENDWEIGHT",
        "BLENDINDICES",
        "NORMAL",
        "PSIZE",
        "TEXCOORD",
        "TANGENT",
        "BINORMAL",
        "TESSFACTOR",
        "POSITIONT",
        "COLOR",
        "FOG",
        "DEPTH",
        "SAMPLE",
    };
    return (usage < 14u) ? kSemantics[usage] : "TEXCOORD";
}

// Matches XenosRecomp/shader_recompiler.cpp USAGE_LOCATIONS / USAGE_TYPES
inline bool IsUint4Usage(uint8_t usage) {
    return usage == 2u || usage == 3u || usage == 6u || usage == 7u;  // BLENDINDICES, NORMAL, TANGENT, BINORMAL
}

inline uint32_t UsageLocation(uint8_t usage, uint8_t usage_index) {
    switch (usage) {
        case 0: return 0u + usage_index;   // POSITION
        case 1: return 1u;                 // BLENDWEIGHT
        case 2: return 2u;                 // BLENDINDICES
        case 3: return 3u;                 // NORMAL
        case 6: return 4u;                 // TANGENT
        case 7: return 5u;                 // BINORMAL
        case 5: return 6u + usage_index;   // TEXCOORD
        case 10: return 22u + usage_index; // COLOR
        default: return 0u;
    }
}

inline DecodedVertexFormat DecodeDeclType(uint32_t decl_type, uint8_t /*usage*/) {
    // ReXGlue shadergen declares every vertex input as float4 (integer = false).
    // Never emit integer RenderFormats (*_UINT / *_SINT); unpack non-convertible formats in software.
    const uint32_t gpu_fmt = decl_type & 0x3Fu;
    const bool is_signed = (decl_type & 0x00200000u) != 0u;

    // Exact XDK D3DDECLTYPE constants
    switch (decl_type) {
        case 0x002C83A4u:  // D3DDECLTYPE_FLOAT1
            return {plume::RenderFormat::R32_FLOAT, 4, 4, false, true, 0};
        case 0x002C23A5u:  // D3DDECLTYPE_FLOAT2
            return {plume::RenderFormat::R32G32_FLOAT, 8, 4, false, true, 0};
        case 0x002A23B9u:  // D3DDECLTYPE_FLOAT3
            return {plume::RenderFormat::R32G32B32_FLOAT, 12, 4, false, true, 0};
        case 0x002A21BAu:  // D3DDECLTYPE_FLOAT4
        case 0x001A23A6u:  // D3DDECLTYPE_FLOAT4 (XDK alternate encoding)
            return {plume::RenderFormat::R32G32B32A32_FLOAT, 16, 4, false, true, 0};
        case 0x00182886u:  // D3DDECLTYPE_D3DCOLOR
            return {plume::RenderFormat::B8G8R8A8_UNORM, 4, 4, false, true, 0};
        case 0x001A2286u:  // D3DDECLTYPE_UBYTE4 -> unpack u8[4] to float4
            return {plume::RenderFormat::R8G8B8A8_UNORM, 4, 4, false, true, 1};
        case 0x001A2086u:  // D3DDECLTYPE_UBYTE4N
            return {plume::RenderFormat::R8G8B8A8_UNORM, 4, 4, false, true, 0};
        case 0x002A2286u:  // D3DDECLTYPE_BYTE4 -> unpack s8[4] to float4
            return {plume::RenderFormat::R8G8B8A8_SNORM, 4, 4, false, true, 2};
        case 0x002A2086u:  // D3DDECLTYPE_BYTE4N
            return {plume::RenderFormat::R8G8B8A8_SNORM, 4, 4, false, true, 0};
        case 0x002C2359u:  // D3DDECLTYPE_SHORT2 -> unpack s16[2] to float2
            return {plume::RenderFormat::R16G16_SNORM, 4, 2, false, true, 3};
        case 0x002C2159u:  // D3DDECLTYPE_SHORT2N
            return {plume::RenderFormat::R16G16_SNORM, 4, 2, false, true, 0};
        case 0x002C235Au:  // D3DDECLTYPE_SHORT4 (fallback)
        case 0x002A235Au:  // D3DDECLTYPE_SHORT4 -> unpack s16[4] to float4
            return {plume::RenderFormat::R16G16B16A16_SNORM, 8, 2, false, true, 4};
        case 0x002A215Au:  // D3DDECLTYPE_SHORT4N
            return {plume::RenderFormat::R16G16B16A16_SNORM, 8, 2, false, true, 0};
        case 0x001C2159u:  // D3DDECLTYPE_USHORT2N
            return {plume::RenderFormat::R16G16_UNORM, 4, 2, false, true, 0};
        case 0x001A215Au:  // D3DDECLTYPE_USHORT4N
            return {plume::RenderFormat::R16G16B16A16_UNORM, 8, 2, false, true, 0};
        case 0x002C235Fu:  // D3DDECLTYPE_FLOAT16_2
            return {plume::RenderFormat::R16G16_FLOAT, 4, 2, false, true, 0};
        case 0x002A2160u:  // D3DDECLTYPE_FLOAT16_4
            return {plume::RenderFormat::R16G16B16A16_FLOAT, 8, 2, false, true, 0};
        case 0x002A2157u:  // D3DDECLTYPE_HEND3N (11_11_10)
        case 0x002A2197u:  // D3DDECLTYPE_HEN3N
            return {plume::RenderFormat::R32G32B32A32_FLOAT, 4, 4, true, true, 8};
        case 0x002A2187u:  // D3DDECLTYPE_DEC3N (signed k_2_10_10_10)
        case 0x002A2196u:  // D3DDECLTYPE_DEC3N (signed k_2_10_10_10)
        case 0x002A2396u:  // D3DDECLTYPE_UDEC3 (unsigned k_2_10_10_10)
            return {plume::RenderFormat::R32G32B32A32_FLOAT, 4, 4, true, true,
                    static_cast<uint8_t>(is_signed ? 5u : 6u)};
        default:
            break;
    }

    // Fallback by low 6-bit GPUVERTEXFORMAT
    switch (gpu_fmt) {
        case 0x06u:  // FMT_8_8_8_8
            return {plume::RenderFormat::R8G8B8A8_UNORM, 4, 4, false, true, 0};
        case 0x07u:  // FMT_2_10_10_10
            return {plume::RenderFormat::R32G32B32A32_FLOAT, 4, 4, true, true,
                    static_cast<uint8_t>(is_signed ? 5u : 6u)};
        case 0x10u:  // FMT_10_11_11 (11-bit X, 11-bit Y, 10-bit Z)
        case 0x15u:
        case 0x17u:
            return {plume::RenderFormat::R32G32B32A32_FLOAT, 4, 4, true, true, 8};
        case 0x11u:  // FMT_11_11_10 (10-bit X, 11-bit Y, 11-bit Z)
        case 0x16u:
            return {plume::RenderFormat::R32G32B32A32_FLOAT, 4, 4, true, true, 7};
        case 0x19u:  // FMT_16_16
            return {plume::RenderFormat::R16G16_SNORM, 4, 2, false, true, 0};
        case 0x1Au:  // FMT_16_16_16_16
            return {plume::RenderFormat::R16G16B16A16_SNORM, 8, 2, false, true, 0};
        case 0x1Fu:  // FMT_16_16_FLOAT
            return {plume::RenderFormat::R16G16_FLOAT, 4, 2, false, true, 0};
        case 0x20u:  // FMT_16_16_16_16_FLOAT
            return {plume::RenderFormat::R16G16B16A16_FLOAT, 8, 2, false, true, 0};
        case 0x22u:  // FMT_32 (FLOAT1)
            return {plume::RenderFormat::R32_FLOAT, 4, 4, false, true, 0};
        case 0x23u:  // FMT_32_32 (FLOAT2)
            return {plume::RenderFormat::R32G32_FLOAT, 8, 4, false, true, 0};
        case 0x24u:  // FMT_32_32_32_FLOAT (FLOAT3)
        case 0x39u:  // FMT_32_32_32_FLOAT (alt encoding 0x2A23B9 & 0x3F = 0x39)
            return {plume::RenderFormat::R32G32B32_FLOAT, 12, 4, false, true, 0};
        case 0x25u:  // FMT_32_32_32_32 (FLOAT4)
        case 0x3Au:  // FMT_32_32_32_32_FLOAT (alt encoding 0x2A21BA & 0x3F = 0x3A)
            return {plume::RenderFormat::R32G32B32A32_FLOAT, 16, 4, false, true, 0};
        default:
            return {plume::RenderFormat::R32G32B32A32_FLOAT, 16, 4, false, false, 0};
    }
}

inline plume::RenderFormat UnpackedVertexFormat(const DecodedVertexFormat& df) {
    switch (df.unpack_kind) {
        case 1:
        case 2:
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
            return plume::RenderFormat::R32G32B32A32_FLOAT;
        case 3:
            return plume::RenderFormat::R32G32_FLOAT;
        default:
            return df.format;
    }
}

inline uint32_t UnpackedVertexByteSize(const DecodedVertexFormat& df) {
    switch (df.unpack_kind) {
        case 1:
        case 2:
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
            return 16u;
        case 3:
            return 8u;
        default:
            return df.byte_size;
    }
}

inline plume::RenderSwizzle DecodeXenosSwizzle(uint32_t s) {
    switch (s & 7u) {
        case 0u: return plume::RenderSwizzle::R;
        case 1u: return plume::RenderSwizzle::G;
        case 2u: return plume::RenderSwizzle::B;
        case 3u: return plume::RenderSwizzle::A;
        case 4u: return plume::RenderSwizzle::ZERO;
        case 5u: return plume::RenderSwizzle::ONE;
        default: return plume::RenderSwizzle::IDENTITY;
    }
}

inline XenosTexFetch DecodeTexFetch(const uint32_t w[6]) {
    XenosTexFetch f{};
    // GPUTEXTURE_FETCH_CONSTANT dword 0..5 (already BE->LE swapped; verified vs Xenia xe_gpu_texture_fetch_t)
    f.tiled = ((w[0] >> 31) & 1u) != 0;
    f.pitch_texels = ((w[0] >> 22) & 0x1FFu) << 5;
    f.sign_x = (w[0] >> 2) & 3u;
    f.sign_y = (w[0] >> 4) & 3u;
    f.sign_z = (w[0] >> 6) & 3u;
    f.sign_w = (w[0] >> 8) & 3u;
    f.data_format = w[1] & 0x3Fu;
    f.endian = (w[1] >> 6) & 3u;
    const uint32_t base_phys = w[1] & 0x1FFFF000u;
    f.guest_va = base_phys ? (0xA0000000u | base_phys) : 0u;
    f.dimension = (w[5] >> 9) & 3u;
    f.packed_mips = ((w[5] >> 11) & 1u) != 0;
    f.border_color = w[5] & 3u;
    const uint32_t mip_phys = w[5] & 0x1FFFF000u;
    f.mip_va = mip_phys ? (0xA0000000u | mip_phys) : 0u;
    if (f.dimension == 2u) {
        f.width = (w[2] & 0x7FFu) + 1u;
        f.height = ((w[2] >> 11) & 0x7FFu) + 1u;
        f.depth = ((w[2] >> 22) & 0x3FFu) + 1u;
    } else {
        f.width = (w[2] & 0x1FFFu) + 1u;
        f.height = ((w[2] >> 13) & 0x1FFFu) + 1u;
        f.depth = (f.dimension == 3u) ? 6u : 1u;
    }
    f.exp_adjust = static_cast<int32_t>(w[3] << 13) >> 26;
    f.mip_filter = (w[3] >> 23) & 3u;
    f.aniso_filter = (w[3] >> 25) & 7u;
    f.mip_min_level = (w[4] >> 2) & 0xFu;
    f.mip_max_level = (w[4] >> 6) & 0xFu;
    f.lod_bias = static_cast<int32_t>(w[4] << 10) >> 22;
    f.swizzle = plume::RenderComponentMapping(
        DecodeXenosSwizzle((w[3] >> 1) & 7u),
        DecodeXenosSwizzle((w[3] >> 4) & 7u),
        DecodeXenosSwizzle((w[3] >> 7) & 7u),
        DecodeXenosSwizzle((w[3] >> 10) & 7u));
    return f;
}

inline plume::RenderFormat ApplyXenosTextureSigns(
    plume::RenderFormat fmt, uint32_t data_format, uint32_t sign_x, uint32_t sign_y, uint32_t sign_z) {
    if ((sign_x == 3u && sign_y == 3u && sign_z == 3u) || data_format == 39u) {
        switch (fmt) {
            case plume::RenderFormat::R8G8B8A8_UNORM: return plume::RenderFormat::R8G8B8A8_UNORM_SRGB;
            case plume::RenderFormat::B8G8R8A8_UNORM: return plume::RenderFormat::B8G8R8A8_UNORM_SRGB;
            case plume::RenderFormat::BC1_UNORM: return plume::RenderFormat::BC1_UNORM_SRGB;
            case plume::RenderFormat::BC2_UNORM: return plume::RenderFormat::BC2_UNORM_SRGB;
            case plume::RenderFormat::BC3_UNORM: return plume::RenderFormat::BC3_UNORM_SRGB;
            default: break;
        }
    } else if (sign_x == 1u) {
        switch (fmt) {
            case plume::RenderFormat::R8_UNORM:          return plume::RenderFormat::R8_SNORM;
            case plume::RenderFormat::R8G8_UNORM:        return plume::RenderFormat::R8G8_SNORM;
            case plume::RenderFormat::R8G8B8A8_UNORM:    return plume::RenderFormat::R8G8B8A8_SNORM;
            case plume::RenderFormat::R16_UNORM:         return plume::RenderFormat::R16_SNORM;
            case plume::RenderFormat::R16G16_UNORM:      return plume::RenderFormat::R16G16_SNORM;
            case plume::RenderFormat::R16G16B16A16_UNORM:return plume::RenderFormat::R16G16B16A16_SNORM;
            case plume::RenderFormat::BC5_UNORM:         return plume::RenderFormat::BC5_SNORM;
            default: break;
        }
    }
    return fmt;
}

inline DecodedTexFormat DecodeTexFormat(uint32_t data_format) {
    switch (data_format) {
        case 2u:   // GPUTEXTUREFORMAT_8
            return {plume::RenderFormat::R8_UNORM, 1, 1, 0, true};
        case 3u:   // GPUTEXTUREFORMAT_1_5_5_5
            return {plume::RenderFormat::B5G5R5A1_UNORM, 1, 2, 1, true};
        case 4u:   // GPUTEXTUREFORMAT_5_6_5
            return {plume::RenderFormat::B5G6R5_UNORM, 1, 2, 1, true};
        case 6u:   // GPUTEXTUREFORMAT_8_8_8_8
        case 14u:  // GPUTEXTUREFORMAT_8_8_8_8_A
        case 39u:  // GPUTEXTUREFORMAT_8_8_8_8_GAMMA
        case 50u:  // GPUTEXTUREFORMAT_8_8_8_8_AS_16_16_16_16
            return {plume::RenderFormat::R8G8B8A8_UNORM, 1, 4, 2, true};
        case 7u:   // GPUTEXTUREFORMAT_2_10_10_10 (unpacked to R8G8B8A8_UNORM on upload)
            return {plume::RenderFormat::R8G8B8A8_UNORM, 1, 4, 2, true};
        case 10u:  // GPUTEXTUREFORMAT_8_8
            return {plume::RenderFormat::R8G8_UNORM, 1, 2, 1, true};
        case 15u:  // GPUTEXTUREFORMAT_4_4_4_4 (unpacked to R8G8B8A8_UNORM on upload)
            return {plume::RenderFormat::R8G8B8A8_UNORM, 1, 2, 1, true};
        case 18u:  // GPUTEXTUREFORMAT_DXT1
        case 44u:  // GPUTEXTUREFORMAT_DXT1_AS_16_16_16_16
            return {plume::RenderFormat::BC1_UNORM, 4, 8, 1, true};
        case 19u:  // GPUTEXTUREFORMAT_DXT2_3
        case 45u:  // GPUTEXTUREFORMAT_DXT2_3_AS_16_16_16_16
            return {plume::RenderFormat::BC2_UNORM, 4, 16, 1, true};
        case 20u:  // GPUTEXTUREFORMAT_DXT4_5
        case 46u:  // GPUTEXTUREFORMAT_DXT4_5_AS_16_16_16_16
            return {plume::RenderFormat::BC3_UNORM, 4, 16, 1, true};
        case 22u:  // GPUTEXTUREFORMAT_24_8 (unpacked to R32_FLOAT on upload)
        case 23u:  // GPUTEXTUREFORMAT_24_8_FLOAT (unpacked to R32_FLOAT on upload)
            return {plume::RenderFormat::R32_FLOAT, 1, 4, 2, true};
        case 24u:  // GPUTEXTUREFORMAT_16
            return {plume::RenderFormat::R16_UNORM, 1, 2, 1, true};
        case 25u:  // GPUTEXTUREFORMAT_16_16
            return {plume::RenderFormat::R16G16_UNORM, 1, 4, 1, true};
        case 26u:  // GPUTEXTUREFORMAT_16_16_16_16
            return {plume::RenderFormat::R16G16B16A16_UNORM, 1, 8, 1, true};
        case 30u:  // GPUTEXTUREFORMAT_16_FLOAT
            return {plume::RenderFormat::R16_FLOAT, 1, 2, 1, true};
        case 31u:  // GPUTEXTUREFORMAT_16_16_FLOAT
            return {plume::RenderFormat::R16G16_FLOAT, 1, 4, 1, true};
        case 32u:  // GPUTEXTUREFORMAT_16_16_16_16_FLOAT
            return {plume::RenderFormat::R16G16B16A16_FLOAT, 1, 8, 1, true};
        case 36u:  // GPUTEXTUREFORMAT_32_FLOAT
            return {plume::RenderFormat::R32_FLOAT, 1, 4, 2, true};
        case 49u:  // GPUTEXTUREFORMAT_DXN
            return {plume::RenderFormat::BC5_UNORM, 4, 16, 1, true};
        default:
            return {plume::RenderFormat::R8G8B8A8_UNORM, 1, 4, 2, false};
    }
}

inline plume::RenderPrimitiveTopology DecodePrimitiveTopology(uint32_t prim_type) {
    switch (prim_type) {
        case 1u: return plume::RenderPrimitiveTopology::POINT_LIST;
        case 2u: return plume::RenderPrimitiveTopology::LINE_LIST;
        case 3u: return plume::RenderPrimitiveTopology::LINE_STRIP;
        case 4u: return plume::RenderPrimitiveTopology::TRIANGLE_LIST;
        case 5u: return plume::RenderPrimitiveTopology::TRIANGLE_LIST;  // TRIANGLEFAN expanded to list
        case 6u: return plume::RenderPrimitiveTopology::TRIANGLE_STRIP;
        case 8u: return plume::RenderPrimitiveTopology::TRIANGLE_LIST;  // RECTLIST expanded to list
        case 13u: return plume::RenderPrimitiveTopology::TRIANGLE_LIST; // QUADLIST expanded to list
        default: return plume::RenderPrimitiveTopology::TRIANGLE_LIST;
    }
}

}  // namespace n09::xenos
