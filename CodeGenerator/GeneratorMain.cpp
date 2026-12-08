#include "CodeGenerator/CppParser.h"
#include "CodeGenerator/GloabalShaderTable.h"
#include "GLSLCompiler/GLSLCompiler.h"
#include "ShaderStruct/ShaderCommon.h"
#include "ShaderStruct/ShaderIR.h"

#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_set>
#include <vector>

int main() {

    Ccino::GlobalShaderTableManager shaderTableManager(
        (std::filesystem::path(CCINO_SHADER_DIR).parent_path() / Ccino::GlobalShaderTableManager::SHADER_TABLE_NAME).string());

    const std::filesystem::path compileCommands(CCINO_COMPILE_COMMAND_JSON_PATH);
    if (!std::filesystem::exists(compileCommands)) {
        std::cerr << "Compilation database not found: " << compileCommands << "\n";
        return 1;
    }

    const std::filesystem::path shaderDir(CCINO_SHADER_DIR);
    std::error_code ec;
    std::filesystem::create_directories(shaderDir, ec);
    if (ec) {
        std::cerr << "Failed to create shader directory: " << shaderDir << "\n";
        return 1;
    }

    std::cout << "Generating GLSL Code..." << std::endl;
    std::vector<Ccino::ShaderIR> shaderIRs = Ccino::CppParser::ParseFilePassShaders(compileCommands.string(), &shaderTableManager);

    auto compileStage = [&](const std::string& passName, const std::string& glsl, Ccino::ShaderType shaderType,
                            const std::filesystem::path& spvPath, std::string& spvPathOut, uint32_t& spvSizeOut) {
        try {
            const std::vector<uint32_t> spv = Ccino::GLSLCompiler::CompileToSpv(passName, glsl, shaderType);
            spvSizeOut = static_cast<uint32_t>(spv.size() * sizeof(uint32_t));

            std::ofstream spvStream(spvPath, std::ios::binary | std::ios::trunc);
            if (!spvStream) {
                std::cerr << "Failed to open SPV file for writing: " << spvPath << "\n";
                return false;
            }
            spvStream.write(reinterpret_cast<const char*>(spv.data()), static_cast<std::streamsize>(spvSizeOut));
            if (!spvStream) {
                std::cerr << "Failed to write SPV file: " << spvPath << "\n";
                return false;
            }
        } catch (const std::exception& e) {
            std::cerr << "Failed to compile GLSL to SPV for pass '" << passName << "':\n" << e.what() << "\n";
            return false;
        }
        spvPathOut = spvPath.generic_string();
        return true;
    };

    for (auto& shaderIR : shaderIRs) {
        if (shaderIR.passName.empty()) {
            std::cerr << "ShaderIR pass name is empty\n";
            return 1;
        }

        if (shaderIR.passType == Ccino::PassType::Compute) {
            const auto it = shaderIR.cs.find("in;");
            if (it == std::string::npos) {
                std::cerr << "Error: the compute shader doesn't have thread group size: " << shaderIR.passName << "\n";
                return 1;
            }
        }

        const std::filesystem::path outputPath = shaderDir / (shaderIR.passName + ".json");
        if (shaderIR.passType == Ccino::PassType::Compute) {
            if (!compileStage(shaderIR.passName, shaderIR.cs, Ccino::ShaderType::Compute,
                              shaderDir / (shaderIR.passName + ".spv"), shaderIR.csSpvPath, shaderIR.csSize)) {
                return 1;
            }
        } else {
            if (!compileStage(shaderIR.passName, shaderIR.vs, Ccino::ShaderType::Vertex,
                              shaderDir / (shaderIR.passName + ".vs.spv"), shaderIR.vsSpvPath, shaderIR.vsSize) ||
                !compileStage(shaderIR.passName, shaderIR.fs, Ccino::ShaderType::Fragment,
                              shaderDir / (shaderIR.passName + ".fs.spv"), shaderIR.fsSpvPath, shaderIR.fsSize)) {
                return 1;
            }
        }


        std::cout << " GLSL Compiling : " << shaderIR.passName << std::endl;

        std::ofstream os(outputPath, std::ios::binary | std::ios::trunc);
        if (!os) {
            std::cerr << "Failed to write " << outputPath << "\n";
            return 1;
        }
        os << nlohmann::json(shaderIR).dump(4) << '\n';
        if (!os) {
            std::cerr << "Failed to write " << outputPath << "\n";
            return 1;
        }
    }

    shaderTableManager.SaveTable();
    shaderTableManager.RemoveExtraFiles();

    return 0;
}
