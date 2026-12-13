#include "CodeGenerator/ASTGenerator.h"
#include "CodeGenerator/GLSLAST.h"
#include "CodeGenerator/SignatureFlattener.h"
#include "Utils/CcinoType.h"
#include <clang/AST/Decl.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/AST/Expr.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/AST/TypeBase.h>
#include <clang/AST/ASTContext.h>
#include <clang/AST/RecordLayout.h>
#include <llvm/Support/Casting.h>
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>
#include <queue>

namespace {
    bool IsBuiltinType(clang::QualType type) {
        auto* record = type.getNonReferenceType().getCanonicalType()->getAsCXXRecordDecl();
        return Ccino::SignatureFlattener::FlattenRecord(record) != Ccino::SignatureFlattener::FlattenType(type).name;
    }

    //ref[i] 的步长是 scalar 块大小向上取整到 buffer_reference_align, 要让它等于 CPU 端 sizeof(T):
    //alignof(T) 保证尾部填充被取整覆盖, sizeof 的最低位 1 (上限 16) 让纯 vec4 结构体也能用 16 字节宽访存.
    //两者都整除 sizeof(T), 每个元素地址 base + i * sizeof(T) 都满足对齐承诺. 前提是 GPU scalar 大小等于 C++ 数据大小
    //Cpp的对齐要求是： Struct中最大的对象
    uint32_t GetBufferReferenceAlign(const clang::CXXRecordDecl* def, const std::string& name) {
        if (def->isDependentType() || def->isInvalidDecl()) {
            throw std::invalid_argument("Buffer element type must be a complete, non-dependent type: " + name);
        }
        for (const clang::FieldDecl* field : def->fields()) {
            clang::QualType type = field->getType().getCanonicalType();
            while (const auto* arr = llvm::dyn_cast<clang::ConstantArrayType>(type.getTypePtr())) {
                type = arr->getElementType().getCanonicalType();
            }
            if (type->isBooleanType()) {
                throw std::invalid_argument("Buffer element type cannot contain bool (C++ 1 byte, GLSL 4 bytes): " +
                                            name + "::" + field->getNameAsString());
            }
        }

        const clang::ASTRecordLayout& layout = def->getASTContext().getASTRecordLayout(def);
        const uint64_t size = static_cast<uint64_t>(layout.getSize().getQuantity());
        const uint64_t align = static_cast<uint64_t>(layout.getAlignment().getQuantity());
        if (size % 4 != 0) {
            throw std::invalid_argument("Buffer element size must be a multiple of 4 bytes: " + name +
                                        " (sizeof = " + std::to_string(size) + ")");
        }
        //（即 size & -size，经典 LowBit）： 算出 size 能被整除的最大 2 的幂。
        const uint64_t sizeLowBit = size & (~size + 1);
        return static_cast<uint32_t>(std::max<uint64_t>(align, std::min<uint64_t>(16, sizeLowBit)));
    }
    //这是因为如果def无效的话这里的context 就无法用的
    uint32_t GetBufferReferenceAlign(const clang::QualType type, const std::string& name, clang::ASTContext& context) {
        auto def = type.getNonReferenceType().getUnqualifiedType().getCanonicalType()->getAsCXXRecordDecl();
        if (def) {
            return GetBufferReferenceAlign(def, name);
        }

        uint64_t align = static_cast<uint64_t>(context.getTypeAlignInChars(type).getQuantity());
        uint64_t size  = static_cast<uint64_t>(context.getTypeSizeInChars(type).getQuantity());

        if (size % 4 != 0) {
            throw std::invalid_argument("Buffer element size must be a multiple of 4 bytes: " + name +
                                        " (sizeof = " + std::to_string(size) + ")");
        }
        //（即 size & -size，经典 LowBit）： 算出 size 能被整除的最大 2 的幂。
        const uint64_t sizeLowBit = size & (~size + 1);
        return static_cast<uint32_t>(std::max<uint64_t>(align, std::min<uint64_t>(16, sizeLowBit)));
    }

    std::string GetInout(clang::QualType type) {
        if (type->isLValueReferenceType() || type->isPointerType()) {
            return "inout ";
        } else {
            return "";
        }
    }

    std::vector<std::unique_ptr<Ccino::GLSL::DeclField>> GetFunctionDeclFields(clang::FunctionDecl* funcDecl) {
        if (!funcDecl) return {};

        //处理几种情况成员函数和普通函数
        //非静态成员函数才需要追加隐式 self 参数
        std::vector<std::unique_ptr<Ccino::GLSL::DeclField>> results;
        if (auto* methodDecl = llvm::dyn_cast<clang::CXXMethodDecl>(funcDecl); methodDecl && methodDecl->isInstance()) {
            //Get Class Type
            const auto *parent = methodDecl->getParent()->getCanonicalDecl();
            auto &AST = methodDecl->getASTContext();

            clang::QualType classType = AST.getCanonicalTagType(parent); //得到classType
            if (IsBuiltinType(classType)) {
                return {};
            }

            auto selfDeclField = std::make_unique<Ccino::GLSL::DeclField>();
            if (classType->getTypeClassName() ) {
                std::string className = Ccino::SignatureFlattener::FlattenType(classType).name;
                selfDeclField->type = "inout " + className;
                selfDeclField->name = "self";
            } else {
                //输出
                llvm::errs() << "Can't Find methodDecl Class Name \n";
                return {};
            }
            results.push_back(std::move(selfDeclField));
        }

        //成员函数其他和普通函数一致
        for (unsigned i = 0; i < funcDecl->getNumParams(); i++) {
            if(auto* decl = funcDecl->getParamDecl(i)) {
                auto field = std::make_unique<Ccino::GLSL::DeclField>();
                auto [typeName, dimensions] = Ccino::SignatureFlattener::FlattenType(decl->getType());
                field->type = GetInout(decl->getType()) + typeName;
                field->name = decl->getNameAsString();
                field->dimensions = std::move(dimensions);
                results.push_back(std::move(field));
            } else {
                llvm::errs() << "Can't find param in: " << Ccino::SignatureFlattener::FlattenFunction(funcDecl) << "\n";
                return {};
            }
        }
        return results;
    }

    //处理依赖
    class DepDeclCollector : public clang::RecursiveASTVisitor<DepDeclCollector> {
    public:
        bool VisitDeclStmt(clang::DeclStmt* declStmt) {
            for (auto* stmt : declStmt->decls()) {
                if (auto* var = llvm::dyn_cast<clang::VarDecl>(stmt)) {
                    auto canonical = var->getType().getNonReferenceType().getCanonicalType().getUnqualifiedType();
                    if (!IsBuiltinType(canonical)) { //不要处理内建变量
                        depDeclNames.push_back(Ccino::SignatureFlattener::FlattenType(canonical).name);
                    }
                }
            }
            return true;
        }

        bool VisitCallExpr(clang::CallExpr* callExpr) {
            if (auto* callee = callExpr->getDirectCallee()) {
                depDeclNames.push_back(Ccino::SignatureFlattener::FlattenFunction(callee));
            }
            return true;
        }

        std::vector<std::string> depDeclNames;
    };

    std::vector<std::string> GetFuncDep(clang::FunctionDecl* decl) {
        DepDeclCollector collector;
        collector.TraverseStmt(decl->getBody());
        return std::move(collector.depDeclNames);
    }
}

namespace Ccino {
    void ASTGenerator::InsertFunctionDeclToGraph(clang::FunctionDecl* functionDecl) {
        if(!functionDecl) return;
        std::string rawName = functionDecl->getNameAsString();
        std::string lowerName = rawName;
        std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        std::string camelName = rawName;
        if (!camelName.empty()) {
            camelName[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(camelName[0])));
        }
        if (GLSLBuiltinFuncSet.contains(rawName) ||
            GLSLBuiltinFuncSet.contains(lowerName) ||
            GLSLBuiltinFuncSet.contains(camelName)) {
            return; //直接返回
        }

        if (functionDecl->isImplicit() || functionDecl->isDefaulted()) {
            return; // 编译器隐式生成的拷贝/移动/赋值由 GLSL 原生语法处理
        }

        auto* definition = functionDecl->getDefinition(); //得到其定义

        if (!definition) {
            llvm::errs() << "Can't Find Function Decl Name : " << functionDecl->getNameAsString() << "\n";
            return ;
        }
        if (!definition->hasBody()) {
            llvm::errs() << "Can't Find Function Body : " << functionDecl->getNameAsString() << "\n";
            return ;
        }

        auto* memberFuncDecl = llvm::dyn_cast<clang::CXXMethodDecl>(functionDecl);
        clang::CXXRecordDecl* parent = memberFuncDecl ? memberFuncDecl->getParent()->getCanonicalDecl() : nullptr;
        if (memberFuncDecl && (!parent || IsBuiltinType(parent->getASTContext().getCanonicalTagType(parent)))) {
            return; //内建变量的函数通通不实现
        }

        const clang::FunctionDecl* canonical = functionDecl->getCanonicalDecl();
        if (m_functionsEmitted.contains(canonical)) {
            return;
        }
        if (m_functionsInProgress.contains(canonical)) {
            llvm::errs() << "Error: GLSL does not support recursive function calls: "
                         << SignatureFlattener::FlattenFunction(functionDecl) << "\n";
            return;
        }
        m_functionsInProgress.insert(canonical);

        //被调函数的参数和返回值里的结构体可能只在这里出现, 不会被 lambda 体里的 DeclStmt 收集到
        for (const clang::ParmVarDecl* param : functionDecl->parameters()) {
            InsertRecordTypeToGraph(param->getType());
        }
        InsertRecordTypeToGraph(functionDecl->getReturnType());

        auto glslFunc = std::make_unique<GLSL::FunctionDecl>();
        //首先判断当前的function是否是member
        glslFunc->fields = GetFunctionDeclFields(functionDecl);
        glslFunc->name = SignatureFlattener::FlattenFunction(functionDecl);
        glslFunc->returnType = SignatureFlattener::FlattenType(functionDecl->getReturnType()).name;
        glslFunc->depDeclNames = GetFuncDep(functionDecl);

        //函数体里的调用会递归进来改写 m_currentStructDecl, 处理完自己的函数体后要还原成外层函数的上下文
        clang::CXXRecordDecl* outerStructDecl = m_currentStructDecl;
        if (memberFuncDecl && memberFuncDecl->isInstance()) {
            //这里是类函数所有这里的函数需要调整
            //这里特殊处理构造和析构
            /*
            构造：
            auto a = A(b);

            GLSL:
            A _temp;
            A a = ctor_A(_temp, b); //这里的_temp 输入是inout ,所有这里的Decl 构造和析构可以直接一样处理即可
            */


            m_currentStructDecl = parent; //这里记录下当前的函数是
            glslFunc->body = ProcessClangStmt(memberFuncDecl->getBody());
        } else {
            m_currentStructDecl = nullptr;
            glslFunc->body = ProcessClangStmt(functionDecl->getBody());
        }
        m_currentStructDecl = outerStructDecl;
        m_functionsInProgress.erase(canonical);

        if (glslFunc->body && !glslFunc->name.empty() && !glslFunc->returnType.empty()) {
            InsertGLSLFunc(std::move(glslFunc));
            m_functionsEmitted.insert(canonical);
        }
    }

    void ASTGenerator::InsertRecordTypeToGraph(clang::QualType type) {
        if (IsBuiltinType(type)) return;
        if (type.isNull()) return;
        clang::QualType canonical = type.getNonReferenceType().getCanonicalType().getUnqualifiedType();
        while (const auto* arr = llvm::dyn_cast<clang::ConstantArrayType>(canonical.getTypePtr())) {
            canonical = arr->getElementType().getNonReferenceType().getCanonicalType().getUnqualifiedType();
        }
        auto* record = canonical->getAsCXXRecordDecl();
        if (!record) return;
        InsertCXXRecordDeclToGraph(record);
    }

    void ASTGenerator::InsertCXXRecordDeclToGraph(clang::CXXRecordDecl* recordDecl, bool isBufferRef) {
        if (!recordDecl) return;
        const clang::CXXRecordDecl* def = recordDecl->getDefinition(); //得到定义
        if (!def) return;


        auto& astCtx = def->getASTContext();
        if (IsBuiltinType(astCtx.getCanonicalTagType(def))) return;

        auto glslStruct = std::make_unique<GLSL::StructDecl>();
        glslStruct->name = SignatureFlattener::FlattenRecord(recordDecl);
        glslStruct->isBufferReference = isBufferRef;
        if (isBufferRef) {
            glslStruct->bufferReferenceAlign = GetBufferReferenceAlign(def, glslStruct->name);
        }
        for (const clang::FieldDecl* field : def->fields()) {
            auto glslField = std::make_unique<GLSL::DeclField>();
            auto [typeName, dimensions] = SignatureFlattener::FlattenType(field->getType());
            glslField->name = field->getNameAsString();
            glslField->type = std::move(typeName);
            glslField->dimensions = std::move(dimensions);
            glslStruct->fields.push_back(std::move(glslField));
            //递归处理所有结构体（包含定长数组与 std::array 元素中的嵌套结构体）
            clang::QualType elemType = field->getType().getNonReferenceType().getCanonicalType().getUnqualifiedType();

            //找到嵌套数组最内部的数
            while (const auto* arr = llvm::dyn_cast<clang::ConstantArrayType>(elemType.getTypePtr())) {
                elemType = arr->getElementType().getNonReferenceType().getCanonicalType().getUnqualifiedType();
            }
            if (auto* record = elemType->getAsCXXRecordDecl()) {
                if (const auto* spec = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record)) {
                    const auto& args = spec->getTemplateArgs();

                    //特殊处理array
                    if (spec->getName() == "array" && args.size() >= 1 &&
                        args[0].getKind() == clang::TemplateArgument::Type) {
                        record = args[0].getAsType().getNonReferenceType().getCanonicalType().getUnqualifiedType()->getAsCXXRecordDecl();
                    }
                }
                InsertCXXRecordDeclToGraph(record);
            }
        }
        InsertGLSLStruct(std::move(glslStruct));
    }

    void ASTGenerator::InsertBuiltinDeclToGraph(clang::QualType type, clang::ASTContext& context) {
        if (!IsBuiltinType(type)) return;
        if (SignatureFlattener::IsArray(type)) {
            throw std::invalid_argument("Accessor element type cannot be an array; wrap it in a struct instead");
        }
        auto glslStruct = std::make_unique<GLSL::StructDecl>();
        auto flattened = SignatureFlattener::FlattenType(type);
        glslStruct->name = std::move(flattened.name);
        glslStruct->isBufferReference = true; //这里都是True
        glslStruct->isBuiltin = true;
        glslStruct->bufferReferenceAlign = GetBufferReferenceAlign(type, glslStruct->name, context);
        auto def = type.getNonReferenceType().getUnqualifiedType().getCanonicalType()->getAsCXXRecordDecl();
        InsertGLSLStruct(std::move(glslStruct));
    }

    std::string ASTGenerator::EmitDeclGraph() {
        std::string result;
        auto timeline = SortDeclGraph();
        for (const auto& layer : timeline) {
            for (const auto& nodeName : layer) {
                auto it = m_declGraph.nodes.find(nodeName);
                if (it != m_declGraph.nodes.end() && it->second) {
                    result += it->second->EmitGLSL() + "\n";
                }
            }
        }
        return result;
    }

    //Kahn 排序
    std::vector<std::vector<std::string>> ASTGenerator::SortDeclGraph() {
        std::vector<std::vector<std::string>> result;
        std::unordered_map<std::string, uint32_t> inDegree;
        std::unordered_map<std::string, std::vector<std::string>> dependents; // dep -> 依赖它的节点

        // 初始化所有图内节点的入度为 0
        for (const auto& [name, _] : m_declGraph.nodes) {
            inDegree[name] = 0;
        }

        //只统计在 nodes 中真实存在的自定义类型/函数依赖
        for (const auto& [name, deps] : m_declGraph.edges) {
            if (!m_declGraph.nodes.contains(name)) continue;
            for (std::string dep : deps) {
                if (dep.starts_with("inout ")) {
                    dep.erase(0, 6);
                }
                if (dep == name || !m_declGraph.nodes.contains(dep)) {
                    continue; // 跳过 float/vec3 等内置类型及自环
                }
                dependents[dep].push_back(name);
                inDegree[name]++;
            }
        }

        //收集第 0 层（无任何自定义依赖的节点）
        std::vector<std::string> currentLayer;
        for (const auto& [name, deg] : inDegree) {
            if (deg == 0) {
                currentLayer.push_back(name);
            }
        }

        //按层拓扑推进
        while (!currentLayer.empty()) {
            std::vector<std::string> nextLayer;
            for (const auto& readyNode : currentLayer) {
                for (const auto& userNode : dependents[readyNode]) {
                    if (--inDegree[userNode] == 0) {
                        nextLayer.push_back(userNode);
                    }
                }
            }
            result.push_back(std::move(currentLayer));
            currentLayer = std::move(nextLayer);
        }

        return result;
    }

    void ASTGenerator::InsertGLSLFunc(std::unique_ptr<GLSL::FunctionDecl>&& funcDecl) {
        auto* rawPtr = funcDecl.get(); //方便先拿出
        m_declGraph.nodes[funcDecl->name] = std::move(funcDecl);
        std::unordered_set<std::string> ms;
        for (auto& dep : rawPtr->fields) {
            ms.insert(dep->type);
        }
        for (auto& dep : rawPtr->depDeclNames) {
            ms.insert(dep);
        }

        m_declGraph.edges[rawPtr->name].clear();
        for (auto& dep : ms) {
            m_declGraph.edges[rawPtr->name].push_back(dep); //设置依赖
        }
    }

    void ASTGenerator::InsertGLSLStruct(std::unique_ptr<GLSL::StructDecl>&& structDecl) {
        auto* rawPtr = structDecl.get(); //方便先拿出

        //这里做两件事， 因为出现了Decl name = (Accessor Param) 这样会将Decl 插入两次， 所以要保证isBufferReference一直为true
        if (auto it = m_declGraph.nodes.find(structDecl->name); it != m_declGraph.nodes.end() && it->second) {
            if (auto* existing = dynamic_cast<GLSL::StructDecl*>(it->second.get());
                existing && existing->isBufferReference && !rawPtr->isBufferReference) {
                rawPtr->isBufferReference = true;
                rawPtr->bufferReferenceAlign = existing->bufferReferenceAlign;
            }
        }
        m_declGraph.nodes[structDecl->name] = std::move(structDecl);
        std::unordered_set<std::string> ms;
        for (auto& dep : rawPtr->fields) {
            ms.insert(dep->type);
        }
        m_declGraph.edges[rawPtr->name].clear();
        for (auto& dep : ms) {
            m_declGraph.edges[rawPtr->name].push_back(dep); //设置依赖
        }
    }

}
