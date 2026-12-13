#include "CppParser.h"
#include "ASTGenerator.h"
#include "CodeGenerator/GloabalShaderTable.h"
#include "Utils/ThreadPoo.h"
#include "GLSLAST.h"
#include "ShaderStruct/ShaderCommon.h"
#include "ShaderStruct/UniformData.h"
#include "SignatureFlattener.h"
#include "ShaderStruct/ShaderIR.h"
#include <algorithm>
#include <clang/AST/APValue.h>
#include <clang/AST/ASTContext.h>
#include <clang/AST/Decl.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/AST/ExprCXX.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/AST/Stmt.h>
#include <clang/AST/TemplateBase.h>
#include <clang/AST/Type.h>
#include <clang/ASTMatchers/ASTMatchFinder.h>
#include <clang/ASTMatchers/ASTMatchers.h>
#include <clang/Basic/FileEntry.h>
#include <clang/Basic/SourceManager.h>
#include <clang/Tooling/ArgumentsAdjusters.h>
#include <clang/Tooling/CompilationDatabase.h>
#include <clang/Tooling/JSONCompilationDatabase.h>
#include <clang/Tooling/Tooling.h>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <iterator>
#include <llvm/Support/Casting.h>
#include <llvm/Support/raw_ostream.h>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {
    //翻译单元级依赖检索, 第一个是翻译单源主文件CppSource
    inline Ccino::ShaderMeta CollectTUShaderMeta(const clang::SourceManager& sm, const std::filesystem::path& projectRoot) {
            std::unordered_set<std::string> seen;
            std::vector<std::string> deps;
            const std::string normalizedRoot = std::filesystem::weakly_canonical(projectRoot).lexically_normal().generic_string();

            for (unsigned i = 0, n = sm.local_sloc_entry_size(); i < n; ++i) {
                const clang::SrcMgr::SLocEntry& entry = sm.getLocalSLocEntry(i);
                if (!entry.isFile()) {
                    continue;
                }
                const clang::SrcMgr::FileInfo& fileInfo = entry.getFile();
                // 过滤掉系统头文件（C_System / C_ExternCSystem）
                if (fileInfo.getFileCharacteristic() != clang::SrcMgr::C_User) {
                    continue;
                }
                const clang::FileEntry* fe = sm.getFileEntryForSLocEntry(entry);
                if (!fe) {
                    continue;
                }
                llvm::StringRef rawName = fe->tryGetRealPathName();
                if (rawName.empty()) {
                    throw std::runtime_error("FileEntry has no real path!");
                }
                std::filesystem::path absPath = std::filesystem::weakly_canonical(rawName.str()); //标准化并且转换为绝对路径
                std::string genericPath = absPath.generic_string();
                // 过滤非项目目录或第三方目录
                if (genericPath.find("/ThirdPart/") != std::string::npos) {
                    continue;
                }
                if (!genericPath.starts_with(normalizedRoot)) {
                    continue;
                }
                std::string relPath = std::filesystem::relative(absPath, projectRoot).generic_string(); //相对Project的路径
                if (seen.insert(relPath).second) {
                    deps.push_back(std::move(relPath));
                }
            }

            Ccino::ShaderMeta meta;
            std::string projectPath = CCINO_PROJECT_DIR;
            meta.mtime = Ccino::GlobalShaderTableManager::GetFileMtimeNs(projectRoot / std::filesystem::path(deps[0]));
            meta.cppSourcePath = deps.empty() ? "" : deps[0];
            meta.dependencyPaths = {};
            for (int i = 1; i < deps.size(); ++i) {
                meta.dependencyPaths[deps[i]] = Ccino::GlobalShaderTableManager::GetFileMtimeNs(projectRoot / std::filesystem::path(deps[i]));
            }
            return meta;
    }

    inline std::string ExtractMethodDeclFixString(const clang::CXXMethodDecl* passMethod, uint32_t index) {
        if (!passMethod) return {};
        std::string result = "";
        const auto* args = passMethod->getTemplateSpecializationArgs();
        if (!args || index >= args->size()) return {};
        const clang::TemplateArgument& arg0 = args->get(index);

        const clang::APValue* structValPtr = Ccino::ASTGenerator::ExtractStructuralAPValue(arg0);
        if (!structValPtr) {
            llvm::errs() << "Can't Find Lambda In AddPass! \n";
            return {};
        }

        //这里获取FixString
        const clang::APValue& structVal = *structValPtr;
        if (!structVal.isStruct() || structVal.getStructNumFields() == 0) return {};

        const clang::APValue& charArray = structVal.getStructField(0);
        if (!charArray.isArray()) return {};

        uint32_t len = charArray.getArrayInitializedElts(); //得到真实传入的数组的长度，而不是整个char array的长度
        for (unsigned i = 0; i < len; ++i) {
            char c = static_cast<char>(charArray.getArrayInitializedElt(i).getInt().getZExtValue());
            if (c == '\0') break; // 遇到末尾 '\0' 停止
            result.push_back(c);
        }

        return result;
    }

    inline std::string ExtractPassName(const clang::CXXMethodDecl* passMethod) {
        return ExtractMethodDeclFixString(passMethod, 0);
    }

    class ComputePassShaderCollector : public clang::ast_matchers::MatchFinder::MatchCallback {
    public:
        void run(const clang::ast_matchers::MatchFinder::MatchResult& result) override {
            if (!result.Context) return;

            const auto* csLambda      = result.Nodes.getNodeAs<clang::LambdaExpr>("csLambda");
            const auto* addPassMethod = result.Nodes.getNodeAs<clang::CXXMethodDecl>("addPassMethod");
            const auto* addCSMethod   = result.Nodes.getNodeAs<clang::CXXMethodDecl>("addCSMethod");
            const auto* addCSCall     = result.Nodes.getNodeAs<clang::CXXMemberCallExpr>("addCSCall");
            if (!csLambda || !addPassMethod || !addCSMethod || !addCSCall) return;

            //需要保证 AddCS 调用点在主要文件中 (允许复用的 Lambda 定义在头文件中)
            if (!result.SourceManager->isWrittenInMainFile(addCSCall->getBeginLoc())) {
                return;
            }

            std::string passName = ExtractPassName(addPassMethod);
            std::string variantName = ExtractMethodDeclFixString(addCSMethod, 1);
            std::string shaderKey = Ccino::MakeVariantShaderKey(passName, variantName);
            if (!seenShaderKeys.insert(shaderKey).second) {
                llvm::errs() << "Warning: duplicate compute shader variant key '" << shaderKey << "'\n";
            }

            Ccino::ThreadGroupSize threadGroupSize = ExtractGroupSize(addCSMethod);
            // 趁 ASTContext 存活，直接生成 ShaderIR
            shaderIRs.push_back(Ccino::CppParser::ProcessComputeShader(
                csLambda, *result.Context, shaderKey, threadGroupSize));

        }

        Ccino::ThreadGroupSize ExtractGroupSize(const clang::CXXMethodDecl* passMethod) { //成员函数声明
            Ccino::ThreadGroupSize size = {1, 1, 1};
            if (!passMethod) return size;
            const auto* args = passMethod->getTemplateSpecializationArgs();
            if (!args || args->size() == 0) return size;
            const clang::TemplateArgument& arg0 = args->get(0);

            const clang::APValue* structValPtr = Ccino::ASTGenerator::ExtractStructuralAPValue(arg0);
            if (!structValPtr) {
                llvm::errs() << "Can't Find Lambda In AddPass! \n";
                return size;
            }

            //这里获取编译器静态变量
            const clang::APValue& structVal = *structValPtr;
            if (!structVal.isStruct() || structVal.getStructNumFields() < 3) return size;

            size.x = static_cast<uint32_t>(structVal.getStructField(0).getInt().getExtValue());
            size.y = static_cast<uint32_t>(structVal.getStructField(1).getInt().getExtValue());
            size.z = static_cast<uint32_t>(structVal.getStructField(2).getInt().getExtValue());
            return size;
        }

        std::vector<Ccino::ShaderIR> shaderIRs;
        std::unordered_set<std::string> seenShaderKeys;
    };

    class GraphicsPassShaderCollector : public clang::ast_matchers::MatchFinder::MatchCallback {
    public:
        void run(const clang::ast_matchers::MatchFinder::MatchResult& result) override {
            if (!result.Context) return;

            const auto* vsLambda         = result.Nodes.getNodeAs<clang::LambdaExpr>("vsLambda");
            const auto* fsLambda         = result.Nodes.getNodeAs<clang::LambdaExpr>("fsLambda");
            const auto* addPassMethod    = result.Nodes.getNodeAs<clang::CXXMethodDecl>("addPassMethod");
            const auto* addVSAndFSMethod = result.Nodes.getNodeAs<clang::CXXMethodDecl>("addVSAndFSMethod");
            const auto* addVSAndFSCall   = result.Nodes.getNodeAs<clang::CXXMemberCallExpr>("addVSAndFSCall");
            if (!vsLambda || !fsLambda || !addPassMethod || !addVSAndFSMethod || !addVSAndFSCall) return;

            //需要保证 AddVSAndFS 调用点在主要文件中 (允许复用的 VS/FS Lambda 定义在头文件中)
            if (!result.SourceManager->isWrittenInMainFile(addVSAndFSCall->getBeginLoc())) {
                return;
            }

            std::string passName = ExtractPassName(addPassMethod);
            std::string variantName = ExtractMethodDeclFixString(addVSAndFSMethod, 0);
            std::string shaderKey = Ccino::MakeVariantShaderKey(passName, variantName);
            if (!seenShaderKeys.insert(shaderKey).second) {
                llvm::errs() << "Warning: duplicate graphics shader variant key '" << shaderKey << "'\n";
            }
            shaderIRs.push_back(Ccino::CppParser::ProcessGraphicsShader(
                vsLambda, fsLambda, *result.Context, shaderKey));
        }

        std::vector<Ccino::ShaderIR> shaderIRs;
        std::unordered_set<std::string> seenShaderKeys;
    };

    class LambdaInnerCollector : public clang::RecursiveASTVisitor<LambdaInnerCollector> {
    public:
        LambdaInnerCollector(Ccino::ASTGenerator* astGen) : m_astGenerator(astGen) {}

        bool VisitCallExpr(clang::CallExpr* expr) {
            if (auto* opCall = llvm::dyn_cast<clang::CXXOperatorCallExpr>(expr)) {
                bool allBuiltin = opCall->getNumArgs() > 0;
                for (unsigned i = 0; i < opCall->getNumArgs(); ++i) {
                    if (!Ccino::SignatureFlattener::IsBuiltinType(opCall->getArg(i)->getType())) {
                        allBuiltin = false;
                        break;
                    }
                }
                if (allBuiltin) return true;
            }

            if (auto* funcDecl = expr->getDirectCallee()) {
                m_astGenerator->SetInGlobalFunction(true);
                m_astGenerator->InsertFunctionDeclToGraph(funcDecl);
                m_astGenerator->SetInGlobalFunction(false);
            }

            return true;
        }

        bool VisitDeclStmt(clang::DeclStmt* stmt) {
            for (auto* decl : stmt->decls()) {
                if (auto* var = llvm::dyn_cast<clang::VarDecl>(decl)) {
                    auto canonical = var->getType().getNonReferenceType().getCanonicalType().getUnqualifiedType();
                    canonical = Ccino::SignatureFlattener::UnWrapperFixArray(canonical); //剥离数组
                    if (auto* recordDecl = canonical->getAsCXXRecordDecl()) {
                        m_astGenerator->InsertCXXRecordDeclToGraph(recordDecl);
                    }
                }
            }
            return true;
        }

        Ccino::ASTGenerator* m_astGenerator;
    };
}

namespace Ccino
{
    static constexpr std::string_view kGLSLHeader ="#version 460\n"
                              "#extension GL_EXT_buffer_reference2 : require\n"
                              "#extension GL_EXT_scalar_block_layout : require\n"
                              "#extension GL_EXT_nonuniform_qualifier : require\n"
                              "#extension GL_EXT_shader_image_load_formatted : require\n"
                              "#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require\n"
                              "#extension GL_EXT_shader_atomic_float : require\n"
                              "#extension GL_EXT_shader_atomic_int64 : require\n"
                              "#extension GL_EXT_ray_query : require\n"
                              "#extension GL_KHR_shader_subgroup_basic : require\n"
                              "#extension GL_KHR_shader_subgroup_vote : require\n"
                              "#extension GL_KHR_shader_subgroup_arithmetic : require\n"
                              "#extension GL_KHR_shader_subgroup_ballot : require\n"
                              "#extension GL_KHR_shader_subgroup_shuffle : require\n"
                              "#extension GL_KHR_shader_subgroup_shuffle_relative : require\n"
                              "#extension GL_KHR_shader_subgroup_clustered : require\n"
                              "#extension GL_KHR_shader_subgroup_quad : require\n";

    // 外部主入口：运行一次 ClangTool 解析该文件，在 MatchCallback 回调里直接把匹配到的所有 Lambda 转成 ShaderIR 返回
    std::vector<ShaderIR> CppParser::ParseFilePassShaders(const std::string& compileCommandJsonPath, GlobalShaderTableManager* globalShaderTableManager) {
        using namespace clang::ast_matchers;
        std::string errorMsg;

        auto compilationDB = clang::tooling::JSONCompilationDatabase::loadFromFile(
            compileCommandJsonPath, errorMsg, clang::tooling::JSONCommandLineSyntax::AutoDetect);
        if (!compilationDB) {
            llvm::errs() << "Failed to load CompilationDatabase: " << errorMsg << "\n";
            return {};
        }

        std::unordered_set<std::string> skipSources{};
        std::unordered_set<std::string> activeSkippedSources{};
        if (globalShaderTableManager) {
            skipSources = globalShaderTableManager->GetSkipCppSourceAbsolutePaths();
        }

        auto shouldSkipFile = [&](std::string filePath) {
            std::replace(filePath.begin(), filePath.end(), '\\', '/');
            constexpr std::string_view kIgnoredDirs[] = {
                "/ThirdPart/",
                "/CodeGenerator/",
                "/GLSLCompiler/",
                "/Utils/",
                "/RHI/",
                "/Core/",
                "/RG/",
                "/Context/",
            };
            for (std::string_view dir : kIgnoredDirs) {
                if (filePath.find(dir) != std::string::npos) {
                    return true;
                }
            }
            if (skipSources.contains(filePath)) {
                activeSkippedSources.insert(filePath);
                return true;
            }
            return false;
        };

        auto fileContainsKeyword = [](const std::string& filePath, std::string_view keyword) {
            std::ifstream ifs(filePath, std::ios::binary);
            if (!ifs.is_open()) {
                return false;
            }
            std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            return content.find(keyword) != std::string::npos;
        };

        std::vector<std::string> sourceFiles;
        std::unordered_set<std::string> seenFiles;
        for (const auto& cmd : compilationDB->getAllCompileCommands()) {
            if (shouldSkipFile(cmd.Filename)) {
                continue;
            }
            if (!seenFiles.insert(cmd.Filename).second) {
                continue;
            }
            if (!fileContainsKeyword(cmd.Filename, "AddCS") && !fileContainsKeyword(cmd.Filename, "AddVSAndFS")) {
                continue;
            }
            sourceFiles.push_back(cmd.Filename);
        }
        std::mutex shaderIRMutex;
        std::vector<ShaderIR> shaderIRs;
        std::unordered_map<std::string, uint64_t> parsedEmptySources;

        if (!sourceFiles.empty()) {
        //使用线程池加速（保证先于shaderIRs/shaderIRMutex析构）
        ThreadPool threadPool(8);

        auto processSourceFile = [&](const std::string& sourceFile) {
            clang::tooling::ClangTool tool(*compilationDB, sourceFile);
            tool.appendArgumentsAdjuster(
                [](const clang::tooling::CommandLineArguments& args, llvm::StringRef /*filename*/) {
                    clang::tooling::CommandLineArguments adjusted;
                    adjusted.reserve(args.size() + 2);
                    bool hasResourceDir = false;
                    bool afterSeparator = false;
                    for (const auto& arg : args) {
                        if (arg == "--") {
                            afterSeparator = true;
                        }
                        if (afterSeparator) {
                            adjusted.push_back(arg);
                            continue;
                        }
                        if (arg == "-resource-dir" || arg.starts_with("-resource-dir=")) {
                            hasResourceDir = true;
                        }
                        if (arg == "-std:c++latest" || arg == "/std:c++latest") {
                            adjusted.push_back("-std:c++20");
                            adjusted.push_back("-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH");
                        } else {
                            adjusted.push_back(arg);
                        }
                    }
                    if (!hasResourceDir) {
                        // Insert before a possible "--" separator so this remains a driver option.
                        adjusted = clang::tooling::getInsertArgumentAdjuster(
                            "-resource-dir=" CCINO_CLANG_RESOURCE_DIR,
                            clang::tooling::ArgumentInsertPosition::END)(adjusted, "");
                    }
                    return adjusted;
                });

            ComputePassShaderCollector collector;
            GraphicsPassShaderCollector graphicsCollector;
            MatchFinder finder;
            //这里 设置Matcher的对象，这里设置了它的调用者和参数绑定
            auto csCallMatcher = cxxMemberCallExpr(
                callee(cxxMethodDecl(hasName("AddCS"), ofClass(hasName("RGBuilder"))).bind("addCSMethod")), // 这里的bind相当于把addCSMethod贴上了标签
                hasAncestor(cxxMemberCallExpr( //上层调用者 ,并且打上标签
                    callee(cxxMethodDecl(hasName("AddPass"), ofClass(hasName("RGBuilder"))).bind("addPassMethod"))
                )),
                hasArgument(0, anyOf( //检查AddCS的第一个参数
                    ignoringImplicit(lambdaExpr().bind("csLambda")), //直接塞进来一个Lambda
                    ignoringImplicit(declRefExpr(to(varDecl(hasInitializer(ignoringImplicit(lambdaExpr().bind("csLambda"))))))) //赋值变量表达式 ，从变量引用表达式到变量声明的位置然后得到它的初始化逻辑然后蜕壳得到Lambda
                ))
            ).bind("addCSCall");

            auto vsAndFsMatcher = cxxMemberCallExpr(
                callee(cxxMethodDecl(hasName("AddVSAndFS"), ofClass(hasName("RGBuilder"))).bind("addVSAndFSMethod")),
                hasAncestor(cxxMemberCallExpr(
                    callee(cxxMethodDecl(hasName("AddPass"), ofClass(hasName("RGBuilder"))).bind("addPassMethod"))
                )),
                hasArgument(0, anyOf( //检查AddCS的第一个参数
                    ignoringImplicit(lambdaExpr().bind("vsLambda")), //直接塞进来一个Lambda
                    ignoringImplicit(declRefExpr(to(varDecl(hasInitializer(ignoringImplicit(lambdaExpr().bind("vsLambda"))))))) //赋值变量表达式 ，从变量引用表达式到变量声明的位置然后得到它的初始化逻辑然后蜕壳得到Lambda
                    //to: 跨节点跳转——从“引用表达式 DeclRefExpr”顺着 Clang 语义分析建立的指针，跳到它所指向的声明节点（Decl）
                    //varDecl: 限定当前的声明必须是变量声明b
                    //hasInitializer: 取出这个初始化表达式 = 其实就是一个copy赋值啦
                    //这个copy赋值其实就是一个lambda表达式了
                )),
                hasArgument(1, anyOf( //检查AddCS的第一个参数
                    ignoringImplicit(lambdaExpr().bind("fsLambda")), //直接塞进来一个Lambda
                    ignoringImplicit(declRefExpr(to(varDecl(hasInitializer(ignoringImplicit(lambdaExpr().bind("fsLambda"))))))) //赋值变量表达式 ，从变量引用表达式到变量声明的位置然后得到它的初始化逻辑然后蜕壳得到Lambda
                ))
            ).bind("addVSAndFSCall");

            finder.addMatcher(csCallMatcher, &collector);
            finder.addMatcher(vsAndFsMatcher, &graphicsCollector);

            // 4. 运行 Clang 前端并触发回调
            if (tool.run(clang::tooling::newFrontendActionFactory(&finder).get()) != 0) {
                llvm::errs() << "ClangTool failed on file: " << compileCommandJsonPath << "\n";
                return;
            }

            // 5. 返回收集好的所有 ShaderIR
            std::lock_guard lock(shaderIRMutex);
            if (graphicsCollector.shaderIRs.empty() && collector.shaderIRs.empty()) {
                if (globalShaderTableManager) {
                    const auto absPath = std::filesystem::weakly_canonical(sourceFile);
                    const auto relPath = std::filesystem::relative(absPath, CCINO_PROJECT_DIR).generic_string();
                    if (!relPath.empty() && !relPath.starts_with("..")) {
                        parsedEmptySources[relPath] = GlobalShaderTableManager::GetFileMtimeNs(absPath);
                    }
                }
                return;
            }
            for (auto& shaderIR : graphicsCollector.shaderIRs) {
                shaderIRs.push_back(std::move(shaderIR));
            }
            for (auto& shaderIR : collector.shaderIRs) {
                shaderIRs.push_back(std::move(shaderIR));
            }
        };
        std::vector<std::future<void>> futures;

        for (auto& sourceFile : sourceFiles) {
            auto future = threadPool.Enqueue(processSourceFile, sourceFile);
            futures.push_back(std::move(future));
        }
        for (auto& future : futures) {
            try {
                future.get();
            } catch (const std::exception& e) {
                std::cerr << "GLSL Generate Error :" << e.what() << std::endl;
            }
        }
        }

        //更新表: 被跳过的翻译单元沿用旧记录, 重新解析的翻译单元使用新记录. 由调用者在SPV编译成功后SaveTable
        if (globalShaderTableManager) {
            const auto prevTable = globalShaderTableManager->GetTable();
            globalShaderTableManager->UpdateGeneratorMtimes();
            std::unordered_map<std::string, ShaderMeta> shaderMetas;
            for (const auto& [passName, meta] : prevTable.shaderMetas) {
                if (activeSkippedSources.contains((std::filesystem::path(CCINO_PROJECT_DIR) / meta.cppSourcePath).generic_string())) {
                    shaderMetas[passName] = meta;
                }
            }
            for (auto& shaderIR : shaderIRs) {
                shaderMetas[shaderIR.passName] = shaderIR.meta;
            }
            globalShaderTableManager->UpdateShaderMetas(shaderMetas);

            std::unordered_map<std::string, uint64_t> emptySourceMtimes;
            for (const auto& [relPath, mtime] : prevTable.emptySourceMtimes) {
                if (activeSkippedSources.contains((std::filesystem::path(CCINO_PROJECT_DIR) / relPath).generic_string())) {
                    emptySourceMtimes[relPath] = mtime;
                }
            }
            for (const auto& [relPath, mtime] : parsedEmptySources) {
                emptySourceMtimes[relPath] = mtime;
            }
            globalShaderTableManager->UpdateEmptySourceMtimes(emptySourceMtimes);
        }
        return shaderIRs;
    }

    ShaderIR CppParser::ProcessComputeShader(const clang::LambdaExpr* lambda, clang::ASTContext& context, const std::string& passName, ThreadGroupSize threadGroupSize) {
        ASTGenerator astGenerator;
        ShaderIR shaderIR;
        shaderIR.passType = PassType::Compute;
        shaderIR.descriptorSlotLayout = astGenerator.GetDescriptorSlotLayout(lambda, context);
        shaderIR.passName = passName;
        shaderIR.csUniformDataBindings = astGenerator.GetUniformDataBindings(lambda, context);
        try {
            shaderIR.meta = CollectTUShaderMeta(context.getSourceManager(), CCINO_PROJECT_DIR);
        } catch (const std::exception& e) {
            shaderIR.meta = {}; //直接为空，因为可能是因为测试时没有使用文件输入代码，而是简单的字符串
        }

        std::string localSizeArgs;
        auto appendLocalSize = [&](const char* name, uint32_t size) {
            if (!size) return;
            if (!localSizeArgs.empty()) localSizeArgs += ", ";
            localSizeArgs += std::string(name) + " = " + std::to_string(size);
        };
        appendLocalSize("local_size_x", threadGroupSize.x);
        appendLocalSize("local_size_y", threadGroupSize.y);
        appendLocalSize("local_size_z", threadGroupSize.z);

        // 1. 生成头
        //这里注意scalar不是万能的
        std::string astGlsl = kGLSLHeader.data();
        astGlsl += "layout(" + localSizeArgs + ") in;\n";

        // 2. 生成 Uniform Binding（同时将 Accessor 关联的 BufferReference 结构体及捕获结构体加入 DeclGraph）
        auto uniformBinding = astGenerator.GenerateUniformDataReference(lambda, context);

        // 3. 生成 Struct Decl 和 Function Decl，使用 RecursiveASTVisitor 并且 Emit
        LambdaInnerCollector innerCollector(&astGenerator);
        innerCollector.TraverseStmt(lambda->getBody());
        // 自由函数也可以调用 Viewer::Load/Sample；全局纹理数组必须在函数体之前声明。
        astGlsl += GLSL::TextureBinding{}.EmitGLSL();
        astGlsl += astGenerator.EmitDeclGraph();

        // 4. Emit Uniform Binding 与 PushConstant
        if (uniformBinding) {
            astGlsl += uniformBinding->EmitGLSL();
        }
        GLSL::PushConstantBinding pushConstantBinding;
        astGlsl += pushConstantBinding.EmitGLSL();

        // 5. 生成 void main 主体
        if (auto mainBody = astGenerator.ProcessClangStmt(lambda->getBody())) {
            //shared
            for (const auto& stmt : astGenerator.GetSharedStmts()) {
                astGlsl += stmt->EmitGLSL();
            }

            astGlsl += "void main() { \n";
            astGlsl += mainBody->EmitGLSL();
            astGlsl += "}\n";
        }

        shaderIR.cs = std::move(astGlsl);
        return shaderIR;
    }


    ShaderIR CppParser::ProcessGraphicsShader(const clang::LambdaExpr* vsLambda, const clang::LambdaExpr* fsLambda, clang::ASTContext& context, const std::string& passName) {
        ASTGenerator astGenerator;
        ShaderIR shaderIR;
        try {
            shaderIR.meta = CollectTUShaderMeta(context.getSourceManager(), CCINO_PROJECT_DIR);
        } catch (const std::exception& e) {
            shaderIR.meta = {}; //直接为空，因为可能是因为测试时没有使用文件输入代码，而是简单的字符串
        }
        auto vsDescriptorSlotLayout = astGenerator.GetDescriptorSlotLayout(vsLambda, context);
        auto fsDescriptorSlotLayout = astGenerator.GetDescriptorSlotLayout(fsLambda, context);
        std::string vsGLSL = kGLSLHeader.data();
        std::string fsGLSL = kGLSLHeader.data();

        //合并
        std::unordered_map<std::string, UniformData> uniformDataSet;
        DescriptorSlotLayout descriptorSlotLayout{};
        for (auto& data : vsDescriptorSlotLayout) {
            uniformDataSet[data.name] = data;
        }
        for (auto& data : fsDescriptorSlotLayout) {
            uniformDataSet[data.name] = data;
        }
        for (auto& [_, data] : uniformDataSet) {
            descriptorSlotLayout.push_back(std::move(data));
        }


        shaderIR.passName = passName;
        shaderIR.passType = PassType::Graphics;
        shaderIR.vsUniformDataBindings = astGenerator.GetUniformDataBindings(vsLambda, context);
        shaderIR.fsUniformDataBindings = astGenerator.GetUniformDataBindings(fsLambda, context);
        shaderIR.descriptorSlotLayout = descriptorSlotLayout;

        //Uniform Bind
        auto vsUniformBindGLSL = astGenerator.GenerateUniformDataReference(vsLambda, context);
        auto fsUniformBindGLSL = astGenerator.GenerateUniformDataReference(fsLambda, context);
        auto allUniformBindGLSL = std::make_unique<GLSL::UniformBinding>();
        auto findField = [](const std::unique_ptr<GLSL::UniformBinding>& binding, const std::string& name) -> GLSL::DeclField* {
            if (!binding) {
                return nullptr;
            }
            for (const auto& field : binding->fields) {
                if (field && field->name == name) {
                    return field.get();
                }
            }
            return nullptr;
        };
        for (const auto& data : descriptorSlotLayout) {
            GLSL::DeclField* vsField = findField(vsUniformBindGLSL, data.name);
            GLSL::DeclField* fsField = findField(fsUniformBindGLSL, data.name);
            if (vsField != nullptr && fsField != nullptr &&
                (vsField->type != fsField->type || vsField->dimensions != fsField->dimensions)) {
                throw std::invalid_argument("Descriptor slot field type mismatch between vertex and fragment shaders: " + data.name);
            }
            const GLSL::DeclField* source = vsField != nullptr ? vsField : fsField;
            if (source == nullptr) {
                throw std::invalid_argument("Descriptor slot field is missing from shader bindings: " + data.name);
            }
            auto declField = std::make_unique<GLSL::DeclField>();
            declField->type = source->type;
            declField->name = source->name;
            declField->dimensions = source->dimensions;
            allUniformBindGLSL->fields.push_back(std::move(declField));
        }

        auto vsOut = astGenerator.GenerateOutBinding(vsLambda, context);
        auto fsOut = astGenerator.GenerateOutBinding(fsLambda, context);

        //生成 Struct Decl 和 Function Decl，使用 RecursiveASTVisitor 并且 Emit
        LambdaInnerCollector innerCollector(&astGenerator);
        innerCollector.TraverseStmt(vsLambda->getBody());
        innerCollector.TraverseStmt(fsLambda->getBody());
        const auto declarations = GLSL::TextureBinding{}.EmitGLSL() + astGenerator.EmitDeclGraph();
        vsGLSL += declarations;
        fsGLSL += declarations;
        //生成Binding

        if (!allUniformBindGLSL->fields.empty()) {
            vsGLSL += allUniformBindGLSL->EmitGLSL();
            fsGLSL += allUniformBindGLSL->EmitGLSL();

            GLSL::PushConstantBinding pushConstantBinding;
            vsGLSL += pushConstantBinding.EmitGLSL();
            fsGLSL += pushConstantBinding.EmitGLSL();
        }

        vsGLSL += vsOut->EmitGLSL(false);
        // 5. 生成 void main 主体
        if (auto mainBody = astGenerator.ProcessClangStmt(vsLambda->getBody())) {
            vsGLSL += "void main() { \n";
            vsGLSL += mainBody->EmitGLSL();
            vsGLSL += "}\n";
        }

        fsGLSL += vsOut->EmitGLSL(true);
        fsGLSL += fsOut->EmitGLSL(false);
        if (auto mainBody = astGenerator.ProcessClangStmt(fsLambda->getBody())) {
            fsGLSL += "void main() { \n";
            fsGLSL += mainBody->EmitGLSL();
            fsGLSL += "}\n";
        }

        shaderIR.fs = std::move(fsGLSL);
        shaderIR.vs = std::move(vsGLSL);

        return shaderIR;
    }

    ShaderIR CppParser::ProcessComputeShaderVariants(const std::vector<clang::LambdaExpr*>& lambdas, clang::ASTContext& context, const std::string& passName, ThreadGroupSize threadGroupSize) {
        return {};
    }
    ShaderIR CppParser::ProcessGraphicsShaderVariants(const std::vector<clang::LambdaExpr*>& vsLambda, const clang::LambdaExpr* fsLambda, clang::ASTContext& context, const std::string& passName) {
        return {};
    }

}  // namespace Ccino
