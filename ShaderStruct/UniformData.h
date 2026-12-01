#pragma once
#include <glm/glm.hpp> //Utils/CcinoType.h 中的Vec / Mat 都是glm 类型的别名
#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Ccino {
    enum class UniformDataType {
        //Resource
        Buffer,                //Buffer 全使用 BDA (uint64_t)
        SampledImage,          //全局 DescriptorSet 中的数组索引 (uint32_t)
        StorageImage,          //全局 DescriptorSet 中的数组索引 (uint32_t)
        Sampler,               //全局 DescriptorSet 中的数组索引 (uint32_t)
        AccelerationStructure, //TLAS BDA (uint64_t)

        //Param (scalar 布局下仅 bool / bvec 需要 CPU 1B -> GPU 4B 展开, 其余值类型与自定义结构体均直接 memcpy)
        Bool,                  //bool / bvec2/3/4, 分量数由 UniformTypeInfo::size / 4 决定
        Param,                 //标量 / 向量 / 矩阵 / 自定义结构体, 大小与对齐由 UniformTypeInfo 决定
    };

    NLOHMANN_JSON_SERIALIZE_ENUM_STRICT(UniformDataType, {
        {UniformDataType::Buffer,                "Buffer"},
        {UniformDataType::SampledImage,          "SampledImage"},
        {UniformDataType::StorageImage,          "StorageImage"},
        {UniformDataType::Sampler,               "Sampler"},
        {UniformDataType::AccelerationStructure, "AccelerationStructure"},
        {UniformDataType::Bool,                  "Bool"},
        {UniformDataType::Param,                 "Param"},
    })

    //单个Uniform 成员在 scalar 布局下的大小与对齐信息
    struct UniformTypeInfo {
        uint32_t size = 0;      //成员在 Buffer 中占用的数据字节数 (struct 不含尾部填充)
        uint32_t alignment = 0; //基础标量对齐 (4 或 8)

        constexpr bool operator==(const UniformTypeInfo&) const = default;
    };
    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(UniformTypeInfo, size, alignment)

    constexpr uint32_t AlignUp(uint32_t value, uint32_t alignment) {
        return (value + alignment - 1) / alignment * alignment;
    }

    //GLSL scalar 布局下数组元素步长: 单个元素大小向上取整到元素标量对齐
    constexpr uint32_t GetScalarArrayStride(const UniformTypeInfo& info) {
        return AlignUp(info.size, info.alignment);
    }

    namespace detail {
        template<typename T>
        struct GlmTypeTraits {
            static constexpr bool isGlm = false;
            static constexpr bool isBoolVec = false;
        };

        template<glm::length_t L, typename S, glm::qualifier Q>
        struct GlmTypeTraits<glm::vec<L, S, Q>> {
            static constexpr bool isGlm = true;
            static constexpr bool isBoolVec = std::is_same_v<S, bool>;
            static constexpr uint32_t scalarSize = isBoolVec ? 4u : static_cast<uint32_t>(sizeof(S));
            static constexpr bool supportedScalar = isBoolVec ||
                std::is_same_v<S, int32_t> || std::is_same_v<S, uint32_t> ||
                std::is_same_v<S, int64_t> || std::is_same_v<S, uint64_t> ||
                std::is_same_v<S, float> || std::is_same_v<S, double>;
            static constexpr UniformTypeInfo info{static_cast<uint32_t>(L) * scalarSize, scalarSize};
        };

        template<glm::length_t C, glm::length_t R, typename S, glm::qualifier Q>
        struct GlmTypeTraits<glm::mat<C, R, S, Q>> {
            static constexpr bool isGlm = true;
            static constexpr bool isBoolVec = false;
            static constexpr uint32_t scalarSize = static_cast<uint32_t>(sizeof(S));
            static constexpr bool supportedScalar = std::is_same_v<S, float> || std::is_same_v<S, double>;
            static constexpr UniformTypeInfo info{static_cast<uint32_t>(C * R) * scalarSize, scalarSize};
        };
    }

    //根据 C++ 类型推导 UniformDataType (用于手写 RHI 绑定 / 构造布局)
    template<typename T>
    constexpr UniformDataType UniformDataTypeOf() {
        using U = std::remove_cvref_t<T>;
        if constexpr (std::is_same_v<U, bool> || detail::GlmTypeTraits<U>::isBoolVec) {
            return UniformDataType::Bool;
        } else if constexpr (detail::GlmTypeTraits<U>::isGlm) {
            static_assert(detail::GlmTypeTraits<U>::supportedScalar, "Unsupported GLM scalar type for uniform param");
            return UniformDataType::Param;
        } else if constexpr (std::is_same_v<U, int32_t> || std::is_same_v<U, uint32_t> ||
                             std::is_same_v<U, int64_t> || std::is_same_v<U, uint64_t> ||
                             std::is_same_v<U, float> || std::is_same_v<U, double>) {
            return UniformDataType::Param;
        } else {
            static_assert(std::is_class_v<U> && std::is_trivially_copyable_v<U>,
                "Type is not a supported uniform param type");
            return UniformDataType::Param;
        }
    }

    //根据 C++ 类型推导 GLSL scalar 下的默认 UniformTypeInfo (带尾部填充的结构体请显式传入 UniformTypeInfo)
    template<typename T>
    constexpr UniformTypeInfo UniformTypeInfoOf() {
        using U = std::remove_cvref_t<T>;
        if constexpr (std::is_same_v<U, bool>) {
            return {4u, 4u};
        } else if constexpr (detail::GlmTypeTraits<U>::isGlm) {
            static_assert(detail::GlmTypeTraits<U>::supportedScalar, "Unsupported GLM scalar type for uniform param");
            return detail::GlmTypeTraits<U>::info;
        } else if constexpr (std::is_same_v<U, int32_t> || std::is_same_v<U, uint32_t> || std::is_same_v<U, float>) {
            return {4u, 4u};
        } else if constexpr (std::is_same_v<U, int64_t> || std::is_same_v<U, uint64_t> || std::is_same_v<U, double>) {
            return {8u, 8u};
        } else {
            static_assert(std::is_class_v<U> && std::is_trivially_copyable_v<U>,
                "Type is not a supported uniform param type");
            return {static_cast<uint32_t>(sizeof(U)), static_cast<uint32_t>(alignof(U))};
        }
    }

    //资源类型具有固定大小/对齐; Bool / Param 必须由反射或调用方提供 UniformTypeInfo
    constexpr UniformTypeInfo GetUniformTypeInfo(UniformDataType type) {
        switch (type) {
            case UniformDataType::Buffer:
            case UniformDataType::AccelerationStructure:
                return {8u, 8u};
            case UniformDataType::SampledImage:
            case UniformDataType::StorageImage:
            case UniformDataType::Sampler:
                return {4u, 4u};
            case UniformDataType::Bool:
            case UniformDataType::Param:
                throw std::invalid_argument("Bool/Param requires explicit UniformTypeInfo");
        }
        throw std::invalid_argument("Unknown UniformDataType");
    }

    constexpr UniformTypeInfo ResolveUniformTypeInfo(UniformDataType type, const UniformTypeInfo& explicitInfo) {
        if (explicitInfo.size > 0 && explicitInfo.alignment > 0) {
            return explicitInfo;
        }
        if (explicitInfo.size != 0 || explicitInfo.alignment != 0) {
            throw std::invalid_argument("UniformTypeInfo must specify both non-zero size and alignment");
        }
        return GetUniformTypeInfo(type);
    }

    struct UniformData {
        std::string name;
        UniformDataType dataType;
        uint32_t dimension = 1;
        UniformTypeInfo uniformTypeInfo{}; //反射阶段直接填入 (scalar 布局); 资源类型留空时自动推导

        //手写 RHI 布局时的便捷构造器 (自动填充 Bool/Param 的 dataType 与 scalar UniformTypeInfo)
        template<typename T>
        static UniformData Param(std::string fieldName, uint32_t dim = 1, UniformTypeInfo explicitInfo = {}) {
            const UniformTypeInfo info = (explicitInfo.size > 0 && explicitInfo.alignment > 0)
                ? explicitInfo
                : UniformTypeInfoOf<T>();
            return UniformData{std::move(fieldName), UniformDataTypeOf<T>(), dim, info};
        }

        bool operator==(const UniformData&) const = default;
    };

    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(UniformData, name, dataType, dimension, uniformTypeInfo)

    //字段顺序就是UniformBuffer 中成员的顺序, 对应Shader 里 UniformData 结构体(scalar) 的成员声明顺序
    using DescriptorSlotLayout = std::vector<UniformData>;

    struct UniformOffset {
        uint32_t offset = 0;
        UniformDataType uniformDataType;
        uint32_t dimension = 1;
        UniformTypeInfo uniformTypeInfo{};

        bool operator==(const UniformOffset&) const = default;
    };
    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(UniformOffset, offset, uniformDataType, dimension, uniformTypeInfo)

    //SampledImage / StorageImage / Sampler 存的是全局DescriptorSet 中的数组索引, 可以直接用 uint32_t (Param) 传入
    constexpr bool IsParamCompatible(UniformDataType paramType, UniformDataType layoutType) {
        if (paramType == layoutType) {
            return true;
        }
        return paramType == UniformDataType::Param &&
            (layoutType == UniformDataType::SampledImage || layoutType == UniformDataType::StorageImage ||
             layoutType == UniformDataType::Sampler);
    }

    //把一个Param 按 scalar 布局写入dst; 仅 bool / bvec (C++ 1字节 -> GLSL 4字节) 单独展开, 其余按 copySize 直接 memcpy
    template<typename T>
    void WriteParam(char* dst, const T& value, uint32_t copySize = static_cast<uint32_t>(sizeof(T))) {
        using U = std::remove_cvref_t<T>;
        if constexpr (std::is_same_v<U, bool>) {
            const uint32_t v = value ? 1u : 0u;
            std::memcpy(dst, &v, sizeof(v));
        } else if constexpr (detail::GlmTypeTraits<U>::isBoolVec) {
            for (glm::length_t i = 0; i < U::length(); ++i) {
                const uint32_t v = value[i] ? 1u : 0u;
                std::memcpy(dst + i * sizeof(uint32_t), &v, sizeof(v));
            }
        } else {
            std::memcpy(dst, &value, copySize);
        }
    }

    inline void WriteParam(char* dst, UniformDataType type, const UniformTypeInfo& info, const void* src) {
        const UniformTypeInfo resolved = ResolveUniformTypeInfo(type, info);
        if (type == UniformDataType::Bool) {
            const uint32_t count = resolved.size / sizeof(uint32_t);
            const auto* bools = static_cast<const bool*>(src);
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t v = bools[i] ? 1u : 0u;
                std::memcpy(dst + i * sizeof(uint32_t), &v, sizeof(v));
            }
        } else {
            std::memcpy(dst, src, resolved.size);
        }
    }
}
