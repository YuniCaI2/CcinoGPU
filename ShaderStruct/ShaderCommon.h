#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace Ccino {
    inline constexpr char kVariantDefaultName[] = "defaultVariant"; //这里是因为模板无法接受非定长的字符串

    enum class ShaderType {
        Compute,
        Vertex,
        Fragment
    };

    NLOHMANN_JSON_SERIALIZE_ENUM_STRICT(ShaderType, {
        {ShaderType::Compute,  "Compute"},
        {ShaderType::Vertex,   "Vertex"},
        {ShaderType::Fragment, "Fragment"},
    })

    enum class PassType {
        Compute,
        Graphics
    };

    NLOHMANN_JSON_SERIALIZE_ENUM_STRICT(PassType, {
        {PassType::Compute,  "Compute"},
        {PassType::Graphics,   "Graphics"},
    })

    struct ThreadGroupSize {
        uint32_t x = 1;
        uint32_t y = 1;
        uint32_t z = 1;

        constexpr bool operator==(const ThreadGroupSize&) const = default;
    };
    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ThreadGroupSize, x, y, z)

    struct WorkGroupSize {
        uint32_t x = 1;
        uint32_t y = 1;
        uint32_t z = 1;

        constexpr bool operator==(const WorkGroupSize&) const = default;
    };
    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(WorkGroupSize, x, y, z)

    // C++20 结构化字符串包装，支持作为非类型模板参数 (NTTP)，如 AddPass<"MyPass">
    template <std::size_t N>
    struct FixedString {
        char data[N]{};

        constexpr FixedString(const char (&str)[N]) {
            std::copy_n(str, N, data);
        }

        constexpr std::string_view View() const {
            return std::string_view(data, N - 1);
        }

        std::string Str() const {
            return std::string(data, N - 1);
        }
    };

    inline std::string MakeVariantShaderKey(const std::string& passName, std::string_view variantName) {
        if (variantName.empty() || variantName == kVariantDefaultName) {
            return passName;
        }
        return passName + "_" + std::string(variantName);
    }
}
