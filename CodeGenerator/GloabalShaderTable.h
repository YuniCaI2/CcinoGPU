#pragma once
#include <unordered_map>
#include <string>
#include <nlohmann/json.hpp>
#include <unordered_set>
#include "ShaderStruct/ShaderIR.h"

//单例表，记录当前的Shader的状态方便Reload

namespace Ccino {
    struct GlobalShaderTable {
        //需要记录当前的GeneratorMain的mtime处理shader
        std::unordered_map<std::string, uint64_t> generatorMtimes;
        std::unordered_map<std::string, ShaderMeta> shaderMetas; //这里直接使用shader的name索引{shader_name}.json
        std::unordered_map<std::string, uint64_t> emptySourceMtimes; //记录解析过但无Shader的TU，避免每次重复解析
    };
    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(GlobalShaderTable, generatorMtimes, shaderMetas, emptySourceMtimes)
    //使用此类单独管理
    class GlobalShaderTableManager {
    public:
        static constexpr std::string_view SHADER_TABLE_NAME = "shader_table.json";
        static constexpr std::string_view GENERATOR_DIR_NAME = "CodeGenerator";
        static constexpr std::string_view GENERATOR_DIR_NAMES[] = { "CodeGenerator", "GLSLCompiler" };
        static uint64_t GetFileMtimeNs(const std::filesystem::path& path);

        GlobalShaderTableManager(const std::string& generatorPath);

        void UpdateShaderMetas(const std::unordered_map<std::string, ShaderMeta>& shaderMetas);
        void UpdateEmptySourceMtimes(const std::unordered_map<std::string, uint64_t>& emptySourceMtimes);
        void UpdateGeneratorMtimes();

        //Runtime时使用
        bool RuntimeNeedReload(std::vector<std::string>& filePaths); //通过当前的表的信息和当前的实际的文件树的信息进行比对. inout filePaths
        void RuntimeReloadAndSaveTable(); //根据当前实际的文件树刷新当前的Table并存储

        bool SaveTable(); //存储表
        bool IsValidGenerator();

        GlobalShaderTable GetTable() const {return table;}
        std::unordered_set<std::string> GetSkipCppSourceAbsolutePaths();
        void RemoveExtraFiles(); //删除多余的文件
    private:
        std::filesystem::path tablePath;
        GlobalShaderTable table;
    };
}
