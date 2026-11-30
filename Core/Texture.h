#pragma once
#include <concepts>
namespace Ccino {
    enum class TextureFormat {
        RGBA8_UNorm,
        RGBA8_sRGB,
        RGBA16_Float,
        R32_Float,
        D32_Float,
    };

    //采样、存储、附件和传输可以组合。Cube 是图像形状，不放在这里。
    enum class TextureUsage : uint32_t {
        Sampled         = 1u << 0,
        Storage         = 1u << 1,
        ColorAttachment = 1u << 2,
        DepthAttachment = 1u << 3,
        TransferSrc     = 1u << 4,
        TransferDst     = 1u << 5,
    };

    constexpr TextureUsage operator|(TextureUsage lhs, TextureUsage rhs) {
        return static_cast<TextureUsage>(static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
    }

    constexpr TextureUsage operator&(TextureUsage lhs, TextureUsage rhs) {
        return static_cast<TextureUsage>(static_cast<uint32_t>(lhs) & static_cast<uint32_t>(rhs));
    }

    constexpr bool HasTextureUsage(TextureUsage usage, TextureUsage bit) {
        return (static_cast<uint32_t>(usage) & static_cast<uint32_t>(bit)) != 0;
    }
}
