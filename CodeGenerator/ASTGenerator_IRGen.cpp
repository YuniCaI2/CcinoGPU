#include "CodeGenerator/ASTGenerator.h"
#include "CodeGenerator/SignatureFlattener.h"
#include "RG/AccessorEnums.h"
#include "ShaderStruct/UniformData.h"
#include <algorithm>
#include <clang/AST/APValue.h>
#include <clang/AST/RecordLayout.h>

namespace Ccino {
    DescriptorSlotLayout ASTGenerator::GetDescriptorSlotLayout(const clang::LambdaExpr* lambdaExpr, clang::ASTContext& context) {
        DescriptorSlotLayout descriptorSlotLayout;
        const clang::CXXRecordDecl* lambdaClass = lambdaExpr->getLambdaClass();
        uint32_t fieldIndex = 0;

        for (const auto* field : lambdaClass->fields()) {
            std::string varName = field->getNameAsString();
            if (varName.empty() && fieldIndex < lambdaClass->capture_size()) {
                const auto* capture = lambdaClass->getCapture(fieldIndex);
                if (capture && capture->capturesVariable()) {
                    varName = capture->getCapturedVar()->getNameAsString();
                }
            }
            const clang::QualType elemType = SignatureFlattener::UnWrapperFixArray(field->getType());
            const uint32_t elemCount = SignatureFlattener::GetArrayElementCount(field->getType());
            const UniformDataType uniformDataType = GetUniformDataType(elemType);
            const UniformTypeInfo uniformInfo = GetUniformTypeInfo(elemType, false);

            descriptorSlotLayout.emplace_back(varName, uniformDataType, elemCount, uniformInfo);
            fieldIndex++;
        }
        return descriptorSlotLayout;
    }

    std::vector<ShaderUniformDataBinding> ASTGenerator::GetUniformDataBindings(const clang::LambdaExpr* lambdaExpr, clang::ASTContext& context) {
        std::vector<ShaderUniformDataBinding> uniformDataBindings;

        const clang::CXXRecordDecl* lambdaClass = lambdaExpr->getLambdaClass();
        const clang::ASTRecordLayout& lambdaClassLayout = context.getASTRecordLayout(lambdaClass);

        uint32_t fieldIndex = 0;

        for (const auto* field : lambdaClass->fields()) {
            std::string varName = field->getNameAsString();
            if (varName.empty() && fieldIndex < lambdaClass->capture_size()) {
                const auto* capture = lambdaClass->getCapture(fieldIndex);
                if (capture && capture->capturesVariable()) {
                    varName = capture->getCapturedVar()->getNameAsString();
                }
            }
            const uint32_t offset = static_cast<uint32_t>(lambdaClassLayout.getFieldOffset(fieldIndex) / 8);
            const clang::QualType elemType = SignatureFlattener::UnWrapperFixArray(field->getType());
            const uint32_t elemCount = SignatureFlattener::GetArrayElementCount(field->getType());
            const uint32_t elemStride = static_cast<uint32_t>(context.getTypeSizeInChars(elemType).getQuantity());
            const UniformDataType uniformDataType = GetUniformDataType(elemType);

            uniformDataBindings.push_back(ShaderUniformDataBinding{
                varName, offset, uniformDataType, elemCount, elemStride
            });

            fieldIndex++;
        }

        return uniformDataBindings;
    }


    UniformDataType ASTGenerator::GetUniformDataType(clang::QualType type) {
        if (type.isNull()) {
            throw std::invalid_argument("QualType is null");
        }

        clang::QualType canonical = type.getNonReferenceType().getCanonicalType().getUnqualifiedType();

        // 1. 内置标量类型: 仅 bool 需要运行期 1B -> 4B 展开, 其余均为 Param
        if (const auto* builtin = canonical->getAs<clang::BuiltinType>()) {
            if (builtin->getKind() == clang::BuiltinType::Bool) {
                return UniformDataType::Bool;
            }
            return UniformDataType::Param;
        }

        // 2. 资源类型 / glm::bvec / 普通值与自定义结构体
        if (const clang::CXXRecordDecl* record = canonical->getAsCXXRecordDecl()) {
            if (const auto* spec = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record)) {
                const llvm::StringRef tmplName = spec->getName();
                const clang::TemplateArgumentList& args = spec->getTemplateArgs();

                // Accessor<T, Flags> -> Buffer (BDA)
                if (tmplName == "Accessor") {
                    return UniformDataType::Buffer;
                }

                // Viewer<TextureAccessFlags, ViewType>
                if (tmplName == "Viewer" && args.size() >= 1) {
                    const clang::APValue* structValPtr = ExtractStructuralAPValue(args[0]);
                    if (structValPtr && structValPtr->isStruct() && structValPtr->getStructNumFields() >= 1) {
                        const uint32_t mask = static_cast<uint32_t>(structValPtr->getStructField(0).getInt().getZExtValue());
                        TextureAccessFlags accessFlags(mask);
                        if (HasTextureAccess(accessFlags, TextureAccessFlagBits::Sampled)) {
                            return UniformDataType::SampledImage;
                        }
                        if (HasTextureAccess(accessFlags, TextureAccessFlagBits::StorageRead) ||
                            HasTextureAccess(accessFlags, TextureAccessFlagBits::StorageWrite)) {
                            return UniformDataType::StorageImage;
                        }
                    }
                    throw std::invalid_argument("Unsupported Viewer access flags: " + canonical.getAsString());
                }

                // glm::bvec2/3/4 -> Bool
                if (tmplName == "vec" && args.size() >= 2 &&
                    args[0].getKind() == clang::TemplateArgument::Integral &&
                    args[1].getKind() == clang::TemplateArgument::Type) {
                    const int64_t len = args[0].getAsIntegral().getExtValue();
                    if (len >= 2 && len <= 4 && args[1].getAsType()->isBooleanType()) {
                        return UniformDataType::Bool;
                    }
                }
            }

            if (record->getQualifiedNameAsString() == "Ccino::ASViewer") {
                return UniformDataType::AccelerationStructure;
            }
            return UniformDataType::Param;
        }

        throw std::invalid_argument("Unsupported QualType for UniformDataType: " + canonical.getAsString());
    }


    UniformTypeInfo ASTGenerator::GetUniformTypeInfo(clang::QualType type, bool inStruct) {
        if (type.isNull()) {
            throw std::invalid_argument("QualType is null");
        }

        clang::QualType canonical = type.getNonReferenceType().getCanonicalType().getUnqualifiedType();

        // 1. 定长数组 (T[N] / std::array<T, N>): 按 GLSL scalar 规则计算总大小和元素对齐
        if (SignatureFlattener::IsArray(canonical)) {
            const uint32_t count = SignatureFlattener::GetArrayElementCount(canonical);
            if (count == 0) {
                throw std::invalid_argument("Array element count must be > 0: " + canonical.getAsString());
            }
            const UniformTypeInfo elemInfo = GetUniformTypeInfo(SignatureFlattener::UnWrapperFixArray(canonical), inStruct);
            const uint32_t stride = AlignUp(elemInfo.size, elemInfo.alignment);
            return {stride * (count - 1) + elemInfo.size, elemInfo.alignment};
        }

        // 2. 内置标量
        if (const auto* builtin = canonical->getAs<clang::BuiltinType>()) {
            switch (builtin->getKind()) {
                case clang::BuiltinType::Bool:
                    if (inStruct) {
                        throw std::invalid_argument("CustomStruct cannot contain bool (C++ 1 byte, GLSL 4 bytes)");
                    }
                    return {4, 4};
                case clang::BuiltinType::Int:
                case clang::BuiltinType::UInt:
                case clang::BuiltinType::Float:
                    return {4, 4};
                case clang::BuiltinType::Long:
                case clang::BuiltinType::ULong: {
                    constexpr uint32_t longSize = sizeof(unsigned long) == 8 ? 8u : 4u;
                    return {longSize, longSize};
                }
                case clang::BuiltinType::LongLong:
                case clang::BuiltinType::ULongLong:
                case clang::BuiltinType::Double:
                    return {8, 8};
                default:
                    throw std::invalid_argument("Unsupported scalar type for UniformTypeInfo: " + canonical.getAsString());
            }
        }

        // 3. 资源类型 / glm 向量与矩阵 / 自定义结构体
        if (const clang::CXXRecordDecl* record = canonical->getAsCXXRecordDecl()) {
            if (const auto* spec = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record)) {
                const llvm::StringRef tmplName = spec->getName();
                const clang::TemplateArgumentList& args = spec->getTemplateArgs();

                // Accessor<T, Flags> -> Buffer (BDA, 8 bytes)
                if (tmplName == "Accessor") {
                    if (inStruct) {
                        throw std::invalid_argument("CustomStruct cannot contain resource handle: Accessor");
                    }
                    return {8, 8};
                }

                // Viewer<TextureAccessFlags, ViewType> -> bindless index (4 bytes)
                if (tmplName == "Viewer") {
                    if (inStruct) {
                        throw std::invalid_argument("CustomStruct cannot contain resource handle: Viewer");
                    }
                    return {4, 4};
                }

                // glm::vec<L, T, Q>
                if (tmplName == "vec" && args.size() >= 2 &&
                    args[0].getKind() == clang::TemplateArgument::Integral &&
                    args[1].getKind() == clang::TemplateArgument::Type) {
                    const int64_t len = args[0].getAsIntegral().getExtValue();
                    if (len >= 2 && len <= 4) {
                        const UniformTypeInfo elemInfo = GetUniformTypeInfo(args[1].getAsType(), inStruct);
                        return {static_cast<uint32_t>(len) * elemInfo.size, elemInfo.alignment};
                    }
                }

                // glm::mat<C, R, T, Q>
                if (tmplName == "mat" && args.size() >= 3 &&
                    args[0].getKind() == clang::TemplateArgument::Integral &&
                    args[1].getKind() == clang::TemplateArgument::Integral &&
                    args[2].getKind() == clang::TemplateArgument::Type) {
                    const int64_t cols = args[0].getAsIntegral().getExtValue();
                    const int64_t rows = args[1].getAsIntegral().getExtValue();
                    const clang::QualType elemType = args[2].getAsType();
                    if (cols >= 2 && cols <= 4 && rows >= 2 && rows <= 4 &&
                        (elemType->isSpecificBuiltinType(clang::BuiltinType::Float) ||
                         elemType->isSpecificBuiltinType(clang::BuiltinType::Double))) {
                        const UniformTypeInfo elemInfo = GetUniformTypeInfo(elemType, inStruct);
                        return {static_cast<uint32_t>(cols * rows) * elemInfo.size, elemInfo.alignment};
                    }
                }
            }

            // 非模板内置资源包装类 (ASViewer -> TLAS BDA, 8 bytes)
            if (record->getQualifiedNameAsString() == "Ccino::ASViewer") {
                if (inStruct) {
                    throw std::invalid_argument("CustomStruct cannot contain resource handle: ASViewer");
                }
                return {8, 8};
            }

            // CustomStruct: 递归按 GLSL scalar 规则计算，并与 Clang ASTRecordLayout 逐成员对账
            const clang::CXXRecordDecl* def = record->getDefinition();
            if (!def || def->isDependentType() || def->isInvalidDecl()) {
                throw std::invalid_argument("CustomStruct must be a complete, non-dependent type: " +
                    record->getQualifiedNameAsString());
            }
            if (def->isUnion()) {
                throw std::invalid_argument("CustomStruct cannot be a union: " + def->getQualifiedNameAsString());
            }
            if (def->getNumBases() > 0 || def->isPolymorphic()) {
                throw std::invalid_argument("CustomStruct cannot have base classes or virtual functions: " +
                    def->getQualifiedNameAsString());
            }
            if (def->field_empty()) {
                throw std::invalid_argument("CustomStruct cannot be empty: " + def->getQualifiedNameAsString());
            }

            const clang::ASTRecordLayout& cppLayout = def->getASTContext().getASTRecordLayout(def);
            uint32_t glslSize = 0;
            uint32_t maxAlign = 0;
            uint32_t fieldIndex = 0;

            for (const clang::FieldDecl* field : def->fields()) {
                if (field->isBitField()) {
                    throw std::invalid_argument("CustomStruct cannot contain bit-fields: " +
                        def->getQualifiedNameAsString() + "::" + field->getNameAsString());
                }
                const UniformTypeInfo fieldInfo = GetUniformTypeInfo(field->getType(), true);
                glslSize = AlignUp(glslSize, fieldInfo.alignment);

                const uint32_t cppOffset = static_cast<uint32_t>(cppLayout.getFieldOffset(fieldIndex) / 8);
                if (glslSize != cppOffset) {
                    throw std::invalid_argument(
                        "C++ and GLSL scalar layout mismatch in CustomStruct " +
                        def->getQualifiedNameAsString() + "::" + field->getNameAsString() +
                        " (C++ offset = " + std::to_string(cppOffset) +
                        ", GLSL scalar offset = " + std::to_string(glslSize) + ")");
                }

                maxAlign = std::max(maxAlign, fieldInfo.alignment);
                glslSize += fieldInfo.size;
                fieldIndex++;
            }

            // 校验数组步长: 防止结构体本身带 alignas 导致 sizeof(T) 与 GLSL scalar 数组步长不一致
            const uint32_t cppSize = static_cast<uint32_t>(cppLayout.getSize().getQuantity());
            if (AlignUp(glslSize, maxAlign) != cppSize) {
                throw std::invalid_argument(
                    "C++ sizeof and GLSL scalar stride mismatch in CustomStruct " +
                    def->getQualifiedNameAsString() +
                    " (C++ sizeof = " + std::to_string(cppSize) +
                    ", GLSL scalar stride = " + std::to_string(AlignUp(glslSize, maxAlign)) + ")");
            }

            return {glslSize, maxAlign};
        }

        throw std::invalid_argument("Unsupported QualType for UniformTypeInfo: " + canonical.getAsString());
    }

    const clang::APValue* ASTGenerator::ExtractStructuralAPValue(const clang::TemplateArgument& arg) {
        if (arg.getKind() == clang::TemplateArgument::Declaration) {
            if (const auto* paramObj = llvm::dyn_cast_or_null<clang::TemplateParamObjectDecl>(arg.getAsDecl())) {
                return &paramObj->getValue();
            }
        }
        if (arg.getKind() == clang::TemplateArgument::StructuralValue) {
            return &arg.getAsStructuralValue();
        }
        return nullptr;
    }
}
