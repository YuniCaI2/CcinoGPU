#pragma once

#include "ShaderStruct/ShaderCommon.h"
#include <glm/glm.hpp>

#include <utility>
#include <array>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace Ccino {
    class ASViewer;

    //常规应用
    template<typename T, size_t N>
    using Array = std::array<T, N>;

    //GLM Packed
    using Vec2 = glm::vec2;
    using Vec3 = glm::vec3;
    using Vec4 = glm::vec4;

    using DVec2 = glm::dvec2;
    using DVec3 = glm::dvec3;
    using DVec4 = glm::dvec4;

    using IVec2 = glm::ivec2;
    using IVec3 = glm::ivec3;
    using IVec4 = glm::ivec4;

    using UVec2 = glm::uvec2;
    using UVec3 = glm::uvec3;
    using UVec4 = glm::uvec4;

    using BVec2 = glm::bvec2;
    using BVec3 = glm::bvec3;
    using BVec4 = glm::bvec4;

    using Mat2 = glm::mat2;
    using Mat3 = glm::mat3;
    using Mat4 = glm::mat4;

    using Mat2x2 = glm::mat2x2;
    using Mat2x3 = glm::mat2x3;
    using Mat2x4 = glm::mat2x4;
    using Mat3x2 = glm::mat3x2;
    using Mat3x3 = glm::mat3x3;
    using Mat3x4 = glm::mat3x4;
    using Mat4x2 = glm::mat4x2;
    using Mat4x3 = glm::mat4x3;
    using Mat4x4 = glm::mat4x4;

    using DMat2 = glm::dmat2;
    using DMat3 = glm::dmat3;
    using DMat4 = glm::dmat4;

    using DMat2x2 = glm::dmat2x2;
    using DMat2x3 = glm::dmat2x3;
    using DMat2x4 = glm::dmat2x4;
    using DMat3x2 = glm::dmat3x2;
    using DMat3x3 = glm::dmat3x3;
    using DMat3x4 = glm::dmat3x4;
    using DMat4x2 = glm::dmat4x2;
    using DMat4x3 = glm::dmat4x3;
    using DMat4x4 = glm::dmat4x4;


    // 内建全局变量 (与下方 GLSLBuiltinVarMap 一一对应)
    // 1. Compute Shader 内建变量 (in)
    inline constexpr UVec3    ComputeNumWorkGroups{};        // gl_NumWorkGroups
    inline constexpr UVec3    ComputeWorkGroupSize{};        // gl_WorkGroupSize
    inline constexpr UVec3    ComputeWorkGroupID{};          // gl_WorkGroupID
    inline constexpr UVec3    ComputeLocalID{};              // gl_LocalInvocationID
    inline constexpr UVec3    ComputeLocalInvocationID{};    // gl_LocalInvocationID
    inline constexpr UVec3    ComputeGlobalID{};             // gl_GlobalInvocationID
    inline constexpr UVec3    ComputeGlobalInvocationID{};   // gl_GlobalInvocationID
    inline constexpr uint32_t ComputeLocalIndex{};           // gl_LocalInvocationIndex
    inline constexpr uint32_t ComputeLocalInvocationIndex{}; // gl_LocalInvocationIndex

    // 2. Subgroup (Warp / Wave) 内建变量 (in)
    inline constexpr uint32_t NumSubgroups{};                // gl_NumSubgroups
    inline constexpr uint32_t SubgroupID{};                  // gl_SubgroupID
    inline constexpr uint32_t SubgroupSize{};                // gl_SubgroupSize
    inline constexpr uint32_t SubgroupInvocationID{};        // gl_SubgroupInvocationID
    inline constexpr UVec4    SubgroupEqMask{};              // gl_SubgroupEqMask
    inline constexpr UVec4    SubgroupGeMask{};              // gl_SubgroupGeMask
    inline constexpr UVec4    SubgroupGtMask{};              // gl_SubgroupGtMask
    inline constexpr UVec4    SubgroupLeMask{};              // gl_SubgroupLeMask
    inline constexpr UVec4    SubgroupLtMask{};              // gl_SubgroupLtMask

    // 3. Vertex Shader 内建变量 (in / out)
    inline constexpr int32_t  VertexIndex{};                 // in  gl_VertexIndex
    inline constexpr int32_t  InstanceIndex{};               // in  gl_InstanceIndex
    inline Vec4               Position{};                    // out gl_Position (可写，不加 constexpr)
    inline float              PointSize{};                   // out gl_PointSize (可写，不加 constexpr)

    // 4. Fragment Shader 内建变量 (in / out)
    inline constexpr Vec4     FragCoord{};                   // in  gl_FragCoord
    inline constexpr bool     FrontFacing{};                 // in  gl_FrontFacing
    inline constexpr Vec2     PointCoord{};                  // in  gl_PointCoord
    inline float              FragDepth{};                   // out gl_FragDepth (可写，不加 constexpr)
    inline constexpr bool     HelperInvocation{};            // in  gl_HelperInvocation

    // 5. 光线查询内建常量 (GL_EXT_ray_query) //TODO: 使用enum 优化输入体验，当前全局常量不是很优雅
    inline constexpr uint32_t RayFlagsNoneEXT = 0U;
    inline constexpr uint32_t RayFlagsOpaqueEXT = 1U;
    inline constexpr uint32_t RayFlagsNoOpaqueEXT = 2U;
    inline constexpr uint32_t RayFlagsTerminateOnFirstHitEXT = 4U;
    inline constexpr uint32_t RayFlagsSkipClosestHitShaderEXT = 8U;
    inline constexpr uint32_t RayFlagsCullBackFacingTrianglesEXT = 16U;
    inline constexpr uint32_t RayFlagsCullFrontFacingTrianglesEXT = 32U;
    inline constexpr uint32_t RayFlagsCullOpaqueEXT = 64U;
    inline constexpr uint32_t RayFlagsCullNoOpaqueEXT = 128U;
    inline constexpr uint32_t RayFlagsSkipTrianglesEXT = 256U;
    inline constexpr uint32_t RayFlagsSkipAABBEXT = 512U;

    inline constexpr uint32_t RayQueryCandidateIntersectionEXT = 0U;
    inline constexpr uint32_t RayQueryCommittedIntersectionEXT = 1U;
    inline constexpr uint32_t RayQueryCommittedIntersectionNoneEXT = 0U;
    inline constexpr uint32_t RayQueryCommittedIntersectionTriangleEXT = 1U;
    inline constexpr uint32_t RayQueryCommittedIntersectionGeneratedEXT = 2U;
    inline constexpr uint32_t RayQueryCandidateIntersectionTriangleEXT = 0U;
    inline constexpr uint32_t RayQueryCandidateIntersectionAABBEXT = 1U;

    // 1. 角度与三角函数 (Angle and Trigonometry Functions)
    template <typename... Args>
    constexpr decltype(auto) Radians(Args&&... args) {
        return glm::radians(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Degrees(Args&&... args) {
        return glm::degrees(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Sin(Args&&... args) {
        return glm::sin(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Cos(Args&&... args) {
        return glm::cos(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Tan(Args&&... args) {
        return glm::tan(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Asin(Args&&... args) {
        return glm::asin(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Acos(Args&&... args) {
        return glm::acos(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Atan(Args&&... args) {
        return glm::atan(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Sinh(Args&&... args) {
        return glm::sinh(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Cosh(Args&&... args) {
        return glm::cosh(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Tanh(Args&&... args) {
        return glm::tanh(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Asinh(Args&&... args) {
        return glm::asinh(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Acosh(Args&&... args) {
        return glm::acosh(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Atanh(Args&&... args) {
        return glm::atanh(std::forward<Args>(args)...);
    }

    // 2. 指数函数 (Exponential Functions)
    template <typename... Args>
    constexpr decltype(auto) Pow(Args&&... args) {
        return glm::pow(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Exp(Args&&... args) {
        return glm::exp(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Log(Args&&... args) {
        return glm::log(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Exp2(Args&&... args) {
        return glm::exp2(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Log2(Args&&... args) {
        return glm::log2(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Sqrt(Args&&... args) {
        return glm::sqrt(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) InverseSqrt(Args&&... args) {
        return glm::inversesqrt(std::forward<Args>(args)...);
    }

    // 3. 常用函数 (Common Functions)
    template <typename... Args>
    constexpr decltype(auto) Abs(Args&&... args) {
        return glm::abs(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Sign(Args&&... args) {
        return glm::sign(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Floor(Args&&... args) {
        return glm::floor(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Trunc(Args&&... args) {
        return glm::trunc(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Round(Args&&... args) {
        return glm::round(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) RoundEven(Args&&... args) {
        return glm::roundEven(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Ceil(Args&&... args) {
        return glm::ceil(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Fract(Args&&... args) {
        return glm::fract(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Mod(Args&&... args) {
        return glm::mod(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Modf(Args&&... args) {
        return glm::modf(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Min(Args&&... args) {
        return glm::min(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Max(Args&&... args) {
        return glm::max(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Clamp(Args&&... args) {
        return glm::clamp(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Mix(Args&&... args) {
        return glm::mix(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Step(Args&&... args) {
        return glm::step(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) SmoothStep(Args&&... args) {
        return glm::smoothstep(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) IsNan(Args&&... args) {
        return glm::isnan(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) IsInf(Args&&... args) {
        return glm::isinf(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) FloatBitsToInt(Args&&... args) {
        return glm::floatBitsToInt(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) FloatBitsToUint(Args&&... args) {
        return glm::floatBitsToUint(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) IntBitsToFloat(Args&&... args) {
        return glm::intBitsToFloat(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) UintBitsToFloat(Args&&... args) {
        return glm::uintBitsToFloat(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Fma(Args&&... args) {
        return glm::fma(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Frexp(Args&&... args) {
        return glm::frexp(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Ldexp(Args&&... args) {
        return glm::ldexp(std::forward<Args>(args)...);
    }

    // 4. 浮点打包与解包函数 (Floating-Point Pack and Unpack Functions)
    template <typename... Args>
    constexpr decltype(auto) PackUnorm2x16(Args&&... args) {
        return glm::packUnorm2x16(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) PackSnorm2x16(Args&&... args) {
        return glm::packSnorm2x16(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) PackUnorm4x8(Args&&... args) {
        return glm::packUnorm4x8(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) PackSnorm4x8(Args&&... args) {
        return glm::packSnorm4x8(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) UnpackUnorm2x16(Args&&... args) {
        return glm::unpackUnorm2x16(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) UnpackSnorm2x16(Args&&... args) {
        return glm::unpackSnorm2x16(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) UnpackUnorm4x8(Args&&... args) {
        return glm::unpackUnorm4x8(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) UnpackSnorm4x8(Args&&... args) {
        return glm::unpackSnorm4x8(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) PackDouble2x32(Args&&... args) {
        return glm::packDouble2x32(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) UnpackDouble2x32(Args&&... args) {
        return glm::unpackDouble2x32(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) PackHalf2x16(Args&&... args) {
        return glm::packHalf2x16(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) UnpackHalf2x16(Args&&... args) {
        return glm::unpackHalf2x16(std::forward<Args>(args)...);
    }

    // 5. 几何函数 (Geometric Functions)
    template <typename... Args>
    constexpr decltype(auto) Length(Args&&... args) {
        return glm::length(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Distance(Args&&... args) {
        return glm::distance(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Dot(Args&&... args) {
        return glm::dot(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Cross(Args&&... args) {
        return glm::cross(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Normalize(Args&&... args) {
        return glm::normalize(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) FaceForward(Args&&... args) {
        return glm::faceforward(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Reflect(Args&&... args) {
        return glm::reflect(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Refract(Args&&... args) {
        return glm::refract(std::forward<Args>(args)...);
    }

    // 6. 矩阵函数 (Matrix Functions)
    template <typename... Args>
    constexpr decltype(auto) MatrixCompMult(Args&&... args) {
        return glm::matrixCompMult(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) OuterProduct(Args&&... args) {
        return glm::outerProduct(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Transpose(Args&&... args) {
        return glm::transpose(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Determinant(Args&&... args) {
        return glm::determinant(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Inverse(Args&&... args) {
        return glm::inverse(std::forward<Args>(args)...);
    }

    // 7. 向量关系函数 (Vector Relational Functions)
    template <typename... Args>
    constexpr decltype(auto) LessThan(Args&&... args) {
        return glm::lessThan(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) LessThanEqual(Args&&... args) {
        return glm::lessThanEqual(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) GreaterThan(Args&&... args) {
        return glm::greaterThan(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) GreaterThanEqual(Args&&... args) {
        return glm::greaterThanEqual(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Equal(Args&&... args) {
        return glm::equal(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) NotEqual(Args&&... args) {
        return glm::notEqual(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Any(Args&&... args) {
        return glm::any(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) All(Args&&... args) {
        return glm::all(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) Not(Args&&... args) {
        return glm::not_(std::forward<Args>(args)...);
    }

    // 8. 整数函数 (Integer Functions)
    template <typename... Args>
    constexpr decltype(auto) UaddCarry(Args&&... args) {
        return glm::uaddCarry(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) UsubBorrow(Args&&... args) {
        return glm::usubBorrow(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) UmulExtended(Args&&... args) {
        return glm::umulExtended(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) ImulExtended(Args&&... args) {
        return glm::imulExtended(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) BitfieldExtract(Args&&... args) {
        return glm::bitfieldExtract(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) BitfieldInsert(Args&&... args) {
        return glm::bitfieldInsert(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) BitfieldReverse(Args&&... args) {
        return glm::bitfieldReverse(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) BitCount(Args&&... args) {
        return glm::bitCount(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) FindLSB(Args&&... args) {
        return glm::findLSB(std::forward<Args>(args)...);
    }

    template <typename... Args>
    constexpr decltype(auto) FindMSB(Args&&... args) {
        return glm::findMSB(std::forward<Args>(args)...);
    }

    // 9. 原子操作 (Atomic Memory Functions)
    // 宿主侧是普通读改写, 只让着色器源码能通过 C++ 编译; 生成时换成 GLSL atomicAdd, 并返回加之前的值
    template <typename T>
    constexpr T AtomicAdd(T& mem, std::type_identity_t<T> data) {
        T previous = mem;
        mem += data;
        return previous;
    }

    // 10. 光线查询 (GL_EXT_ray_query)
    // 宿主侧仅作为空壳占位让 C++ 编译和 Clang AST 解析通过; 生成时由 GLSLBuiltinFuncSet 映射为 GLSL 内建调用
    struct RayQueryEXT {};

    void RayQueryInitializeEXT(RayQueryEXT& rayQuery, const ASViewer& topLevel,
                                                uint32_t rayFlags, uint32_t cullMask,
                                                const Vec3& origin, float tMin,
                                                const Vec3& direction, float tMax);

    void RayQueryTerminateEXT(RayQueryEXT& rayQuery);
    void RayQueryGenerateIntersectionEXT(RayQueryEXT& rayQuery, float tHit);
    void RayQueryConfirmIntersectionEXT(RayQueryEXT& rayQuery);
    bool RayQueryProceedEXT(RayQueryEXT& rayQuery);

    uint32_t RayQueryGetIntersectionTypeEXT(const RayQueryEXT& rayQuery, bool committed);
    float RayQueryGetRayTMinEXT(const RayQueryEXT& rayQuery);
    uint32_t RayQueryGetRayFlagsEXT(const RayQueryEXT& rayQuery);
    Vec3 RayQueryGetWorldRayOriginEXT(const RayQueryEXT& rayQuery);
    Vec3 RayQueryGetWorldRayDirectionEXT(const RayQueryEXT& rayQuery);
    float RayQueryGetIntersectionTEXT(const RayQueryEXT& rayQuery, bool committed);
    int32_t RayQueryGetIntersectionInstanceCustomIndexEXT(const RayQueryEXT& rayQuery, bool committed);
    int32_t RayQueryGetIntersectionInstanceIdEXT(const RayQueryEXT& rayQuery, bool committed);
    uint32_t RayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(const RayQueryEXT& rayQuery, bool committed);
    int32_t RayQueryGetIntersectionGeometryIndexEXT(const RayQueryEXT& rayQuery, bool committed);
    int32_t RayQueryGetIntersectionPrimitiveIndexEXT(const RayQueryEXT& rayQuery, bool committed);
    Vec2 RayQueryGetIntersectionBarycentricsEXT(const RayQueryEXT& rayQuery, bool committed);
    bool RayQueryGetIntersectionFrontFaceEXT(const RayQueryEXT& rayQuery, bool committed);
    bool RayQueryGetIntersectionCandidateAABBOpaqueEXT(const RayQueryEXT& rayQuery);
    Vec3 RayQueryGetIntersectionObjectRayDirectionEXT(const RayQueryEXT& rayQuery, bool committed);
    Vec3 RayQueryGetIntersectionObjectRayOriginEXT(const RayQueryEXT& rayQuery, bool committed);
    Mat4x3 RayQueryGetIntersectionObjectToWorldEXT(const RayQueryEXT& rayQuery, bool committed);
    Mat4x3 RayQueryGetIntersectionWorldToObjectEXT(const RayQueryEXT& rayQuery, bool committed);
    void RayQueryGetIntersectionTriangleVertexPositionsEXT(const RayQueryEXT& rayQuery, bool committed, Array<Vec3, 3>& positions);
    void RayQueryGetIntersectionTriangleVertexPositionsEXT(const RayQueryEXT& rayQuery, bool committed, Vec3 (&positions)[3]);

    //Barrier
    inline void Barrier() {}

    // 11. Subgroup (Warp / Wave) 原语函数 (GL_KHR_shader_subgroup_*)
    // 宿主侧仅作单线程/占位语义以通过 C++ 编译与 Clang AST 解析; 生成时由 GLSLBuiltinFuncSet 映射为 GLSL 内建调用

    // 11.1 Basic (GL_KHR_shader_subgroup_basic)
    inline void SubgroupBarrier() {}
    inline void SubgroupMemoryBarrier() {}
    inline void SubgroupMemoryBarrierBuffer() {}
    inline void SubgroupMemoryBarrierShared() {}
    inline void SubgroupMemoryBarrierImage() {}
    inline bool SubgroupElect() { return true; }

    // 11.2 Vote (GL_KHR_shader_subgroup_vote)
    inline bool SubgroupAll(bool value) { return value; }
    inline bool SubgroupAny(bool value) { return value; }
    template <typename T>
    constexpr bool SubgroupAllEqual(const T& value) {
        (void)value;
        return true;
    }

    // 11.3 Ballot (GL_KHR_shader_subgroup_ballot)
    template <typename T>
    constexpr T SubgroupBroadcast(T value, uint32_t id) {
        (void)id;
        return value;
    }
    template <typename T>
    constexpr T SubgroupBroadcastFirst(T value) {
        return value;
    }
    inline UVec4 SubgroupBallot(bool value) {
        return UVec4(value ? 1u : 0u, 0u, 0u, 0u);
    }
    inline bool SubgroupInverseBallot(const UVec4& value) {
        return (value.x & 1u) != 0u;
    }
    inline bool SubgroupBallotBitExtract(const UVec4& value, uint32_t index) {
        return index < 128u ? ((value[static_cast<glm::length_t>(index >> 5)] >> (index & 31u)) & 1u) != 0u : false;
    }
    inline uint32_t SubgroupBallotBitCount(const UVec4& value) {
        const UVec4 counts = glm::bitCount(value);
        return counts.x + counts.y + counts.z + counts.w;
    }
    inline uint32_t SubgroupBallotInclusiveBitCount(const UVec4& value) {
        return value.x & 1u;
    }
    inline uint32_t SubgroupBallotExclusiveBitCount(const UVec4& value) {
        (void)value;
        return 0u;
    }
    inline uint32_t SubgroupBallotFindLSB(const UVec4& value) {
        for (glm::length_t i = 0; i < 4; ++i) {
            if (value[i] != 0u) {
                return static_cast<uint32_t>(i) * 32u + static_cast<uint32_t>(glm::findLSB(value[i]));
            }
        }
        return 0xffffffffu;
    }
    inline uint32_t SubgroupBallotFindMSB(const UVec4& value) {
        for (int i = 3; i >= 0; --i) {
            const uint32_t word = value[static_cast<glm::length_t>(i)];
            if (word != 0u) {
                return static_cast<uint32_t>(i) * 32u + static_cast<uint32_t>(glm::findMSB(word));
            }
        }
        return 0xffffffffu;
    }

    // 11.4 Shuffle (GL_KHR_shader_subgroup_shuffle & GL_KHR_shader_subgroup_shuffle_relative)
    template <typename T>
    constexpr T SubgroupShuffle(T value, uint32_t index) {
        (void)index;
        return value;
    }
    template <typename T>
    constexpr T SubgroupShuffleXor(T value, uint32_t mask) {
        (void)mask;
        return value;
    }
    template <typename T>
    constexpr T SubgroupShuffleUp(T value, uint32_t delta) {
        (void)delta;
        return value;
    }
    template <typename T>
    constexpr T SubgroupShuffleDown(T value, uint32_t delta) {
        (void)delta;
        return value;
    }

    // 11.5 Arithmetic (GL_KHR_shader_subgroup_arithmetic)
    template <typename T> constexpr T SubgroupAdd(T value) { return value; }
    template <typename T> constexpr T SubgroupMul(T value) { return value; }
    template <typename T> constexpr T SubgroupMin(T value) { return value; }
    template <typename T> constexpr T SubgroupMax(T value) { return value; }
    template <typename T> constexpr T SubgroupAnd(T value) { return value; }
    template <typename T> constexpr T SubgroupOr(T value)  { return value; }
    template <typename T> constexpr T SubgroupXor(T value) { return value; }

    template <typename T> constexpr T SubgroupInclusiveAdd(T value) { return value; }
    template <typename T> constexpr T SubgroupInclusiveMul(T value) { return value; }
    template <typename T> constexpr T SubgroupInclusiveMin(T value) { return value; }
    template <typename T> constexpr T SubgroupInclusiveMax(T value) { return value; }
    template <typename T> constexpr T SubgroupInclusiveAnd(T value) { return value; }
    template <typename T> constexpr T SubgroupInclusiveOr(T value)  { return value; }
    template <typename T> constexpr T SubgroupInclusiveXor(T value) { return value; }

    template <typename T> constexpr T SubgroupExclusiveAdd(T value) { (void)value; return T{}; }
    template <typename T> constexpr T SubgroupExclusiveMul(T value) { (void)value; return T(1); }
    template <typename T> constexpr T SubgroupExclusiveMin(T value) { return value; }
    template <typename T> constexpr T SubgroupExclusiveMax(T value) { return value; }
    template <typename T> constexpr T SubgroupExclusiveAnd(T value) { return value; }
    template <typename T> constexpr T SubgroupExclusiveOr(T value)  { (void)value; return T{}; }
    template <typename T> constexpr T SubgroupExclusiveXor(T value) { (void)value; return T{}; }

    // 11.6 Clustered (GL_KHR_shader_subgroup_clustered)
    template <typename T> constexpr T SubgroupClusteredAdd(T value, uint32_t clusterSize) { (void)clusterSize; return value; }
    template <typename T> constexpr T SubgroupClusteredMul(T value, uint32_t clusterSize) { (void)clusterSize; return value; }
    template <typename T> constexpr T SubgroupClusteredMin(T value, uint32_t clusterSize) { (void)clusterSize; return value; }
    template <typename T> constexpr T SubgroupClusteredMax(T value, uint32_t clusterSize) { (void)clusterSize; return value; }
    template <typename T> constexpr T SubgroupClusteredAnd(T value, uint32_t clusterSize) { (void)clusterSize; return value; }
    template <typename T> constexpr T SubgroupClusteredOr(T value, uint32_t clusterSize)  { (void)clusterSize; return value; }
    template <typename T> constexpr T SubgroupClusteredXor(T value, uint32_t clusterSize) { (void)clusterSize; return value; }

    // 11.7 Quad (GL_KHR_shader_subgroup_quad)
    template <typename T> constexpr T SubgroupQuadBroadcast(T value, uint32_t id) { (void)id; return value; }
    template <typename T> constexpr T SubgroupQuadSwapHorizontal(T value) { return value; }
    template <typename T> constexpr T SubgroupQuadSwapVertical(T value)   { return value; }
    template <typename T> constexpr T SubgroupQuadSwapDiagonal(T value)   { return value; }

    // 11.8 Rotate (GL_KHR_shader_subgroup_rotate)
    template <typename T> constexpr T SubgroupRotate(T value, uint32_t delta) { (void)delta; return value; }
    template <typename T> constexpr T SubgroupClusteredRotate(T value, uint32_t delta, uint32_t clusterSize) {
        (void)delta;
        (void)clusterSize;
        return value;
    }

    // glm 内部函数名 / GLSL 标准内置函数白名单
    inline const std::unordered_set<std::string> GLSLBuiltinFuncSet = {
        // 1. 角度与三角函数 (Angle and Trigonometry Functions)
        "radians",
        "degrees",
        "sin",
        "cos",
        "tan",
        "asin",
        "acos",
        "atan",
        "sinh",
        "cosh",
        "tanh",
        "asinh",
        "acosh",
        "atanh",

        // 2. 指数函数 (Exponential Functions)
        "pow",
        "exp",
        "log",
        "exp2",
        "log2",
        "sqrt",
        "inversesqrt",

        // 3. 常用函数 (Common Functions)
        "abs",
        "sign",
        "floor",
        "trunc",
        "round",
        "roundEven",
        "ceil",
        "fract",
        "mod",
        "modf",
        "min",
        "max",
        "clamp",
        "mix",
        "step",
        "smoothstep",
        "isnan",
        "isinf",
        "floatBitsToInt",
        "floatBitsToUint",
        "intBitsToFloat",
        "uintBitsToFloat",
        "fma",
        "frexp",
        "ldexp",

        // 4. 浮点打包与解包函数 (Floating-Point Pack and Unpack Functions)
        "packUnorm2x16",
        "packSnorm2x16",
        "packUnorm4x8",
        "packSnorm4x8",
        "unpackUnorm2x16",
        "unpackSnorm2x16",
        "unpackUnorm4x8",
        "unpackSnorm4x8",
        "packDouble2x32",
        "unpackDouble2x32",
        "packHalf2x16",
        "unpackHalf2x16",

        // 5. 几何函数 (Geometric Functions)
        "length",
        "distance",
        "dot",
        "cross",
        "normalize",
        "faceforward",
        "reflect",
        "refract",

        // 6. 矩阵函数 (Matrix Functions)
        "matrixCompMult",
        "outerProduct",
        "transpose",
        "determinant",
        "inverse",

        // 7. 向量关系函数 (Vector Relational Functions)
        "lessThan",
        "lessThanEqual",
        "greaterThan",
        "greaterThanEqual",
        "equal",
        "notEqual",
        "any",
        "all",
        "not_",
        "not",

        // 8. 整数函数 (Integer Functions)
        "uaddCarry",
        "usubBorrow",
        "umulExtended",
        "imulExtended",
        "bitfieldExtract",
        "bitfieldInsert",
        "bitfieldReverse",
        "bitCount",
        "findLSB",
        "findMSB",

        // 9. 同步与屏障函数 (Shader Invocation Control & Memory Barrier Functions)
        "barrier",

        // 10. 原子操作 (Atomic Memory Functions)
        // 必须保留 GLSL 原拼写. 全小写 atomicadd 会先命中 lowerName, 发出错误的函数名
        "atomicAdd",

        // 11. 光线查询 (GL_EXT_ray_query)
        "rayQueryInitializeEXT",
        "rayQueryTerminateEXT",
        "rayQueryGenerateIntersectionEXT",
        "rayQueryConfirmIntersectionEXT",
        "rayQueryProceedEXT",
        "rayQueryGetIntersectionTypeEXT",
        "rayQueryGetRayTMinEXT",
        "rayQueryGetRayFlagsEXT",
        "rayQueryGetWorldRayOriginEXT",
        "rayQueryGetWorldRayDirectionEXT",
        "rayQueryGetIntersectionTEXT",
        "rayQueryGetIntersectionInstanceCustomIndexEXT",
        "rayQueryGetIntersectionInstanceIdEXT",
        "rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT",
        "rayQueryGetIntersectionGeometryIndexEXT",
        "rayQueryGetIntersectionPrimitiveIndexEXT",
        "rayQueryGetIntersectionBarycentricsEXT",
        "rayQueryGetIntersectionFrontFaceEXT",
        "rayQueryGetIntersectionCandidateAABBOpaqueEXT",
        "rayQueryGetIntersectionObjectRayDirectionEXT",
        "rayQueryGetIntersectionObjectRayOriginEXT",
        "rayQueryGetIntersectionObjectToWorldEXT",
        "rayQueryGetIntersectionWorldToObjectEXT",
        "rayQueryGetIntersectionTriangleVertexPositionsEXT",

        // 12. Subgroup (Warp / Wave) 原语函数 (GL_KHR_shader_subgroup_*)
        // Basic
        "subgroupBarrier",
        "subgroupMemoryBarrier",
        "subgroupMemoryBarrierBuffer",
        "subgroupMemoryBarrierShared",
        "subgroupMemoryBarrierImage",
        "subgroupElect",
        // Vote
        "subgroupAll",
        "subgroupAny",
        "subgroupAllEqual",
        // Ballot
        "subgroupBroadcast",
        "subgroupBroadcastFirst",
        "subgroupBallot",
        "subgroupInverseBallot",
        "subgroupBallotBitExtract",
        "subgroupBallotBitCount",
        "subgroupBallotInclusiveBitCount",
        "subgroupBallotExclusiveBitCount",
        "subgroupBallotFindLSB",
        "subgroupBallotFindMSB",
        // Shuffle & Shuffle Relative
        "subgroupShuffle",
        "subgroupShuffleXor",
        "subgroupShuffleUp",
        "subgroupShuffleDown",
        // Arithmetic (Reduce / Inclusive / Exclusive)
        "subgroupAdd",
        "subgroupMul",
        "subgroupMin",
        "subgroupMax",
        "subgroupAnd",
        "subgroupOr",
        "subgroupXor",
        "subgroupInclusiveAdd",
        "subgroupInclusiveMul",
        "subgroupInclusiveMin",
        "subgroupInclusiveMax",
        "subgroupInclusiveAnd",
        "subgroupInclusiveOr",
        "subgroupInclusiveXor",
        "subgroupExclusiveAdd",
        "subgroupExclusiveMul",
        "subgroupExclusiveMin",
        "subgroupExclusiveMax",
        "subgroupExclusiveAnd",
        "subgroupExclusiveOr",
        "subgroupExclusiveXor",
        // Clustered
        "subgroupClusteredAdd",
        "subgroupClusteredMul",
        "subgroupClusteredMin",
        "subgroupClusteredMax",
        "subgroupClusteredAnd",
        "subgroupClusteredOr",
        "subgroupClusteredXor",
        // Quad
        "subgroupQuadBroadcast",
        "subgroupQuadSwapHorizontal",
        "subgroupQuadSwapVertical",
        "subgroupQuadSwapDiagonal",
        // Rotate
        "subgroupRotate",
        "subgroupClusteredRotate",
    };

    // Cpp -> GLSL 内建变量映射表
    inline const std::unordered_map<std::string, std::string> GLSLBuiltinVarMap = {
        // 1. Compute Shader 内建变量
        {"ComputeNumWorkGroups",        "gl_NumWorkGroups"},
        {"ComputeWorkGroupSize",        "gl_WorkGroupSize"},
        {"ComputeWorkGroupID",          "gl_WorkGroupID"},
        {"ComputeLocalID",              "gl_LocalInvocationID"},
        {"ComputeLocalInvocationID",    "gl_LocalInvocationID"},
        {"ComputeGlobalID",             "gl_GlobalInvocationID"},
        {"ComputeGlobalInvocationID",   "gl_GlobalInvocationID"},
        {"ComputeLocalIndex",           "gl_LocalInvocationIndex"},
        {"ComputeLocalInvocationIndex", "gl_LocalInvocationIndex"},

        // 2. Subgroup (Warp / Wave) 内建变量
        {"NumSubgroups",                "gl_NumSubgroups"},
        {"SubgroupID",                  "gl_SubgroupID"},
        {"SubgroupSize",                "gl_SubgroupSize"},
        {"SubgroupInvocationID",        "gl_SubgroupInvocationID"},
        {"SubgroupEqMask",              "gl_SubgroupEqMask"},
        {"SubgroupGeMask",              "gl_SubgroupGeMask"},
        {"SubgroupGtMask",              "gl_SubgroupGtMask"},
        {"SubgroupLeMask",              "gl_SubgroupLeMask"},
        {"SubgroupLtMask",              "gl_SubgroupLtMask"},

        // 3. Vertex Shader 内建变量 (Vulkan GLSL)
        {"VertexIndex",                 "gl_VertexIndex"},
        {"InstanceIndex",               "gl_InstanceIndex"},
        {"Position",                    "gl_Position"},
        {"PointSize",                   "gl_PointSize"},

        // 4. Fragment Shader 内建变量
        {"FragCoord",                   "gl_FragCoord"},
        {"FrontFacing",                 "gl_FrontFacing"},
        {"PointCoord",                  "gl_PointCoord"},
        {"FragDepth",                   "gl_FragDepth"},
        {"HelperInvocation",            "gl_HelperInvocation"},

        // 5. 光线查询内建常量 (GL_EXT_ray_query)
        {"RayFlagsNoneEXT",                         "gl_RayFlagsNoneEXT"},
        {"RayFlagsOpaqueEXT",                       "gl_RayFlagsOpaqueEXT"},
        {"RayFlagsNoOpaqueEXT",                     "gl_RayFlagsNoOpaqueEXT"},
        {"RayFlagsTerminateOnFirstHitEXT",          "gl_RayFlagsTerminateOnFirstHitEXT"},
        {"RayFlagsSkipClosestHitShaderEXT",         "gl_RayFlagsSkipClosestHitShaderEXT"},
        {"RayFlagsCullBackFacingTrianglesEXT",      "gl_RayFlagsCullBackFacingTrianglesEXT"},
        {"RayFlagsCullFrontFacingTrianglesEXT",     "gl_RayFlagsCullFrontFacingTrianglesEXT"},
        {"RayFlagsCullOpaqueEXT",                   "gl_RayFlagsCullOpaqueEXT"},
        {"RayFlagsCullNoOpaqueEXT",                 "gl_RayFlagsCullNoOpaqueEXT"},
        {"RayFlagsSkipTrianglesEXT",                "gl_RayFlagsSkipTrianglesEXT"},
        {"RayFlagsSkipAABBEXT",                     "gl_RayFlagsSkipAABBEXT"},
        {"RayQueryCandidateIntersectionEXT",        "gl_RayQueryCandidateIntersectionEXT"},
        {"RayQueryCommittedIntersectionEXT",        "gl_RayQueryCommittedIntersectionEXT"},
        {"RayQueryCommittedIntersectionNoneEXT",    "gl_RayQueryCommittedIntersectionNoneEXT"},
        {"RayQueryCommittedIntersectionTriangleEXT","gl_RayQueryCommittedIntersectionTriangleEXT"},
        {"RayQueryCommittedIntersectionGeneratedEXT","gl_RayQueryCommittedIntersectionGeneratedEXT"},
        {"RayQueryCandidateIntersectionTriangleEXT","gl_RayQueryCandidateIntersectionTriangleEXT"},
        {"RayQueryCandidateIntersectionAABBEXT",    "gl_RayQueryCandidateIntersectionAABBEXT"},
    };

    //内建的已定义都结构体
    inline const std::unordered_map<std::string, std::string> GLSLBuiltinStructMap = {
        { "RayQueryEXT", "rayQueryEXT"},
    };
}

//这里直接使用标签标注
#if defined(__clang__)
    #define CCINO_SHARED [[clang::annotate("ccino_shared")]]
#else
    #define CCINO_SHARED
#endif
