#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>

namespace Ccino::Detail {

    template<typename T>
    inline uint64_t HashOne(const T& v) noexcept {
        using U = std::remove_cvref_t<T>;
        if constexpr (std::is_integral_v<U> || std::is_enum_v<U>) {
            return static_cast<uint64_t>(v);
        } else {
            return static_cast<uint64_t>(std::hash<U>{}(v));
        }
    }

    inline uint64_t HashCombineValue(uint64_t seed, uint64_t value) noexcept {
        return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
    }

    template<typename First, typename... Others>
    inline size_t HashAll(const First& first, const Others&... others) noexcept {
        auto seed = HashOne(first);
        ((seed = HashCombineValue(seed, HashOne(others))), ...);
        return static_cast<size_t>(seed);
    }

    template<auto... Members>
    struct MemberHash {
        template<typename StructName>
        size_t operator()(const StructName& structName) const noexcept {
            return HashAll((structName.*Members)...);
        }
    };
}
