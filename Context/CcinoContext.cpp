#include "Context/CcinoContext.h"
#include "RenderGraph.h"
#include "ShaderStruct/ShaderIR.h"
#include "RHI/RHIStruct.h"
#include "ShaderStruct/ShaderCommon.h"
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <istream>
#include <memory>
#include <utility>
#include <iostream>

namespace Ccino {
    bool Context::Run(const std::string& rgBuilderName) {
        if (m_isRunning) {
            std::cerr << "Only Support One RG Running !" << std::endl;
            return false;
        }
        auto it = m_rgBuilders.find(rgBuilderName);
        if (it == m_rgBuilders.end() || it->second == nullptr) {
            return false;
        }

        struct RunningGuard {
            std::atomic<bool>& flag;
            ~RunningGuard() { flag = false; }
        } guard{m_isRunning};

        m_isRunning = true;
        it->second->Run();
        return true;
    }

    bool Context::LoopRun(const std::string& rgBuilderName, RID presentTexture, const LoopHooks& hooks) {
        if (m_rgBuilders.contains(rgBuilderName) && m_rgBuilders[rgBuilderName] != nullptr) {
            m_rgBuilders[rgBuilderName]->LoopRun(presentTexture, hooks);
            return true;
        }
        return false;
    }

    bool Context::Init(const RHISettings& settings) {
        hasInit = true;
        m_rhiContext.Init(settings);

        //加载编译期生成的 ShaderIR JSON 与预编译 SPV
        std::filesystem::path shaderDir(CCINO_SHADER_DIR);

        auto loadSpv = [&](const std::string& recordedPath, const std::filesystem::path& fallbackPath,
                           std::string& code, uint32_t& size) {
            const std::filesystem::path spvFilePath = recordedPath.empty() ? fallbackPath : std::filesystem::path(recordedPath);
            std::ifstream spvFile(spvFilePath, std::ios::binary | std::ios::ate);
            if (!spvFile.is_open()) {
                std::cerr << "Error: failed to open precompiled SPV file: " << spvFilePath << std::endl;
                return false;
            }
            const std::streamsize spvByteSize = spvFile.tellg();
            if (spvByteSize <= 0 || (spvByteSize % sizeof(uint32_t)) != 0) {
                std::cerr << "Error: invalid precompiled SPV file size: " << spvFilePath << std::endl;
                return false;
            }
            spvFile.seekg(0, std::ios::beg);
            code.assign(static_cast<size_t>(spvByteSize), '\0');
            if (!spvFile.read(code.data(), spvByteSize)) {
                std::cerr << "Error: failed to read precompiled SPV file: " << spvFilePath << std::endl;
                return false;
            }
            size = static_cast<uint32_t>(spvByteSize);
            return true;
        };

        std::vector<ShaderIR> shaderIRs;
        for (const auto& entry : std::filesystem::directory_iterator(shaderDir)) {
            const std::filesystem::path& shaderPath = entry.path();
            if (!entry.is_regular_file() || shaderPath.extension() != ".json") {
                continue;
            }
            std::ifstream shaderFile(shaderPath);
            nlohmann::json shaderJson = nlohmann::json::parse(shaderFile);
            if (!shaderJson.is_object() || !shaderJson.contains("passName")) {
                continue;
            }
            auto shaderIR = shaderJson.get<ShaderIR>();
            if (shaderIR.passType == PassType::Compute) {
                if (!loadSpv(shaderIR.csSpvPath, shaderDir / (shaderIR.passName + ".spv"), shaderIR.cs, shaderIR.csSize)) {
                    return false;
                }
            } else {
                if (!loadSpv(shaderIR.vsSpvPath, shaderDir / (shaderIR.passName + ".vs.spv"), shaderIR.vs, shaderIR.vsSize) ||
                    !loadSpv(shaderIR.fsSpvPath, shaderDir / (shaderIR.passName + ".fs.spv"), shaderIR.fs, shaderIR.fsSize)) {
                    return false;
                }
            }

            shaderIRs.push_back(std::move(shaderIR));
        }

        //注册预编译好的 ShaderIR
        ShaderIRRegistry::Instance().RegisterAll(std::move(shaderIRs));
        return true;

        //初始化完毕
    }
    void Context::Destroy() {
        for (auto& [name, builder] : m_rgBuilders) {
            if (builder != nullptr) {
                builder->Destroy();
            }
        }
        m_rgBuilders.clear();
        m_rhiContext.Destroy();
    }

    RGBuilder* Context::CreateRGBuilder(const std::string& name) {
        //创建RGBuilder，若同名已存在则先销毁旧实例
        if (auto it = m_rgBuilders.find(name); it != m_rgBuilders.end() && it->second != nullptr) {
            it->second->Destroy();
        }

        auto builder = std::make_unique<RGBuilder>();
        builder->Init(&m_rhiContext);
        RGBuilder* rawPtr = builder.get();
        m_rgBuilders[name] = std::move(builder);
        return rawPtr;
    }

    bool Context::DestroyRGBuilder(const std::string& name) {
        auto it = m_rgBuilders.find(name);
        if (it == m_rgBuilders.end()) {
            return false;
        }
        if (it->second != nullptr) {
            it->second->Destroy();
        }
        m_rgBuilders.erase(it);
        return true;
    }

    RGBuilder* Context::GetRGBuilder(const std::string& name) {
        if (m_rgBuilders.contains(name)) {
            return m_rgBuilders[name].get();
        } else {
            return nullptr;
        }
    }
}
