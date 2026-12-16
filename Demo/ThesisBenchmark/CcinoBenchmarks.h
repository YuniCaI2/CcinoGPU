#pragma once
#include "Context/CcinoContext.h"
#include "Core/AccelerationStructure.h"
#include "Core/Buffer.h"
#include "Core/Texture2D.h"
#include "SharedKernels.h"

#include <cstdint>
#include <vector>

namespace ThesisBench {

    struct TimingStats {
        double medianMs = 0.0;
        double meanMs = 0.0;
        double minMs = 0.0;
    };

    struct FunctionalReport {
        bool pointerArithPass = false;
        float pointerArithMaxErr = 0.0f;
        bool sharedParityPass = false;
        float sharedParityMaxErr = 0.0f;
        uint32_t sharedParityHashMismatches = 0;
        bool unifiedPipelinePass = false;
        uint32_t unifiedNonBgPixels = 0;
    };

    struct SceneMeshData {
        std::vector<Vertex3D> vertices;       // Non-indexed for raster OR indexed vertices
        std::vector<uint32_t> indices;        // Triangle indices for BLAS/TLAS
        std::vector<TriMaterial> triMaterials;// Per-triangle material (size = indices.size()/3)
        std::vector<Vertex3D> rasterVerts;    // Expanded triangle list for rasterization
    };

    // Build deterministic Cornell Box + 2 inner boxes scene (used identically by CcinoGPU & Native Vulkan)
    SceneMeshData BuildCornellScene();

    // Suite 1 & 5: Functional completeness (free funcs, templates, BDA pointer arith, unified compute->graphics) + CPU/GPU shared parity
    FunctionalReport RunCcinoFunctionalAndParity(
        Ccino::Context& ctx,
        const std::string& unifiedBmpPath);

    // Suite 2: Compute benchmarks on CcinoGPU
    TimingStats RunCcinoMatMulTiled(
        Ccino::Context& ctx,
        const std::vector<float>& A,
        const std::vector<float>& B,
        uint32_t N,
        int warmup,
        int iters,
        std::vector<float>& outC);

    TimingStats RunCcinoMatMulOpt(
        Ccino::Context& ctx,
        const std::vector<float>& A,
        const std::vector<float>& B,
        uint32_t N,
        int warmup,
        int iters,
        std::vector<float>& outC);

    TimingStats RunCcinoStencilTiled(
        Ccino::Context& ctx,
        const std::vector<float>& src,
        uint32_t width,
        uint32_t height,
        int warmup,
        int iters,
        std::vector<float>& outDst);

    TimingStats RunCcinoReduceSubgroup(
        Ccino::Context& ctx,
        const std::vector<uint32_t>& input,
        int warmup,
        int iters,
        uint32_t& outSum);

    TimingStats RunCcinoPrefixSumSubgroup(
        Ccino::Context& ctx,
        const std::vector<uint32_t>& input,
        int warmup,
        int iters,
        std::vector<uint32_t>& outScan);

    // Suite 3: Rendering benchmarks on CcinoGPU (Path Tracing & 3D Lit Rasterization)
    TimingStats RunCcinoPathTrace(
        Ccino::Context& ctx,
        const SceneMeshData& scene,
        const PathTraceParams& params,
        int warmup,
        int iters,
        std::vector<uint8_t>& outRGBA);

    TimingStats RunCcinoRaster(
        Ccino::Context& ctx,
        const SceneMeshData& scene,
        const RasterUniforms& uniforms,
        uint32_t width,
        uint32_t height,
        int warmup,
        int iters,
        std::vector<uint8_t>& outRGBA);

    bool WriteBmpRGBA(const std::string& path, uint32_t width, uint32_t height, const std::vector<uint8_t>& rgba);

} // namespace ThesisBench
