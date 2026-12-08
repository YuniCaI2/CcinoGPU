#pragma once
#include <clang/AST/ASTContext.h>
#include <clang/AST/ExprCXX.h>
#include <string>
#include <vector>
#include "CodeGenerator/GloabalShaderTable.h"
#include "ShaderStruct/ShaderIR.h"


namespace Ccino
{
    struct ThreadGroupSize;
    class CppParser
    {
    public:
        // 外部主入口：运行一次 ClangTool 解析该文件，在 MatchCallback 回调里直接把匹配到的所有 Lambda 转成 ShaderIR 返回
        static std::vector<ShaderIR> ParseFilePassShaders(const std::string& compileCommandJsonPath, GlobalShaderTableManager* globalShaderTableManager = nullptr);

        // 内部 AST 处理函数（在 MatchFinder::MatchCallback::run 内部调用，此时 AST 存活）：
        static ShaderIR ProcessComputeShader(const clang::LambdaExpr* lambda, clang::ASTContext& context, const std::string& passName, ThreadGroupSize threadGroupSize);
        static ShaderIR ProcessComputeShaderVariants(const std::vector<clang::LambdaExpr*>& lambdas, clang::ASTContext& context, const std::string& passName, ThreadGroupSize threadGroupSize);
        static ShaderIR ProcessGraphicsShader(const clang::LambdaExpr* vsLambda, const clang::LambdaExpr* fsLambda, clang::ASTContext& context, const std::string& passName);
        static ShaderIR ProcessGraphicsShaderVariants(const std::vector<clang::LambdaExpr*>& vsLambda, const clang::LambdaExpr* fsLambda, clang::ASTContext& context, const std::string& passName);
    private:
        static std::string GenerateCommonHeader();
        static std::string GenerateComputeShaderHeader(Ccino::ThreadGroupSize size);
    };
}
