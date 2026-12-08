#include "CodeGenerator/GloabalShaderTable.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <chrono>
#include <filesystem>
#include <unordered_set>

namespace Ccino {
    uint64_t GlobalShaderTableManager::GetFileMtimeNs(const std::filesystem::path& path) {
        std::error_code ec;
        const auto ftime = std::filesystem::last_write_time(path, ec);
        if (ec) {
            return 0;
        }
        const auto sysTime = std::chrono::clock_cast<std::chrono::system_clock>(ftime);
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            sysTime.time_since_epoch()).count();
        return ns > 0 ? static_cast<uint64_t>(ns) : 0;
    }

    GlobalShaderTableManager::GlobalShaderTableManager(const std::string& generatorPath)
        : tablePath(generatorPath) {
        if (tablePath.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(tablePath.parent_path(), ec);
        }
        if (!std::filesystem::exists(tablePath)) {
            std::ofstream file(tablePath, std::ios::out | std::ios::trunc);
            if (file.is_open()) {
                GlobalShaderTable emptyTable;
                file << nlohmann::json(emptyTable).dump();
            }
            file.close();
        }
        std::ifstream file(tablePath);
        try {
            auto json = nlohmann::json::parse(file);
            table = json.get<GlobalShaderTable>();
        } catch (const nlohmann::json::exception&) {
            table = {}; //表损坏或结构变化时清空, 退化为全量生成
        }
    }

    void GlobalShaderTableManager::UpdateShaderMetas(const std::unordered_map<std::string, ShaderMeta>& shaderMetas) {
        table.shaderMetas = shaderMetas;
    }

    void GlobalShaderTableManager::UpdateEmptySourceMtimes(const std::unordered_map<std::string, uint64_t>& emptySourceMtimes) {
        table.emptySourceMtimes = emptySourceMtimes;
    }

    void GlobalShaderTableManager::UpdateGeneratorMtimes() {
        table.generatorMtimes.clear();
        for (const auto& dirName : GENERATOR_DIR_NAMES) {
            const auto dirPath = std::filesystem::path(CCINO_PROJECT_DIR) / dirName;
            if (!std::filesystem::exists(dirPath)) continue;
            for (auto& file : std::filesystem::directory_iterator(dirPath)) {
                if (!file.is_regular_file()) continue;
                auto relPath = std::filesystem::relative(file, CCINO_PROJECT_DIR); //与IsValidGenerator的key保持一致
                table.generatorMtimes[relPath.generic_string()] = GetFileMtimeNs(file);
            }
        }
    }

    bool GlobalShaderTableManager::RuntimeNeedReload(std::vector<std::string>& filePaths) {
        //首先检查是否有变换
        std::unordered_set<std::string> needReloadCppSources;
        for (auto& [shaderName, shaderMeta] : table.shaderMetas) {
            auto shaderMainPath = std::filesystem::path(CCINO_PROJECT_DIR) / shaderMeta.cppSourcePath;
            if (!std::filesystem::exists(shaderMainPath)) {
                throw std::runtime_error("Shader main path does not exist: " + shaderMainPath.string() + ". Please recompile project.");
            } else {
                if (GetFileMtimeNs(shaderMainPath) != shaderMeta.mtime) {
                    needReloadCppSources.insert(shaderMainPath.generic_string());
                }
                if (!needReloadCppSources.contains(shaderMainPath.generic_string())) {
                    for (auto& [depName, depMtime] : shaderMeta.dependencyPaths) {
                        auto depPath = std::filesystem::path(CCINO_PROJECT_DIR) / depName;
                        if (GetFileMtimeNs(depPath) != depMtime) {
                            needReloadCppSources.insert(shaderMainPath.generic_string());
                            break;
                        }
                    }
                }
            }
        }
        filePaths.assign(needReloadCppSources.begin(), needReloadCppSources.end());
        return !filePaths.empty();
    }

    void GlobalShaderTableManager::RuntimeReloadAndSaveTable() {
        for (auto& [shaderName, shaderMeta] : table.shaderMetas) {
            auto shaderMainPath = std::filesystem::path(CCINO_PROJECT_DIR) / shaderMeta.cppSourcePath;
            if (!std::filesystem::exists(shaderMainPath)) {
                throw std::runtime_error("Shader main path does not exist: " + shaderMainPath.string() + ". Please recompile project.");
            } else {
                shaderMeta.mtime = GetFileMtimeNs(shaderMainPath);
                for (auto& [depName, depMtime] : shaderMeta.dependencyPaths) {
                    auto depPath = std::filesystem::path(CCINO_PROJECT_DIR) / depName;
                    depMtime = GetFileMtimeNs(depPath);
                }
            }
        }

        //Save
        if (!SaveTable()) {
            throw std::runtime_error("Failed to save shader table.");
        }
    }

    bool GlobalShaderTableManager::SaveTable() {
        if (tablePath.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(tablePath.parent_path(), ec);
        }
        std::ofstream ofs(tablePath, std::ofstream::trunc);
        if (!ofs.is_open()) return false;
        ofs << nlohmann::json(table).dump();
        ofs.close();
        return true;
    }

    bool GlobalShaderTableManager::IsValidGenerator() {
        if (table.generatorMtimes.empty()) return false;
        std::vector<std::string> currentFiles;
        for (const auto& dirName : GENERATOR_DIR_NAMES) {
            const auto dirPath = std::filesystem::path(CCINO_PROJECT_DIR) / dirName;
            if (!std::filesystem::exists(dirPath)) continue;
            for (auto& file : std::filesystem::directory_iterator(dirPath)) {
                if (file.is_regular_file()) {
                    currentFiles.push_back(file.path().generic_string());
                }
            }
        }
        if (table.generatorMtimes.size() != currentFiles.size()) {
            return false;
        }

        for (size_t i = 0; i < currentFiles.size(); i++) {
            auto relPath = std::filesystem::relative(currentFiles[i], CCINO_PROJECT_DIR);
            if (table.generatorMtimes.contains(relPath.generic_string())) {
                if (table.generatorMtimes[relPath.generic_string()] != GetFileMtimeNs(std::filesystem::path(CCINO_PROJECT_DIR) / relPath)) {
                    return false;
                }
            } else {
                return false;
            }
        }

        return true;
    }

    std::unordered_set<std::string> GlobalShaderTableManager::GetSkipCppSourceAbsolutePaths() {
        if (!IsValidGenerator()) return {};
        std::unordered_set<std::string> skipSources;
        std::unordered_set<std::string> dirtySources;
        const std::filesystem::path shaderDir(CCINO_SHADER_DIR);
        for (auto& [shaderName, shaderMeta] : table.shaderMetas) {
            auto shaderMainPath = std::filesystem::path(CCINO_PROJECT_DIR) / shaderMeta.cppSourcePath;
            const std::string key = shaderMainPath.generic_string();
            if (!std::filesystem::exists(shaderMainPath) ||
                !std::filesystem::exists(shaderDir / (shaderName + ".json")) ||
                GetFileMtimeNs(shaderMainPath) != shaderMeta.mtime) {
                skipSources.erase(key);
                dirtySources.insert(key);
                continue;
            }
            bool skip = !dirtySources.contains(key);
            if (skip) {
                for (auto& [depName, depMtime] : shaderMeta.dependencyPaths) {
                    auto depPath = std::filesystem::path(CCINO_PROJECT_DIR) / depName;
                    if (GetFileMtimeNs(depPath) != depMtime) {
                        skipSources.erase(key);
                        dirtySources.insert(key);
                        skip = false;
                        break;
                    }
                }
            }
            if (skip) {
                skipSources.insert(key);
            }
        }
        for (auto& [relPath, mtime] : table.emptySourceMtimes) {
            auto sourcePath = std::filesystem::path(CCINO_PROJECT_DIR) / relPath;
            const std::string key = sourcePath.generic_string();
            if (!dirtySources.contains(key) && std::filesystem::exists(sourcePath) && GetFileMtimeNs(sourcePath) == mtime) {
                skipSources.insert(key);
            }
        }
        return skipSources;
    }

    void GlobalShaderTableManager::RemoveExtraFiles() {
        std::unordered_set<std::string> validFiles;
        for (const auto& [passName, _] : table.shaderMetas) {
            for (const char* suffix : {".json", ".spv", ".vs.spv", ".fs.spv"}) {
                validFiles.insert(passName + suffix);
            }
        }

        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(CCINO_SHADER_DIR, ec)) {
            if (!entry.is_regular_file()) {
                continue;
            }
            const std::filesystem::path& path = entry.path();
            if (validFiles.contains(path.filename().string())) {
                continue;
            }
            if (path.extension() == ".spv") {
                std::filesystem::remove(path, ec);
                continue;
            }
            if (path.extension() != ".json") {
                continue;
            }

            std::ifstream input(path, std::ios::binary);
            nlohmann::json existing;
            try {
                existing = nlohmann::json::parse(input);
            } catch (const nlohmann::json::exception&) {
                continue;
            }
            input.close(); //Windows下文件句柄未关闭时remove会失败
            if (existing.is_object() && existing.contains("passName") &&
                (existing.contains("cs") || existing.contains("glsl"))) {
                std::filesystem::remove(path, ec);
            }
        }
    }
}
