#include "CodeGenerator/ASTGenerator.h"
#include "CodeGenerator/SignatureFlattener.h"
#include "GLSLAST.h"
#include <cassert>
#include <clang/AST/Decl.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/AST/TypeBase.h>
#include <memory>
#include <stdexcept>
#include <utility>

namespace Ccino {
    std::unique_ptr<GLSL::UniformBinding> ASTGenerator::GenerateUniformDataReference(const clang::LambdaExpr* lambdaExpr, clang::ASTContext& context) {

        auto result = std::make_unique<GLSL::UniformBinding>();
        uint32_t fieldIndex = 0;
        const clang::CXXRecordDecl* lambdaClass = lambdaExpr->getLambdaClass();
        for (const auto* field : lambdaClass->fields()) {
            auto declField = std::make_unique<GLSL::DeclField>();
            declField->name = field->getNameAsString();
            /*
            普通变量捕获（如 [a, &b] 或 [=] 隐式捕获）： Clang 在生成闭包类的 FieldDecl 时，
            不会给这个 FieldDecl 设置名字（它的 IdentifierInfo* 是 nullptr），所以 field->getNameAsString()
            返回的一定是空字符串 ""。此时必须通过字段下标 fieldIndex 去查对应的
            LambdaCapture（lambdaClass->getCapture(fieldIndex)），
            再通过 capture->getCapturedVar()->getNameAsString() 拿到原变量名。
            */
            if (declField->name.empty() && fieldIndex < lambdaClass->capture_size()) {
                const auto* capture = lambdaClass->getCapture(fieldIndex);
                if (capture && capture->capturesVariable()) {
                    declField->name = capture->getCapturedVar()->getNameAsString();
                }
            }

            auto type = field->getType().getNonReferenceType().getCanonicalType().getUnqualifiedType();


            // 剥离外层定长数组 (T[N] / std::array<T, N>), 避免把 std::array 当作自定义结构体入图, 在下面Flatten 方法会直接获得dimension
            type = SignatureFlattener::UnWrapperFixArray(type);
            //处理包装器
            if (auto* tmp = llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(type->getAsCXXRecordDecl())) {
                //Accessor
                if (tmp->getName() == "Accessor" || tmp->getName() == "accessor") {
                    //得到第一个模板参数
                    auto& args = tmp->getTemplateArgs();
                    if (args[1].getKind() == clang::TemplateArgument::Declaration) {
                        if (llvm::isa<clang::TemplateParamObjectDecl>(args[1].getAsDecl())) {
                            auto tmpType = args[0].getAsType().getNonReferenceType().getCanonicalType().getUnqualifiedType();
                            if (!SignatureFlattener::IsBuiltinType(tmpType)) {
                                InsertCXXRecordDeclToGraph(tmpType->getAsCXXRecordDecl(), true);
                            } else {
                                InsertBuiltinDeclToGraph(tmpType, context);
                            }
                        }
                    } else {
                        llvm::errs() << "Error: Accessor template need BufferAccessFlags as second argument: "
                                     << tmp->getName() << "\n";
                        throw std::invalid_argument(
                            "Error: Accessor template need BufferAccessFlags as second argument: " + tmp->getNameAsString());
                        return {};
                    }

                } else if (tmp->getName() != "Viewer") {
                    InsertCXXRecordDeclToGraph(type->getAsCXXRecordDecl(), false);
                }
            } else {
                InsertCXXRecordDeclToGraph(type->getAsCXXRecordDecl(), false);
            }


            auto flattenType = SignatureFlattener::FlattenType(field->getType());

            if (SignatureFlattener::IsAccessor(type)) {
                flattenType.name += "_Ref";
            }
            declField->type = flattenType.name;
            declField->dimensions = flattenType.dimensions;
            fieldIndex++;
            result->fields.push_back(std::move(declField));
        }
        return result;
    }

    std::unique_ptr<GLSL::OutBinding> ASTGenerator::GenerateOutBinding(const clang::LambdaExpr* lambdaExpr, clang::ASTContext& context) {
        auto result = std::make_unique<GLSL::OutBinding>();
        const clang::CXXMethodDecl* callOp = lambdaExpr->getCallOperator(); //这个相当于Lambda是一个隐式的struct 其中有operator()这个对象
        for (const clang::ParmVarDecl* param : callOp->parameters()) {
            clang::QualType type = param->getType();
            if(type->isLValueReferenceType() && !type.getNonReferenceType().isConstQualified()) { //const 修饰的是type本身而不是引用类型，引用类型永远不会是const
                auto canonical = type.getNonReferenceType().getCanonicalType().getUnqualifiedType();
                InsertCXXRecordDeclToGraph(canonical->getAsCXXRecordDecl(), false);

                auto declField = std::make_unique<GLSL::DeclField>();
                auto typePack = SignatureFlattener::FlattenType(type);
                declField->type = std::move(typePack.name);
                declField->dimensions = std::move(typePack.dimensions);
                declField->name = param->getNameAsString();
                result->fields.push_back(std::move(declField));
            }
        }
        return result;
    }

}
