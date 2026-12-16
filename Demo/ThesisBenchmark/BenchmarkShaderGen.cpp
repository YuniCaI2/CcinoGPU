#include "CodeGenerator/ASTGenerator.h"
#include "CodeGenerator/CppParser.h"
#include "CodeGenerator/GloabalShaderTable.h"
#include "GLSLCompiler/GLSLCompiler.h"
#include "ShaderStruct/ShaderCommon.h"
#include "ShaderStruct/ShaderIR.h"

#include <clang/ASTMatchers/ASTMatchFinder.h>
#include <clang/ASTMatchers/ASTMatchers.h>
#include <clang/Tooling/Tooling.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace {
    struct ProbeResult {
        std::string feature;
        bool supported = false;
        std::string note;
    };

    class StmtProbeCallback : public clang::ast_matchers::MatchFinder::MatchCallback {
    public:
        void run(const clang::ast_matchers::MatchFinder::MatchResult& result) override {
            const auto* fn = result.Nodes.getNodeAs<clang::FunctionDecl>("probeFn");
            if (!fn || !fn->hasBody()) return;
            Ccino::ASTGenerator gen;
            auto lowered = gen.ProcessClangStmt(fn->getBody());
            if (!lowered) {
                emittedEmpty = true;
                return;
            }
            emitted = lowered->EmitGLSL();
            // Empty compound body "{\n}\n" indicates child statement was rejected
            if (emitted.find("switch") != std::string::npos ||
                emitted.find("goto") != std::string::npos ||
                emitted.find("return 4") != std::string::npos) {
                matchedConstruct = true;
            }
        }
        std::string emitted;
        bool emittedEmpty = false;
        bool matchedConstruct = false;
    };

    ProbeResult RunASTProbe(const std::string& feature, const std::string& snippet) {
        using namespace clang::ast_matchers;
        StmtProbeCallback cb;
        MatchFinder finder;
        finder.addMatcher(functionDecl(hasName("ProbeKernel"), isDefinition()).bind("probeFn"), &cb);
        auto factory = clang::tooling::newFrontendActionFactory(&finder);
        clang::tooling::runToolOnCodeWithArgs(
            factory->create(),
            snippet,
            {"-std=c++20", "-resource-dir=" CCINO_CLANG_RESOURCE_DIR});

        ProbeResult r;
        r.feature = feature;
        r.supported = (!cb.emittedEmpty && cb.matchedConstruct);
        r.note = r.supported ? "Lowered to GLSL cleanly" : "Unsupported in current ASTGenerator_Stmt/Expr";
        return r;
    }

    std::string ReadTextFile(const std::filesystem::path& p) {
        std::ifstream ifs(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
} // namespace

int main() {
    const std::filesystem::path compileCommands(BENCH_COMPILE_COMMANDS);
    const std::filesystem::path shaderDir(BENCH_SHADER_DIR);
    const std::filesystem::path tablePath = shaderDir.parent_path() / "bench_shader_table.json";

    if (!std::filesystem::exists(compileCommands)) {
        std::cerr << "Compilation database not found: " << compileCommands << "\n";
        return 1;
    }

    std::error_code ec;
    std::filesystem::remove(tablePath, ec);
    std::filesystem::create_directories(shaderDir, ec);

    // 1. Cold C++ AST -> GLSL transpilation
    Ccino::GlobalShaderTableManager tableMgr(tablePath.string());
    const auto tAstStart = std::chrono::steady_clock::now();
    std::vector<Ccino::ShaderIR> shaderIRs = Ccino::CppParser::ParseFilePassShaders(compileCommands.string(), &tableMgr);
    const auto tAstEnd = std::chrono::steady_clock::now();
    const double astTotalMs = std::chrono::duration<double, std::milli>(tAstEnd - tAstStart).count();

    if (shaderIRs.empty()) {
        std::cerr << "Error: ParseFilePassShaders returned 0 shaders!\n";
        return 1;
    }

    // 2. Compile each generated GLSL shader to SPIR-V 1.6 and time per-pass glslang cost
    nlohmann::json metricsJson;
    metricsJson["ccino_ast_cold_total_ms"] = astTotalMs;
    metricsJson["ccino_shader_count"] = shaderIRs.size();
    metricsJson["ccino_passes"] = nlohmann::json::array();

    double totalGlslToSpvMs = 0.0;

    auto compileStage = [&](const std::string& passName,
                            const std::string& glsl,
                            Ccino::ShaderType shaderType,
                            const std::filesystem::path& glslOutPath,
                            const std::filesystem::path& spvOutPath,
                            std::string& spvPathOut,
                            uint32_t& spvSizeOut,
                            double& stageMsOut) -> bool {
        {
            std::ofstream glslOut(glslOutPath, std::ios::binary | std::ios::trunc);
            glslOut << glsl;
        }
        try {
            const auto t0 = std::chrono::steady_clock::now();
            const std::vector<uint32_t> spv = Ccino::GLSLCompiler::CompileToSpv(passName, glsl, shaderType);
            const auto t1 = std::chrono::steady_clock::now();
            stageMsOut = std::chrono::duration<double, std::milli>(t1 - t0).count();
            spvSizeOut = static_cast<uint32_t>(spv.size() * sizeof(uint32_t));

            std::ofstream spvStream(spvOutPath, std::ios::binary | std::ios::trunc);
            spvStream.write(reinterpret_cast<const char*>(spv.data()), static_cast<std::streamsize>(spvSizeOut));
            spvPathOut = spvOutPath.generic_string();
            return static_cast<bool>(spvStream);
        } catch (const std::exception& e) {
            std::cerr << "GLSL->SPV compile failed for " << passName << ":\n" << e.what() << "\n";
            return false;
        }
    };

    for (auto& ir : shaderIRs) {
        nlohmann::json entry;
        entry["passName"] = ir.passName;
        entry["passType"] = (ir.passType == Ccino::PassType::Compute) ? "Compute" : "Graphics";

        if (ir.passType == Ccino::PassType::Compute) {
            double csMs = 0.0;
            if (!compileStage(ir.passName, ir.cs, Ccino::ShaderType::Compute,
                              shaderDir / (ir.passName + ".comp.glsl"),
                              shaderDir / (ir.passName + ".spv"),
                              ir.csSpvPath, ir.csSize, csMs)) {
                return 1;
            }
            totalGlslToSpvMs += csMs;
            entry["glslBytes"] = ir.cs.size();
            entry["spvBytes"] = ir.csSize;
            entry["glslToSpvMs"] = csMs;
        } else {
            double vsMs = 0.0, fsMs = 0.0;
            if (!compileStage(ir.passName + "_VS", ir.vs, Ccino::ShaderType::Vertex,
                              shaderDir / (ir.passName + ".vert.glsl"),
                              shaderDir / (ir.passName + ".vs.spv"),
                              ir.vsSpvPath, ir.vsSize, vsMs) ||
                !compileStage(ir.passName + "_FS", ir.fs, Ccino::ShaderType::Fragment,
                              shaderDir / (ir.passName + ".frag.glsl"),
                              shaderDir / (ir.passName + ".fs.spv"),
                              ir.fsSpvPath, ir.fsSize, fsMs)) {
                return 1;
            }
            totalGlslToSpvMs += (vsMs + fsMs);
            entry["glslBytes"] = ir.vs.size() + ir.fs.size();
            entry["spvBytes"] = ir.vsSize + ir.fsSize;
            entry["glslToSpvMs"] = vsMs + fsMs;
        }

        std::ofstream os(shaderDir / (ir.passName + ".json"), std::ios::binary | std::ios::trunc);
        os << nlohmann::json(ir).dump(4) << '\n';
        metricsJson["ccino_passes"].push_back(entry);
    }

    tableMgr.SaveTable();
    metricsJson["ccino_glsl_to_spv_total_ms"] = totalGlslToSpvMs;
    metricsJson["ccino_cold_end_to_end_ms"] = astTotalMs + totalGlslToSpvMs;

    // 3. Warm Incremental Cache Re-Check (GlobalShaderTableManager mtime skip)
    Ccino::GlobalShaderTableManager warmTableMgr(tablePath.string());
    const auto tWarm0 = std::chrono::steady_clock::now();
    std::vector<Ccino::ShaderIR> warmIRs = Ccino::CppParser::ParseFilePassShaders(compileCommands.string(), &warmTableMgr);
    const auto tWarm1 = std::chrono::steady_clock::now();
    const double warmIncrementalMs = std::chrono::duration<double, std::milli>(tWarm1 - tWarm0).count();
    metricsJson["ccino_warm_incremental_ms"] = warmIncrementalMs;
    metricsJson["ccino_warm_recompiled_count"] = warmIRs.size();

    // 4. Native GLSL Reference Shaders -> SPIR-V Compile Time Benchmark
    const std::filesystem::path glslDir = std::filesystem::path(BENCH_SOURCE_DIR) / "GlslShaders";
    const std::vector<std::pair<std::string, Ccino::ShaderType>> nativeShaders = {
        {"matmul_naive.comp",       Ccino::ShaderType::Compute},
        {"matmul_tiled.comp",       Ccino::ShaderType::Compute},
        {"stencil_naive.comp",      Ccino::ShaderType::Compute},
        {"stencil_tiled.comp",      Ccino::ShaderType::Compute},
        {"reduce_tree.comp",        Ccino::ShaderType::Compute},
        {"reduce_subgroup.comp",    Ccino::ShaderType::Compute},
        {"scan_block_naive.comp",   Ccino::ShaderType::Compute},
        {"scan_block_subgroup.comp",Ccino::ShaderType::Compute},
        {"scan_add_offset.comp",    Ccino::ShaderType::Compute},
        {"pathtrace_baseline.comp", Ccino::ShaderType::Compute},
        {"pathtrace_opt.comp",      Ccino::ShaderType::Compute},
        {"raster.vert",             Ccino::ShaderType::Vertex},
        {"raster.frag",             Ccino::ShaderType::Fragment},
    };
    metricsJson["native_glsl"] = nlohmann::json::array();
    double nativeTotalMs = 0.0;
    for (const auto& [fname, stage] : nativeShaders) {
        std::string src = ReadTextFile(glslDir / fname);
        const auto t0 = std::chrono::steady_clock::now();
        auto spv = Ccino::GLSLCompiler::CompileToSpv(fname, src, stage);
        const auto t1 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        nativeTotalMs += ms;
        metricsJson["native_glsl"].push_back({
            {"file", fname},
            {"glslBytes", src.size()},
            {"spvBytes", spv.size() * sizeof(uint32_t)},
            {"glslToSpvMs", ms},
        });
    }
    metricsJson["native_glsl_total_ms"] = nativeTotalMs;

    // 5. Honest AST Transpiler Feature Probes (switch / goto / NTTP value expr)
    std::vector<ProbeResult> probes;
    probes.push_back(RunASTProbe("SwitchStmt (switch/case)", R"(
        int ProbeKernel(int x) {
            switch (x) {
                case 1: return 10;
                default: return 20;
            }
        }
    )"));
    probes.push_back(RunASTProbe("GotoStmt (goto/label)", R"(
        int ProbeKernel(int x) {
            if (x > 0) goto done;
            x = x + 1;
        done:
            return x;
        }
    )"));
    probes.push_back(RunASTProbe("SubstNonTypeTemplateParmExpr (NTTP value in body)", R"(
        template<int N>
        int Helper() { return N; }
        int ProbeKernel() { return Helper<4>(); }
    )"));

    metricsJson["ast_probes"] = nlohmann::json::array();
    for (const auto& p : probes) {
        metricsJson["ast_probes"].push_back({
            {"feature", p.feature},
            {"supported", p.supported},
            {"note", p.note},
        });
    }

    std::ofstream metricsOut(shaderDir / "compile_metrics.json", std::ios::binary | std::ios::trunc);
    metricsOut << metricsJson.dump(4) << '\n';

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "=== BenchmarkShaderGen Summary ===\n";
    std::cout << "Generated CcinoGPU shaders : " << shaderIRs.size() << "\n";
    std::cout << "Cold C++ AST -> GLSL       : " << astTotalMs << " ms\n";
    std::cout << "Cold GLSL -> SPIR-V        : " << totalGlslToSpvMs << " ms\n";
    std::cout << "Cold End-to-End Total      : " << (astTotalMs + totalGlslToSpvMs) << " ms\n";
    std::cout << "Warm Incremental Check     : " << warmIncrementalMs << " ms (recompiled=" << warmIRs.size() << ")\n";
    std::cout << "Native GLSL -> SPIR-V (" << nativeShaders.size() << " files): " << nativeTotalMs << " ms\n";
    for (const auto& p : probes) {
        std::cout << "AST Probe [" << p.feature << "]: " << (p.supported ? "SUPPORTED" : "NOT YET SUPPORTED") << " (" << p.note << ")\n";
    }
    return 0;
}
