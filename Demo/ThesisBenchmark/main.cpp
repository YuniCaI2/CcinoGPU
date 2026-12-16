#include "CcinoBenchmarks.h"
#include "Context/CcinoContext.h"
#include "NativeVulkanRunner.h"
#include "ShaderStruct/ShaderIR.h"

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <string>
#include <vector>

namespace {
    bool LoadBenchmarkShaderIRs(const std::filesystem::path& dir, std::vector<std::string>& outComputeSpvPaths) {
        std::vector<Ccino::ShaderIR> irs;
        auto loadSpv = [](const std::filesystem::path& p, std::string& code, uint32_t& sz) -> bool {
            std::ifstream f(p, std::ios::binary | std::ios::ate);
            if (!f.is_open()) return false;
            const std::streamsize byteSz = f.tellg();
            if (byteSz <= 0 || (byteSz % 4) != 0) return false;
            f.seekg(0, std::ios::beg);
            code.assign(static_cast<size_t>(byteSz), '\0');
            if (!f.read(code.data(), byteSz)) return false;
            sz = static_cast<uint32_t>(byteSz);
            return true;
        };

        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            const auto& p = entry.path();
            if (!entry.is_regular_file() || p.extension() != ".json") continue;
            if (p.filename() == "compile_metrics.json") continue;
            std::ifstream ifs(p);
            nlohmann::json j = nlohmann::json::parse(ifs);
            if (!j.is_object() || !j.contains("passName")) continue;
            auto ir = j.get<Ccino::ShaderIR>();
            if (ir.passType == Ccino::PassType::Compute) {
                std::filesystem::path spvP = ir.csSpvPath.empty() ? (dir / (ir.passName + ".spv")) : std::filesystem::path(ir.csSpvPath);
                if (!loadSpv(spvP, ir.cs, ir.csSize)) {
                    std::cerr << "Failed to load compute SPV: " << spvP << "\n";
                    return false;
                }
                outComputeSpvPaths.push_back(spvP.string());
            } else {
                std::filesystem::path vsP = ir.vsSpvPath.empty() ? (dir / (ir.passName + ".vs.spv")) : std::filesystem::path(ir.vsSpvPath);
                std::filesystem::path fsP = ir.fsSpvPath.empty() ? (dir / (ir.passName + ".fs.spv")) : std::filesystem::path(ir.fsSpvPath);
                if (!loadSpv(vsP, ir.vs, ir.vsSize) || !loadSpv(fsP, ir.fs, ir.fsSize)) {
                    std::cerr << "Failed to load graphics SPV: " << vsP << " / " << fsP << "\n";
                    return false;
                }
            }
            irs.push_back(std::move(ir));
        }
        std::sort(outComputeSpvPaths.begin(), outComputeSpvPaths.end());
        Ccino::ShaderIRRegistry::Instance().RegisterAll(std::move(irs));
        return !outComputeSpvPaths.empty();
    }

    struct ImageDiffMetrics {
        uint32_t maxAbsDiff = 0;
        double mae = 0.0;
        double psnrDb = 0.0;
        double exactMatchPct = 0.0;
        double within1Pct = 0.0;
    };

    ImageDiffMetrics CompareRGBA8(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
        ImageDiffMetrics m{};
        const size_t nPix = std::min(a.size(), b.size()) / 4u;
        if (nPix == 0) return m;
        double sumAbs = 0.0;
        double sumSq = 0.0;
        size_t exactPix = 0;
        size_t within1Pix = 0;

        for (size_t i = 0; i < nPix; ++i) {
            uint32_t pixMax = 0;
            for (size_t c = 0; c < 4; ++c) {
                uint32_t d = static_cast<uint32_t>(std::abs(int(a[i * 4 + c]) - int(b[i * 4 + c])));
                pixMax = std::max(pixMax, d);
                m.maxAbsDiff = std::max(m.maxAbsDiff, d);
                sumAbs += static_cast<double>(d);
                sumSq += static_cast<double>(d * d);
            }
            if (pixMax == 0) ++exactPix;
            if (pixMax <= 1) ++within1Pix;
        }
        const double totalChannels = static_cast<double>(nPix * 4u);
        m.mae = sumAbs / totalChannels;
        const double mse = sumSq / totalChannels;
        m.psnrDb = (mse == 0.0) ? 999.0 : (10.0 * std::log10((255.0 * 255.0) / mse));
        m.exactMatchPct = 100.0 * static_cast<double>(exactPix) / static_cast<double>(nPix);
        m.within1Pct = 100.0 * static_cast<double>(within1Pix) / static_cast<double>(nPix);
        return m;
    }

    size_t CountSLOC(const std::filesystem::path& path) {
        std::ifstream ifs(path);
        if (!ifs) return 0;
        size_t count = 0;
        bool inBlockComment = false;
        std::string line;
        while (std::getline(ifs, line)) {
            std::string trimmed;
            size_t i = 0;
            while (i < line.size()) {
                if (inBlockComment) {
                    if (i + 1 < line.size() && line[i] == '*' && line[i + 1] == '/') {
                        inBlockComment = false;
                        i += 2;
                    } else {
                        ++i;
                    }
                } else {
                    if (i + 1 < line.size() && line[i] == '/' && line[i + 1] == '/') {
                        break;
                    }
                    if (i + 1 < line.size() && line[i] == '/' && line[i + 1] == '*') {
                        inBlockComment = true;
                        i += 2;
                    } else {
                        if (!std::isspace(static_cast<unsigned char>(line[i]))) {
                            trimmed.push_back(line[i]);
                        }
                        ++i;
                    }
                }
            }
            if (!trimmed.empty()) ++count;
        }
        return count;
    }
} // namespace

int main() {
    using namespace ThesisBench;
    const std::filesystem::path shaderDir(BENCH_SHADER_DIR);
    const std::filesystem::path srcDir(BENCH_SOURCE_DIR);
    const std::filesystem::path glslDir = srcDir / "GlslShaders";
    const std::filesystem::path resultsDir = std::filesystem::path(BENCH_BINARY_DIR) / "results";
    std::filesystem::create_directories(resultsDir);

    Ccino::Context ctx;
    RHISettings settings{};
    settings.bUseSwapChain = false;
    settings.flightFrameCount = 1;
    if (!ctx.Init(settings)) {
        std::cerr << "Failed to init Ccino::Context\n";
        return 1;
    }

    std::vector<std::string> computeSpvPaths;
    if (!LoadBenchmarkShaderIRs(shaderDir, computeSpvPaths)) {
        std::cerr << "Failed to load benchmark ShaderIRs from " << shaderDir << "\n";
        return 1;
    }

    const std::string gpuName = ctx.GetRHIContext().GetCore().GetPhysicalDeviceProperties().deviceName;
    std::cout << "================================================================\n";
    std::cout << "CcinoGPU Graduation Thesis Benchmark Suite\n";
    std::cout << "GPU: " << gpuName << "\n";
    std::cout << "Loaded CcinoGPU Compute SPVs: " << computeSpvPaths.size() << "\n";
    std::cout << "================================================================\n\n";

    nlohmann::json report;
    report["gpu_name"] = gpuName;

    constexpr int kWarmup = 5;
    constexpr int kIters = 25;

    {
    NativeVulkanRunner native(ctx.GetRHIContext().GetCore(), glslDir.string());

    // =========================================================================
    // SUITE 1 & 5B: Functional Completeness & CPU/GPU Shared Parity
    // =========================================================================
    std::cout << "[Suite 1 & 5B] Functional Completeness & CPU/GPU Shared Parity...\n";
    FunctionalReport funcRep = RunCcinoFunctionalAndParity(ctx, (resultsDir / "unified_pipeline.bmp").string());
    std::cout << std::fixed << std::setprecision(6);
    std::cout << "  BDA Pointer Arithmetic + State-Machine Control Flow : "
              << (funcRep.pointerArithPass ? "PASS" : "FAIL")
              << " (maxErr=" << funcRep.pointerArithMaxErr << ")\n";
    std::cout << "  CPU/GPU Shared C++ Funcs & Templates (4096 elems)   : "
              << (funcRep.sharedParityPass ? "PASS" : "FAIL")
              << " (maxErr=" << funcRep.sharedParityMaxErr
              << ", hashMismatches=" << funcRep.sharedParityHashMismatches << ")\n";
    std::cout << "  Unified Compute -> Graphics Pipeline (1 VkInstance) : "
              << (funcRep.unifiedPipelinePass ? "PASS" : "FAIL")
              << " (litPixels=" << funcRep.unifiedNonBgPixels << ")\n\n";

    report["functional"] = {
        {"pointer_arith_pass", funcRep.pointerArithPass},
        {"pointer_arith_max_err", funcRep.pointerArithMaxErr},
        {"shared_parity_pass", funcRep.sharedParityPass},
        {"shared_parity_max_err", funcRep.sharedParityMaxErr},
        {"shared_parity_hash_mismatches", funcRep.sharedParityHashMismatches},
        {"unified_pipeline_pass", funcRep.unifiedPipelinePass},
        {"unified_non_bg_pixels", funcRep.unifiedNonBgPixels},
    };

    // =========================================================================
    // SUITE 2: Compute Performance (MatMul, Stencil, Reduction, Prefix Sum)
    // =========================================================================
    std::cout << std::fixed << std::setprecision(3);
    std::cout << "[Suite 2] Compute Performance (CcinoGPU vs Native Vulkan/GLSL)...\n";
    std::mt19937 rng(42);

    // --- 2A: MatMul (1024x1024 and 2048x2048 FP32) ---
    for (uint32_t N : {1024u, 2048u}) {
        std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
        std::vector<float> A(static_cast<size_t>(N) * N), B(static_cast<size_t>(N) * N);
        for (size_t i = 0; i < A.size(); ++i) { A[i] = dist(rng); B[i] = dist(rng); }

        std::vector<float> cNaive, cGlslTiled, cCcinoTiled, cCcinoOpt;
        const int mmIters = (N == 2048u) ? 10 : kIters;
        auto tGlslNaive  = native.RunMatMul(A, B, N, false, kWarmup, mmIters, cNaive);
        auto tGlslTiled  = native.RunMatMul(A, B, N, true,  kWarmup, mmIters, cGlslTiled);
        auto tCcinoTiled = RunCcinoMatMulTiled(ctx, A, B, N, kWarmup, mmIters, cCcinoTiled);
        auto tCcinoOpt   = RunCcinoMatMulOpt(ctx, A, B, N, kWarmup, mmIters, cCcinoOpt);

        float errTiled = 0.0f, errOpt = 0.0f;
        for (size_t i = 0; i < cNaive.size(); ++i) {
            errTiled = std::max(errTiled, std::abs(cNaive[i] - cCcinoTiled[i]));
            errOpt   = std::max(errOpt,   std::abs(cNaive[i] - cCcinoOpt[i]));
        }
        const double flops = 2.0 * double(N) * double(N) * double(N);
        std::cout << "  MatMul (" << N << "x" << N << " FP32):\n";
        std::cout << "    GLSL Naive Baseline   : median=" << tGlslNaive.medianMs  << " ms (" << (flops / (tGlslNaive.medianMs * 1e6))  << " GFLOPS)\n";
        std::cout << "    GLSL Tiled 16x16      : median=" << tGlslTiled.medianMs  << " ms (" << (flops / (tGlslTiled.medianMs * 1e6))  << " GFLOPS)\n";
        std::cout << "    CcinoGPU Tiled 16x16  : median=" << tCcinoTiled.medianMs << " ms (" << (flops / (tCcinoTiled.medianMs * 1e6)) << " GFLOPS) [maxErr=" << errTiled << "]\n";
        std::cout << "    CcinoGPU Opt 32x32 2x2: median=" << tCcinoOpt.medianMs   << " ms (" << (flops / (tCcinoOpt.medianMs * 1e6))   << " GFLOPS) [maxErr=" << errOpt << "]\n";

        report["compute"]["matmul_" + std::to_string(N)] = {
            {"N", N},
            {"glsl_naive_median_ms", tGlslNaive.medianMs},
            {"glsl_naive_mean_ms", tGlslNaive.meanMs},
            {"glsl_tiled_median_ms", tGlslTiled.medianMs},
            {"glsl_tiled_mean_ms", tGlslTiled.meanMs},
            {"ccino_tiled_median_ms", tCcinoTiled.medianMs},
            {"ccino_tiled_mean_ms", tCcinoTiled.meanMs},
            {"ccino_opt_median_ms", tCcinoOpt.medianMs},
            {"ccino_opt_mean_ms", tCcinoOpt.meanMs},
            {"ccino_opt_vs_glsl_naive_speedup", tGlslNaive.medianMs / tCcinoOpt.medianMs},
            {"ccino_opt_vs_glsl_tiled_speedup", tGlslTiled.medianMs / tCcinoOpt.medianMs},
            {"max_err_tiled", errTiled},
            {"max_err_opt", errOpt},
        };
    }

    // --- 2B: 2D 5x5 (25-Point) Gaussian Stencil (4096 x 4096 FP32) ---
    {
        constexpr uint32_t W = 4096u, H = 4096u;
        std::uniform_real_distribution<float> dist(0.0f, 1.0f);
        std::vector<float> grid(static_cast<size_t>(W) * H);
        for (auto& v : grid) v = dist(rng);

        std::vector<float> outGlslNaive, outGlslTiled, outCcinoTiled;
        auto tGlslNaive  = native.RunStencil(grid, W, H, false, kWarmup, kIters, outGlslNaive);
        auto tGlslTiled  = native.RunStencil(grid, W, H, true,  kWarmup, kIters, outGlslTiled);
        auto tCcinoTiled = RunCcinoStencilTiled(ctx, grid, W, H, kWarmup, kIters, outCcinoTiled);

        float maxErr = 0.0f;
        for (size_t i = 0; i < outGlslNaive.size(); ++i) {
            maxErr = std::max(maxErr, std::abs(outGlslNaive[i] - outCcinoTiled[i]));
        }
        const double bytesMoved = 2.0 * double(W) * double(H) * sizeof(float);
        std::cout << "  Stencil 9x9 81-pt (" << W << "x" << H << " FP32):\n";
        std::cout << "    GLSL Naive Global     : median=" << tGlslNaive.medianMs  << " ms (" << (bytesMoved / (tGlslNaive.medianMs * 1e6))  << " GB/s)\n";
        std::cout << "    GLSL Halo Tiled 24x25 : median=" << tGlslTiled.medianMs  << " ms (" << (bytesMoved / (tGlslTiled.medianMs * 1e6))  << " GB/s)\n";
        std::cout << "    CcinoGPU Halo 24x25   : median=" << tCcinoTiled.medianMs << " ms (" << (bytesMoved / (tCcinoTiled.medianMs * 1e6)) << " GB/s) [maxErr=" << maxErr << "]\n";

        report["compute"]["stencil"] = {
            {"width", W}, {"height", H}, {"taps", 81},
            {"glsl_naive_median_ms", tGlslNaive.medianMs},
            {"glsl_tiled_median_ms", tGlslTiled.medianMs},
            {"ccino_tiled_median_ms", tCcinoTiled.medianMs},
            {"ccino_vs_glsl_naive_speedup", tGlslNaive.medianMs / tCcinoTiled.medianMs},
            {"max_err", maxErr},
        };
    }

    // --- 2C: Parallel Reduction (67,108,864 uint32 = 256 MB) ---
    {
        constexpr uint32_t N = 1u << 26; // 67,108,864 elements (256 MB)
        std::uniform_int_distribution<uint32_t> dist(1u, 10u);
        std::vector<uint32_t> data(N);
        uint64_t cpuSum = 0;
        for (uint32_t i = 0; i < N; ++i) {
            data[i] = dist(rng);
            cpuSum += data[i];
        }

        uint32_t sumTree = 0, sumGlslSg = 0, sumCcinoSg = 0;
        auto tGlslTree  = native.RunReduceTree(data, kWarmup, kIters, sumTree);
        auto tGlslSg    = native.RunReduceSubgroup(data, kWarmup, kIters, sumGlslSg);
        auto tCcinoSg   = RunCcinoReduceSubgroup(ctx, data, kWarmup, kIters, sumCcinoSg);

        const double bytes = double(N) * sizeof(uint32_t);
        std::cout << "  Reduction (" << N << " uint32, 256 MB, cpuSum=" << cpuSum << "):\n";
        std::cout << "    GLSL Multi-Pass Tree  : median=" << tGlslTree.medianMs << " ms (" << (bytes / (tGlslTree.medianMs * 1e6)) << " GB/s) sum=" << sumTree << "\n";
        std::cout << "    GLSL Subgroup Atomic  : median=" << tGlslSg.medianMs   << " ms (" << (bytes / (tGlslSg.medianMs * 1e6))   << " GB/s) sum=" << sumGlslSg << "\n";
        std::cout << "    CcinoGPU Subgroup     : median=" << tCcinoSg.medianMs  << " ms (" << (bytes / (tCcinoSg.medianMs * 1e6))  << " GB/s) sum=" << sumCcinoSg
                  << " [" << (uint64_t(sumCcinoSg) == cpuSum ? "PASS" : "FAIL") << "]\n";

        report["compute"]["reduction"] = {
            {"N", N},
            {"cpu_sum", cpuSum},
            {"glsl_tree_median_ms", tGlslTree.medianMs},
            {"glsl_subgroup_median_ms", tGlslSg.medianMs},
            {"ccino_subgroup_median_ms", tCcinoSg.medianMs},
            {"ccino_vs_glsl_tree_speedup", tGlslTree.medianMs / tCcinoSg.medianMs},
            {"pass", uint64_t(sumCcinoSg) == cpuSum && uint64_t(sumTree) == cpuSum && uint64_t(sumGlslSg) == cpuSum},
        };
    }

    // --- 2D: Parallel Prefix Sum / Inclusive Scan (16,777,216 uint32 = 64 MB) ---
    {
        constexpr uint32_t N = 1u << 24; // 16,777,216 elements (64 MB)
        std::uniform_int_distribution<uint32_t> dist(1u, 10u);
        std::vector<uint32_t> data(N);
        std::vector<uint32_t> cpuScan(N);
        uint32_t running = 0;
        for (uint32_t i = 0; i < N; ++i) {
            data[i] = dist(rng);
            running += data[i];
            cpuScan[i] = running;
        }

        std::vector<uint32_t> scanGlslNaive, scanGlslSg, scanCcinoSg;
        auto tGlslNaive = native.RunPrefixSum(data, false, kWarmup, kIters, scanGlslNaive);
        auto tGlslSg    = native.RunPrefixSum(data, true,  kWarmup, kIters, scanGlslSg);
        auto tCcinoSg   = RunCcinoPrefixSumSubgroup(ctx, data, kWarmup, kIters, scanCcinoSg);

        uint32_t mismatches = 0;
        for (uint32_t i = 0; i < N; ++i) {
            if (scanCcinoSg[i] != cpuScan[i] || scanGlslNaive[i] != cpuScan[i] || scanGlslSg[i] != cpuScan[i]) {
                ++mismatches;
            }
        }
        std::cout << "  Prefix Sum / Inclusive Scan (" << N << " uint32, 64 MB):\n";
        std::cout << "    GLSL Shared Hillis-S  : median=" << tGlslNaive.medianMs << " ms\n";
        std::cout << "    GLSL Subgroup Scan    : median=" << tGlslSg.medianMs    << " ms\n";
        std::cout << "    CcinoGPU Subgroup Scan: median=" << tCcinoSg.medianMs   << " ms [mismatches=" << mismatches << "]\n\n";

        report["compute"]["prefix_sum"] = {
            {"N", N},
            {"glsl_naive_median_ms", tGlslNaive.medianMs},
            {"glsl_subgroup_median_ms", tGlslSg.medianMs},
            {"ccino_subgroup_median_ms", tCcinoSg.medianMs},
            {"ccino_vs_glsl_naive_speedup", tGlslNaive.medianMs / tCcinoSg.medianMs},
            {"mismatches", mismatches},
        };
    }

    // =========================================================================
    // SUITE 3: Rendering Performance (Path Tracing) & Rasterization Pixel Parity
    // =========================================================================
    std::cout << "[Suite 3] Rendering Performance (Path Tracing) & Rasterization Pixel Parity...\n";
    SceneMeshData scene = BuildCornellScene();

    // --- 3A: Hardware RayQuery Path Tracing (512x512, 32 SPP, 5 bounces) ---
    {
        PathTraceParams pt{};
        pt.width = 512u;
        pt.height = 512u;
        pt.spp = 32u;
        pt.maxBounces = 5u;
        pt.frameSeed = 7u;

        Ccino::Vec3 camPos(0.0f, 1.0f, 2.55f);
        Ccino::Vec3 target(0.0f, 1.0f, 0.0f);
        Ccino::Vec3 forward = Ccino::Normalize(target - camPos);
        Ccino::Vec3 right = Ccino::Normalize(Ccino::Cross(forward, Ccino::Vec3(0.0f, 1.0f, 0.0f)));
        Ccino::Vec3 up = Ccino::Cross(right, forward);
        float fovRad = glm::radians(46.0f);
        pt.camPos = Ccino::Vec4(camPos, std::tan(fovRad * 0.5f));
        pt.camForward = Ccino::Vec4(forward, static_cast<float>(pt.width) / static_cast<float>(pt.height));
        pt.camRight = Ccino::Vec4(right, 0.0f);
        pt.camUp = Ccino::Vec4(up, 0.0f);

        std::vector<uint8_t> rgbaGlslBase, rgbaGlslOpt, rgbaCcino;
        auto tGlslBase = native.RunPathTrace(scene, pt, false, kWarmup, kIters, rgbaGlslBase);
        auto tGlslOpt  = native.RunPathTrace(scene, pt, true,  kWarmup, kIters, rgbaGlslOpt);
        auto tCcinoPT  = RunCcinoPathTrace(ctx, scene, pt, kWarmup, kIters, rgbaCcino);

        WriteBmpRGBA((resultsDir / "pt_glsl_baseline.bmp").string(), pt.width, pt.height, rgbaGlslBase);
        WriteBmpRGBA((resultsDir / "pt_glsl_opt.bmp").string(), pt.width, pt.height, rgbaGlslOpt);
        WriteBmpRGBA((resultsDir / "pt_ccino.bmp").string(), pt.width, pt.height, rgbaCcino);

        ImageDiffMetrics ptDiff = CompareRGBA8(rgbaCcino, rgbaGlslOpt);
        std::cout << "  Path Tracing (" << pt.width << "x" << pt.height << ", " << pt.spp << " SPP, " << pt.maxBounces << " bounces):\n";
        std::cout << "    GLSL Baseline (Uniform, No RR): median=" << tGlslBase.medianMs << " ms (" << (1000.0 / tGlslBase.medianMs) << " FPS)\n";
        std::cout << "    GLSL Opt (Cosine IS + RR)     : median=" << tGlslOpt.medianMs  << " ms (" << (1000.0 / tGlslOpt.medianMs)  << " FPS)\n";
        std::cout << "    CcinoGPU (Cosine IS + RR)     : median=" << tCcinoPT.medianMs  << " ms (" << (1000.0 / tCcinoPT.medianMs)  << " FPS)\n";
        std::cout << "    CcinoGPU vs GLSL Opt Parity   : maxAbsDiff=" << ptDiff.maxAbsDiff
                  << ", MAE=" << ptDiff.mae << ", PSNR=" << ptDiff.psnrDb
                  << " dB, within1=" << ptDiff.within1Pct << "%\n";

        report["rendering"]["path_tracing"] = {
            {"width", pt.width}, {"height", pt.height}, {"spp", pt.spp}, {"max_bounces", pt.maxBounces},
            {"glsl_baseline_median_ms", tGlslBase.medianMs},
            {"glsl_opt_median_ms", tGlslOpt.medianMs},
            {"ccino_opt_median_ms", tCcinoPT.medianMs},
            {"ccino_vs_glsl_baseline_speedup", tGlslBase.medianMs / tCcinoPT.medianMs},
            {"parity_max_abs_diff", ptDiff.maxAbsDiff},
            {"parity_mae", ptDiff.mae},
            {"parity_psnr_db", ptDiff.psnrDb},
            {"parity_within1_pct", ptDiff.within1Pct},
        };
    }

    // --- 3B: 3D Lit Mesh Rasterization Pixel Consistency (512x512 RGBA8 + D32F) ---
    {
        constexpr uint32_t W = 512u, H = 512u;
        Ccino::Vec3 camPos(0.0f, 1.0f, 2.55f);
        Ccino::Mat4 view = glm::lookAt(camPos, Ccino::Vec3(0.0f, 1.0f, 0.0f), Ccino::Vec3(0.0f, 1.0f, 0.0f));
        Ccino::Mat4 proj = glm::perspective(glm::radians(46.0f), float(W) / float(H), 0.1f, 20.0f);
        proj[1][1] *= -1.0f; // Vulkan NDC Y-down

        RasterUniforms ubo{};
        ubo.mvp = proj * view;
        ubo.lightDir = Ccino::Vec4(Ccino::Normalize(Ccino::Vec3(0.25f, 0.92f, 0.30f)), 0.0f);
        ubo.viewPos = Ccino::Vec4(camPos, 1.0f);
        ubo.ambientColor = Ccino::Vec4(0.16f, 0.16f, 0.18f, 1.0f);
        ubo.lightColor = Ccino::Vec4(1.35f, 1.28f, 1.15f, 1.0f);

        std::vector<uint8_t> rgbaGlsl, rgbaCcino;
        auto tGlsl  = native.RunRaster(scene, ubo, W, H, kWarmup, kIters, rgbaGlsl);
        auto tCcino = RunCcinoRaster(ctx, scene, ubo, W, H, kWarmup, kIters, rgbaCcino);

        WriteBmpRGBA((resultsDir / "raster_glsl.bmp").string(), W, H, rgbaGlsl);
        WriteBmpRGBA((resultsDir / "raster_ccino.bmp").string(), W, H, rgbaCcino);

        ImageDiffMetrics rDiff = CompareRGBA8(rgbaCcino, rgbaGlsl);
        std::cout << "  3D Lit Rasterization (" << W << "x" << H << " RGBA8 + D32F):\n";
        std::cout << "    Native Vulkan VkPipeline : median=" << tGlsl.medianMs  << " ms\n";
        std::cout << "    CcinoGPU ShaderObject    : median=" << tCcino.medianMs << " ms\n";
        std::cout << "    Pixel Parity             : maxAbsDiff=" << rDiff.maxAbsDiff
                  << "/255, MAE=" << rDiff.mae << ", PSNR=" << rDiff.psnrDb
                  << " dB, exact=" << rDiff.exactMatchPct << "%, within1=" << rDiff.within1Pct << "%\n\n";

        report["rendering"]["rasterization"] = {
            {"width", W}, {"height", H},
            {"glsl_median_ms", tGlsl.medianMs},
            {"ccino_median_ms", tCcino.medianMs},
            {"max_abs_diff", rDiff.maxAbsDiff},
            {"mae", rDiff.mae},
            {"psnr_db", rDiff.psnrDb},
            {"exact_match_pct", rDiff.exactMatchPct},
            {"within1_pct", rDiff.within1Pct},
        };
    }

    // =========================================================================
    // SUITE 4: Compilation & VkPipelineCache Persistence Overhead
    // =========================================================================
    std::cout << "[Suite 4] Compilation & VkPipelineCache Persistence...\n";
    PipelineCacheMetrics pcMetrics = native.RunPipelineCacheBenchmark(
        computeSpvPaths, (resultsDir / "ccino_pipeline_cache.bin").string());
    std::cout << "  VkPipelineCache (" << pcMetrics.shaderCount << " CcinoGPU Compute SPVs, blob="
              << (pcMetrics.cacheBlobBytes / 1024.0) << " KB):\n";
    std::cout << "    No Cache (VK_NULL_HANDLE) : " << pcMetrics.noCacheColdMs << " ms\n";
    std::cout << "    Cold Cache Build + Save   : " << pcMetrics.cacheColdBuildMs << " ms\n";
    std::cout << "    Warm Disk Cache Rebuild   : " << pcMetrics.cacheWarmRebuildMs << " ms ("
              << pcMetrics.speedupWarmVsCold << "x speedup)\n\n";

    report["pipeline_cache"] = {
        {"shader_count", pcMetrics.shaderCount},
        {"cache_blob_bytes", pcMetrics.cacheBlobBytes},
        {"no_cache_cold_ms", pcMetrics.noCacheColdMs},
        {"cache_cold_build_ms", pcMetrics.cacheColdBuildMs},
        {"cache_warm_rebuild_ms", pcMetrics.cacheWarmRebuildMs},
        {"speedup_warm_vs_cold", pcMetrics.speedupWarmVsCold},
    };

    // Merge compile_metrics.json from BenchmarkShaderGen
    if (std::filesystem::exists(shaderDir / "compile_metrics.json")) {
        std::ifstream ifs(shaderDir / "compile_metrics.json");
        report["compilation"] = nlohmann::json::parse(ifs);
    }

    // =========================================================================
    // SUITE 5A: Productivity & SLOC Comparison
    // =========================================================================
    std::cout << "[Suite 5A] Programmability & SLOC Comparison...\n";
    const size_t slocShared = CountSLOC(srcDir / "SharedKernels.h");
    const size_t slocCcinoBench = CountSLOC(srcDir / "CcinoBenchmarks.cpp");
    const size_t slocNativeCpp = CountSLOC(srcDir / "NativeVulkanRunner.cpp");
    size_t slocGlslAll = 0;
    nlohmann::json glslPerFile = nlohmann::json::object();
    for (const auto& entry : std::filesystem::directory_iterator(glslDir)) {
        if (entry.is_regular_file()) {
            size_t n = CountSLOC(entry.path());
            glslPerFile[entry.path().filename().string()] = n;
            slocGlslAll += n;
        }
    }
    std::cout << "  SharedKernels.h (CPU+GPU single source) : " << slocShared << " SLOC\n";
    std::cout << "  CcinoBenchmarks.cpp (all passes+host)   : " << slocCcinoBench << " SLOC\n";
    std::cout << "  NativeVulkanRunner.cpp (Vulkan host)    : " << slocNativeCpp << " SLOC\n";
    std::cout << "  GlslShaders/* (13 separate GLSL files)  : " << slocGlslAll << " SLOC\n";
    std::cout << "  Total Native (Host+GLSL)                : " << (slocNativeCpp + slocGlslAll) << " SLOC\n";
    std::cout << "  Total CcinoGPU (Shared+Benchmarks)      : " << (slocShared + slocCcinoBench) << " SLOC\n";

    report["sloc"] = {
        {"shared_kernels_h", slocShared},
        {"ccino_benchmarks_cpp", slocCcinoBench},
        {"native_vulkan_runner_cpp", slocNativeCpp},
        {"glsl_shaders_total", slocGlslAll},
        {"glsl_per_file", glslPerFile},
        {"ccino_total", slocShared + slocCcinoBench},
        {"native_total", slocNativeCpp + slocGlslAll},
    };

    std::ofstream repOut(resultsDir / "benchmark_results.json", std::ios::binary | std::ios::trunc);
    repOut << report.dump(4) << '\n';
    std::cout << "\nSaved full JSON results to: " << (resultsDir / "benchmark_results.json") << "\n";
    } // Destroy NativeVulkanRunner before ctx.Destroy() destroys VkDevice

    ctx.Destroy();
    return 0;
}
