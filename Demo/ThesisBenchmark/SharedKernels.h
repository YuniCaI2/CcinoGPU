#pragma once
#include "Utils/CcinoType.h"

#include <cstdint>

// Single-source C++23 kernel library shared identically between CPU Host (x86_64)
// and GPU Device (transpiled by CcinoGPU CodeGenerator -> GLSL 460 -> SPIR-V 1.6).
// Covers: custom structs, free functions, member functions, function templates,
// non-type template parameters (NTTP), and class templates.
namespace ThesisBench {

    struct Vertex3D {
        Ccino::Vec4 pos;     // xyz = position, w = 1.0
        Ccino::Vec4 normal;  // xyz = unit normal, w = materialId
        Ccino::Vec4 color;   // rgb = albedo, a = roughness
    };

    struct TriMaterial {
        Ccino::Vec4 albedo;    // rgb = diffuse/albedo, w = metallic
        Ccino::Vec4 emissive;  // rgb = emission radiance, w = roughness
    };

    struct SharedParityInput {
        Ccino::Vec4 normal;   // xyz = normal, w = scalar x in [0, 1]
        Ccino::Vec4 viewDir;  // xyz = view dir, w = roughness
        Ccino::Vec4 lightDir; // xyz = light dir, w = scale
        Ccino::Vec4 albedo;   // rgb = albedo, w = seed (reinterpreted via uint)
    };

    struct SharedParityOutput {
        Ccino::Vec4 shadedColor; // rgb = tone-mapped Blinn-Phong + Fresnel, w = Chebyshev<4>(x)
        Ccino::Vec4 auxStats;    // rgb = RemapClamp<Vec3>, w = DualScale<float>::Apply(x)
        uint32_t hashedSeed;
        uint32_t pad0;
        uint32_t pad1;
        uint32_t pad2;
    };

    struct RasterUniforms {
        Ccino::Mat4 mvp;
        Ccino::Vec4 lightDir;
        Ccino::Vec4 viewPos;
        Ccino::Vec4 ambientColor;
        Ccino::Vec4 lightColor;
    };

    struct PathTraceParams {
        Ccino::Vec4 camPos;     // xyz = origin, w = fovScale
        Ccino::Vec4 camForward; // xyz = forward, w = aspect
        Ccino::Vec4 camRight;   // xyz = right, w = 0
        Ccino::Vec4 camUp;      // xyz = up, w = 0
        uint32_t width;
        uint32_t height;
        uint32_t spp;
        uint32_t maxBounces;
        uint32_t frameSeed;
        uint32_t pad0;
        uint32_t pad1;
        uint32_t pad2;
    };

    // -------------------------------------------------------------------------
    // 1. Free Functions (CPU & GPU identical)
    // -------------------------------------------------------------------------
    inline uint32_t PCGHash(uint32_t seed) {
        uint32_t state = seed * 747796405u + 2891336453u;
        uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
        return (word >> 22u) ^ word;
    }

    inline float NextRand(uint32_t& state) {
        state = state * 747796405u + 2891336453u;
        uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
        uint32_t res = (word >> 22u) ^ word;
        return float(res) * (1.0f / 4294967296.0f);
    }

    inline Ccino::Vec3 FresnelSchlick(float cosTheta, Ccino::Vec3 f0) {
        float x = Ccino::Clamp(1.0f - cosTheta, 0.0f, 1.0f);
        float x2 = x * x;
        float x5 = x2 * x2 * x;
        return f0 + (Ccino::Vec3(1.0f, 1.0f, 1.0f) - f0) * x5;
    }

    inline Ccino::Vec3 ToneMapACES(Ccino::Vec3 hdr) {
        Ccino::Vec3 num = hdr * (hdr * 2.51f + Ccino::Vec3(0.03f, 0.03f, 0.03f));
        Ccino::Vec3 den = hdr * (hdr * 2.43f + Ccino::Vec3(0.59f, 0.59f, 0.59f)) + Ccino::Vec3(0.14f, 0.14f, 0.14f);
        return Ccino::Clamp(num / den, Ccino::Vec3(0.0f, 0.0f, 0.0f), Ccino::Vec3(1.0f, 1.0f, 1.0f));
    }

    inline Ccino::Vec3 EvalBlinnPhong(
        Ccino::Vec3 N,
        Ccino::Vec3 V,
        Ccino::Vec3 L,
        Ccino::Vec3 albedo,
        Ccino::Vec3 lightCol,
        Ccino::Vec3 ambientCol,
        float roughness)
    {
        float ndotl = Ccino::Max(Ccino::Dot(N, L), 0.0f);
        Ccino::Vec3 H = Ccino::Normalize(V + L);
        float ndoth = Ccino::Max(Ccino::Dot(N, H), 0.0f);
        float shininess = Ccino::Mix(64.0f, 4.0f, Ccino::Clamp(roughness, 0.0f, 1.0f));
        float spec = Ccino::Pow(ndoth, shininess) * (ndotl > 0.0f ? 0.35f : 0.0f);
        Ccino::Vec3 f = FresnelSchlick(Ccino::Max(Ccino::Dot(N, V), 0.0f), Ccino::Vec3(0.04f, 0.04f, 0.04f));
        Ccino::Vec3 diff = albedo * ndotl;
        return ambientCol * albedo + (diff + f * spec) * lightCol;
    }

    // -------------------------------------------------------------------------
    // 2. Function Templates (CPU & GPU identical)
    // -------------------------------------------------------------------------
    template <typename T>
    inline T RemapClamp(T value, T edge0, T edge1) {
        T t = (value - edge0) / (edge1 - edge0);
        return Ccino::Clamp(t, T(0.0f), T(1.0f));
    }

    template <typename T>
    inline T EvalChebyshev4(T x) {
        T t0 = T(1.0f);
        T t1 = x;
        for (int k = 2; k <= 4; ++k) {
            T tk = x * t1 * 2.0f - t0;
            t0 = t1;
            t1 = tk;
        }
        return t1;
    }

    // -------------------------------------------------------------------------
    // 3. Class Templates with Member Functions (CPU & GPU identical)
    // -------------------------------------------------------------------------
    template <typename T, int N>
    struct FixedPacket {
        T coeff[N];
        T bias;

        inline T Eval4(T x0, T x1, T x2, T x3) const {
            return coeff[0] * x0 + coeff[1] * x1 + coeff[2] * x2 + coeff[3] * x3 + bias;
        }
    };

    template <typename T>
    struct DualScale {
        T gain;
        T bias;

        inline T Apply(T x) const {
            return x * gain + bias;
        }

        inline T ApplyClamped(T x, T lo, T hi) const {
            return Ccino::Clamp(Apply(x), lo, hi);
        }
    };

    // -------------------------------------------------------------------------
    // 4. Path Tracing Helpers (CPU & GPU identical)
    // -------------------------------------------------------------------------
    inline Ccino::Vec3 LocalToWorld(Ccino::Vec3 localDir, Ccino::Vec3 N) {
        Ccino::Vec3 up = Ccino::Abs(N.y) < 0.999f
            ? Ccino::Vec3(0.0f, 1.0f, 0.0f)
            : Ccino::Vec3(1.0f, 0.0f, 0.0f);
        Ccino::Vec3 T = Ccino::Normalize(Ccino::Cross(up, N));
        Ccino::Vec3 B = Ccino::Cross(N, T);
        return Ccino::Normalize(T * localDir.x + N * localDir.y + B * localDir.z);
    }

    inline Ccino::Vec3 SampleCosineHemisphere(float u1, float u2) {
        float r = Ccino::Sqrt(Ccino::Clamp(u1, 0.0f, 1.0f));
        float phi = 6.2831853f * u2;
        float y = Ccino::Sqrt(Ccino::Max(0.0f, 1.0f - u1));
        return Ccino::Vec3(r * Ccino::Cos(phi), y, r * Ccino::Sin(phi));
    }

    inline Ccino::Vec3 SampleUniformHemisphere(float u1, float u2) {
        float y = Ccino::Clamp(u1, 0.0f, 1.0f);
        float r = Ccino::Sqrt(Ccino::Max(0.0f, 1.0f - y * y));
        float phi = 6.2831853f * u2;
        return Ccino::Vec3(r * Ccino::Cos(phi), y, r * Ccino::Sin(phi));
    }

    inline Ccino::Vec3 EvalSky(Ccino::Vec3 dir) {
        float t = Ccino::Clamp(dir.y * 0.5f + 0.5f, 0.0f, 1.0f);
        return Ccino::Mix(Ccino::Vec3(0.04f, 0.04f, 0.05f), Ccino::Vec3(0.10f, 0.14f, 0.22f), t);
    }

    // Complete shared CPU/GPU parity kernel function
    inline SharedParityOutput EvaluateSharedPipeline(SharedParityInput inp, uint32_t seedVal) {
        Ccino::Vec3 N = Ccino::Normalize(Ccino::Vec3(inp.normal.x, inp.normal.y, inp.normal.z));
        Ccino::Vec3 V = Ccino::Normalize(Ccino::Vec3(inp.viewDir.x, inp.viewDir.y, inp.viewDir.z));
        Ccino::Vec3 L = Ccino::Normalize(Ccino::Vec3(inp.lightDir.x, inp.lightDir.y, inp.lightDir.z));
        Ccino::Vec3 alb = Ccino::Vec3(inp.albedo.x, inp.albedo.y, inp.albedo.z);
        float x = inp.normal.w;
        float rough = inp.viewDir.w;
        float scale = inp.lightDir.w;

        Ccino::Vec3 lit = EvalBlinnPhong(
            N, V, L, alb,
            Ccino::Vec3(1.6f, 1.5f, 1.35f),
            Ccino::Vec3(0.08f, 0.09f, 0.12f),
            rough);
        Ccino::Vec3 mapped = ToneMapACES(lit);

        float cheb = EvalChebyshev4<float>(x * 2.0f - 1.0f);
        Ccino::Vec3 remapped = RemapClamp<Ccino::Vec3>(
            alb,
            Ccino::Vec3(0.1f, 0.1f, 0.1f),
            Ccino::Vec3(0.9f, 0.9f, 0.9f));

        FixedPacket<float, 4> pkt;
        pkt.coeff[0] = 0.25f;
        pkt.coeff[1] = 0.35f;
        pkt.coeff[2] = 0.25f;
        pkt.coeff[3] = 0.15f;
        pkt.bias = 0.05f;
        float filtered = pkt.Eval4(remapped.x, remapped.y, remapped.z, cheb);

        DualScale<float> scaler;
        scaler.gain = scale;
        scaler.bias = filtered;
        float scaledVal = scaler.ApplyClamped(RemapClamp<float>(x, 0.05f, 0.95f), 0.0f, 2.0f);

        SharedParityOutput res;
        res.shadedColor = Ccino::Vec4(mapped.x, mapped.y, mapped.z, cheb);
        res.auxStats = Ccino::Vec4(remapped.x, remapped.y, remapped.z, scaledVal);
        res.hashedSeed = PCGHash(seedVal);
        res.pad0 = 0u;
        res.pad1 = 0u;
        res.pad2 = 0u;
        return res;
    }

} // namespace ThesisBench
