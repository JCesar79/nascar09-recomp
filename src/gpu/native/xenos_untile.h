#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

namespace n09::xenos {

// Exact Xbox 360 Xenos 2D macro/micro tiled block/texel address calculation.
inline uint32_t XGAddress2DTiledOffset(uint32_t x, uint32_t y, uint32_t width_blocks, uint32_t bytes_per_block) {
    const uint32_t aligned_width = (width_blocks + 31u) & ~31u;
    const uint32_t log_bpp = (bytes_per_block >> 2u) + ((bytes_per_block >> 1u) >> (bytes_per_block >> 2u));
    const uint32_t macro = ((x >> 5u) + (y >> 5u) * (aligned_width >> 5u)) << (log_bpp + 7u);
    const uint32_t micro = (((x & 7u) + ((y & 6u) << 2u)) << log_bpp);
    const uint32_t offset = macro + ((micro & ~15u) << 1u) + (micro & 15u) +
                            ((y & 8u) << (3u + log_bpp)) + ((y & 1u) << 4u);
    return (((offset & ~511u) << 3u) + ((offset & 448u) << 2u) + (offset & 63u) +
            ((y & 16u) << 7u) + (((((y & 8u) >> 2u) + (x >> 3u)) & 3u) << 6u)) >> log_bpp;
}

inline void SwapBlockEndian(uint8_t* dst, const uint8_t* src, uint32_t bytes, uint32_t endian) {
    if (endian == 1u) {  // GPUENDIAN_8IN16
        for (uint32_t i = 0; i + 1u < bytes; i += 2u) {
            dst[i + 0u] = src[i + 1u];
            dst[i + 1u] = src[i + 0u];
        }
        if (bytes & 1u) dst[bytes - 1u] = src[bytes - 1u];
    } else if (endian == 2u) {  // GPUENDIAN_8IN32
        for (uint32_t i = 0; i + 3u < bytes; i += 4u) {
            dst[i + 0u] = src[i + 3u];
            dst[i + 1u] = src[i + 2u];
            dst[i + 2u] = src[i + 1u];
            dst[i + 3u] = src[i + 0u];
        }
    } else if (endian == 3u) {  // GPUENDIAN_16IN32
        for (uint32_t i = 0; i + 3u < bytes; i += 4u) {
            dst[i + 0u] = src[i + 2u];
            dst[i + 1u] = src[i + 3u];
            dst[i + 2u] = src[i + 0u];
            dst[i + 3u] = src[i + 1u];
        }
    } else {  // GPUENDIAN_NONE
        std::memcpy(dst, src, bytes);
    }
}

inline uint32_t NextPow2(uint32_t v) {
    if (v <= 1u) return 1u;
    --v;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    return v + 1u;
}

inline uint32_t Log2Ceil(uint32_t v) {
    uint32_t r = 0;
    uint32_t p = 1;
    while (p < v && r < 31u) {
        p <<= 1;
        ++r;
    }
    return r;
}

inline uint32_t Log2Floor(uint32_t v) {
    uint32_t r = 0;
    while (v > 1u) {
        v >>= 1;
        ++r;
    }
    return r;
}

// Exact Xenia texture_util::GetPackedMipOffset for 2D/Cube textures.
inline bool GetPackedMipOffset2D(
    uint32_t base_width, uint32_t base_height, uint32_t block_size, uint32_t mip,
    uint32_t& out_x_blocks, uint32_t& out_y_blocks) {
    const uint32_t log2_w = Log2Ceil(base_width);
    const uint32_t log2_h = Log2Ceil(base_height);
    const uint32_t log2_min = (log2_w < log2_h) ? log2_w : log2_h;
    if (log2_min > 4u + mip) {
        out_x_blocks = 0u;
        out_y_blocks = 0u;
        return false;
    }
    const uint32_t packed_mip_base = (log2_min > 4u) ? (log2_min - 4u) : 0u;
    const uint32_t packed_mip = mip - packed_mip_base;
    uint32_t x_tex = 0u, y_tex = 0u;
    if (packed_mip < 3u) {
        if (log2_w > log2_h) {
            x_tex = 0u;
            y_tex = 16u >> packed_mip;
        } else {
            x_tex = 16u >> packed_mip;
            y_tex = 0u;
        }
    } else {
        if (log2_w > log2_h) {
            x_tex = (1u << (log2_w - packed_mip_base)) >> (packed_mip - 2u);
            y_tex = 0u;
        } else {
            x_tex = 0u;
            y_tex = (1u << (log2_h - packed_mip_base)) >> (packed_mip - 2u);
        }
    }
    out_x_blocks = x_tex / block_size;
    out_y_blocks = y_tex / block_size;
    return true;
}

inline void UntileAndSwap2DOffset(
    const uint8_t* src,
    size_t src_bytes_limit,
    uint8_t* dst,
    uint32_t dst_row_pitch_bytes,
    uint32_t width_blocks,
    uint32_t height_blocks,
    uint32_t src_pitch_blocks,
    uint32_t bytes_per_block,
    bool tiled,
    uint32_t endian,
    uint32_t src_x_offset_blocks,
    uint32_t src_y_offset_blocks) {
    if (!src || !dst || width_blocks == 0 || height_blocks == 0 || bytes_per_block == 0) return;
    if (src_pitch_blocks < width_blocks + src_x_offset_blocks) {
        src_pitch_blocks = width_blocks + src_x_offset_blocks;
    }

    if (!tiled) {
        const uint32_t copy_row_bytes = width_blocks * bytes_per_block;
        const uint32_t src_row_pitch = src_pitch_blocks * bytes_per_block;
        const uint32_t src_x_bytes = src_x_offset_blocks * bytes_per_block;
        for (uint32_t y = 0; y < height_blocks; ++y) {
            const size_t src_off = static_cast<size_t>(y + src_y_offset_blocks) * src_row_pitch + src_x_bytes;
            if (src_off + copy_row_bytes > src_bytes_limit) break;
            SwapBlockEndian(dst + static_cast<size_t>(y) * dst_row_pitch_bytes,
                            src + src_off, copy_row_bytes, endian);
        }
        return;
    }

    for (uint32_t by = 0; by < height_blocks; ++by) {
        uint8_t* dst_row = dst + static_cast<size_t>(by) * dst_row_pitch_bytes;
        for (uint32_t bx = 0; bx < width_blocks; ++bx) {
            const uint32_t idx = XGAddress2DTiledOffset(
                bx + src_x_offset_blocks, by + src_y_offset_blocks, src_pitch_blocks, bytes_per_block);
            const size_t src_off = static_cast<size_t>(idx) * bytes_per_block;
            uint8_t* d = dst_row + static_cast<size_t>(bx) * bytes_per_block;
            if (src_off + bytes_per_block <= src_bytes_limit) {
                SwapBlockEndian(d, src + src_off, bytes_per_block, endian);
            } else {
                std::memset(d, 0, bytes_per_block);
            }
        }
    }
}

inline void UntileAndSwap2D(
    const uint8_t* src,
    size_t src_bytes_limit,
    uint8_t* dst,
    uint32_t dst_row_pitch_bytes,
    uint32_t width_blocks,
    uint32_t height_blocks,
    uint32_t src_pitch_blocks,
    uint32_t bytes_per_block,
    bool tiled,
    uint32_t endian) {
    UntileAndSwap2DOffset(src, src_bytes_limit, dst, dst_row_pitch_bytes,
                          width_blocks, height_blocks, src_pitch_blocks,
                          bytes_per_block, tiled, endian, 0u, 0u);
}

// Exact Xbox 360 Xenos 3D macro/micro tiled block/texel address calculation
// (matches Xenia xe::gpu::texture_address::Tiled3D: 32x16x4 macro-tile, 32x32x4 storage alignment).
inline uint32_t XGAddress3DTiledOffset(
    uint32_t x, uint32_t y, uint32_t z,
    uint32_t width_blocks, uint32_t height_blocks, uint32_t bytes_per_block) {
    const uint32_t pitch_aligned = (width_blocks + 31u) & ~31u;
    const uint32_t height_aligned = (height_blocks + 31u) & ~31u;
    const uint32_t log_bpp = (bytes_per_block >> 2u) + ((bytes_per_block >> 1u) >> (bytes_per_block >> 2u));
    const uint32_t outer_blocks =
        ((((z >> 2u) * (height_aligned >> 4u) + (y >> 4u)) * (pitch_aligned >> 5u)) +
         (x >> 5u)) << 7u;
    const uint32_t inner_blocks =
        ((z & 3u) << 5u) | (((y >> 1u) & 3u) << 3u) | (x & 7u);
    const uint64_t outer_inner_bytes =
        static_cast<uint64_t>(outer_blocks | inner_blocks) << log_bpp;
    const uint32_t bank = ((y >> 3u) ^ (z >> 2u)) & 1u;
    const uint32_t pipe = ((x >> 3u) & 3u) ^ (bank << 1u);
    const uint32_t y_lsb = y & 1u;
    const uint64_t byte_off =
        static_cast<uint64_t>((y_lsb << 4u) | (pipe << 6u) | (bank << 11u)) |
        (outer_inner_bytes & 0xFu) |
        (((outer_inner_bytes >> 4u) & 1u) << 5u) |
        (((outer_inner_bytes >> 5u) & 7u) << 8u) |
        ((outer_inner_bytes >> 8u) << 12u);
    return static_cast<uint32_t>(byte_off >> log_bpp);
}

inline void UntileAndSwap3D(
    const uint8_t* src,
    size_t src_bytes_limit,
    uint8_t* dst,
    uint32_t dst_row_pitch_bytes,
    uint32_t dst_slice_pitch_bytes,
    uint32_t width_blocks,
    uint32_t height_blocks,
    uint32_t depth,
    uint32_t src_pitch_blocks,
    uint32_t bytes_per_block,
    bool tiled,
    uint32_t endian) {
    if (!src || !dst || width_blocks == 0 || height_blocks == 0 || depth == 0 || bytes_per_block == 0) return;
    if (src_pitch_blocks < width_blocks) src_pitch_blocks = width_blocks;

    if (!tiled) {
        const uint32_t copy_row_bytes = width_blocks * bytes_per_block;
        const uint32_t src_row_pitch = src_pitch_blocks * bytes_per_block;
        const size_t src_slice_pitch = static_cast<size_t>(src_row_pitch) * height_blocks;
        for (uint32_t z = 0; z < depth; ++z) {
            uint8_t* dst_slice = dst + static_cast<size_t>(z) * dst_slice_pitch_bytes;
            for (uint32_t y = 0; y < height_blocks; ++y) {
                const size_t src_off = static_cast<size_t>(z) * src_slice_pitch + static_cast<size_t>(y) * src_row_pitch;
                uint8_t* d = dst_slice + static_cast<size_t>(y) * dst_row_pitch_bytes;
                if (src_off + copy_row_bytes <= src_bytes_limit) {
                    SwapBlockEndian(d, src + src_off, copy_row_bytes, endian);
                } else {
                    std::memset(d, 0, copy_row_bytes);
                }
            }
        }
        return;
    }

    for (uint32_t bz = 0; bz < depth; ++bz) {
        uint8_t* dst_slice = dst + static_cast<size_t>(bz) * dst_slice_pitch_bytes;
        for (uint32_t by = 0; by < height_blocks; ++by) {
            uint8_t* dst_row = dst_slice + static_cast<size_t>(by) * dst_row_pitch_bytes;
            for (uint32_t bx = 0; bx < width_blocks; ++bx) {
                const uint32_t idx = XGAddress3DTiledOffset(bx, by, bz, src_pitch_blocks, height_blocks, bytes_per_block);
                const size_t src_off = static_cast<size_t>(idx) * bytes_per_block;
                uint8_t* d = dst_row + static_cast<size_t>(bx) * bytes_per_block;
                if (src_off + bytes_per_block <= src_bytes_limit) {
                    SwapBlockEndian(d, src + src_off, bytes_per_block, endian);
                } else {
                    std::memset(d, 0, bytes_per_block);
                }
            }
        }
    }
}

// Inverse of UntileAndSwap2D for 32-bit float R-channel CPU readback (e.g., Adaptive HDR luminance).
// src_bpp is 4 (R32_FLOAT) or 8 (R32G32_FLOAT, reading the R float at offset 0).
// Returns the arithmetic mean of finite non-negative R values written (for diagnostics).
inline double TileAndSwap2DR32F(
    const uint8_t* src_linear,
    uint32_t src_row_pitch_bytes,
    uint32_t src_bpp,
    uint8_t* dst_guest,
    size_t dst_bytes_limit,
    uint32_t width,
    uint32_t height,
    uint32_t dst_pitch_texels,
    bool tiled,
    uint32_t endian) {
    const uint32_t pitch = (dst_pitch_texels >= width) ? dst_pitch_texels : width;
    double sum = 0.0;
    uint64_t count = 0;
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* src_row = src_linear + static_cast<size_t>(y) * src_row_pitch_bytes;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* src_px = src_row + static_cast<size_t>(x) * src_bpp;
            float val = 0.0f;
            std::memcpy(&val, src_px, 4u);
            if (std::isfinite(val) && val >= 0.0f) {
                sum += static_cast<double>(val);
                ++count;
            }
            const uint32_t dst_idx = tiled ? XGAddress2DTiledOffset(x, y, pitch, 4u) : (y * pitch + x);
            const size_t dst_off = static_cast<size_t>(dst_idx) * 4u;
            if (dst_off + 4u <= dst_bytes_limit) {
                SwapBlockEndian(dst_guest + dst_off, src_px, 4u, endian);
            }
        }
    }
    return count ? (sum / static_cast<double>(count)) : 0.0;
}

}  // namespace n09::xenos
