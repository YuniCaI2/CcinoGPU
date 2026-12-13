#pragma once
#include "CodeGenerator/GLSLAST.h"
#include "ShaderStruct/ShaderIR.h"
#include "ShaderStruct/UniformData.h"
#include <clang/AST/ASTContext.h>
#include <clang/AST/Decl.h>
#include <clang/AST/ExprCXX.h>
#include <clang/AST/TypeBase.h>
#include <memory>
#include <unordered_set>

namespace clang {
    class Stmt;
    class DeclStmt;
    class IfStmt;
    class ForStmt;
    class WhileStmt;
    class ReturnStmt;
    class Expr;
    class MemberExpr;
    class CallExpr;
    class IntegerLiteral;
    class CXXBoolLiteralExpr;
    class BinaryOperator;
    class UnaryOperator;
    class ConditionalOperator;
    class FloatingLiteral;
    class ExplicitCastExpr;
    class CXXConstructExpr;
    class InitListExpr;
    class CXXMemberCallExpr;
    class CXXOperatorCallExpr;
    class ExplicitCastExpr;
    class CXXRecordDecl;
    class FunctionDecl;
}

//这个代码处理clangAST生成GLSL AST， GLSL的代码
namespace Ccino {
    class ASTGenerator {
    public:
        std::unique_ptr<GLSL::LoweringStmt> ProcessClangStmt(clang::Stmt* stmt);
        std::unique_ptr<GLSL::LoweringStmt> ProcessClangExpr(clang::Expr* expr);

        //Decl
        void InsertFunctionDeclToGraph(clang::FunctionDecl* functionDecl); //这里包括普通函数和成员函数
        void InsertCXXRecordDeclToGraph(clang::CXXRecordDecl* recordDecl, bool isbufferRef = false);
        void InsertBuiltinDeclToGraph(clang::QualType type, clang::ASTContext& context);
        std::vector<std::vector<std::string>> SortDeclGraph(); //这里的输出类似RenderGraph的Timeline
        std::string EmitDeclGraph();

        //IR Gen
        DescriptorSlotLayout GetDescriptorSlotLayout(const clang::LambdaExpr* lambdaExpr, clang::ASTContext& context);
        std::vector<ShaderUniformDataBinding> GetUniformDataBindings(const clang::LambdaExpr* lambdaExpr, clang::ASTContext& context);

        //Binding
        std::unique_ptr<GLSL::UniformBinding> GenerateUniformDataReference(const clang::LambdaExpr* lambdaExpr, clang::ASTContext& context);
        std::unique_ptr<GLSL::OutBinding> GenerateOutBinding(const clang::LambdaExpr* lambdaExpr, clang::ASTContext& context);


        void SetCurrentStructDecl(clang::CXXRecordDecl* decl) { m_currentStructDecl = decl; }
        clang::CXXRecordDecl* GetCurrentStructDecl() const { return m_currentStructDecl; }

        //Tool
        static const clang::APValue* ExtractStructuralAPValue(const clang::TemplateArgument& arg);
        void SetInGlobalFunction(bool flag) {isInGlobalFunctionBody = flag;}

        std::vector<std::unique_ptr<GLSL::Stmt>>& GetSharedStmts() { return m_sharedStmts; }

    private:
        //Stmt
        std::unique_ptr<GLSL::DeclStmt> ProcessDeclStmt(clang::DeclStmt* stmt);
        std::unique_ptr<GLSL::IfStmt> ProcessIfStmt(clang::IfStmt* stmt);
        std::unique_ptr<GLSL::ForStmt> ProcessForStmt(clang::ForStmt* stmt);
        std::unique_ptr<GLSL::WhileStmt> ProcessWhileStmt(clang::WhileStmt* stmt);
        std::unique_ptr<GLSL::ReturnStmt> ProcessReturnStmt(clang::ReturnStmt* stmt);

        //Expr
        std::unique_ptr<GLSL::LoweringStmt> ProcessCallExpr(clang::CallExpr* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessMemberCallExpr(clang::CXXMemberCallExpr* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessViewerCallExpr(clang::CXXMemberCallExpr* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessOperatorCallExpr(clang::CXXOperatorCallExpr* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessMemberExpr(clang::MemberExpr* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessILExpr(clang::IntegerLiteral* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessBinaryLiteral(clang::CXXBoolLiteralExpr* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessBinaryOp(clang::BinaryOperator* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessUnaryOp(clang::UnaryOperator* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessCondOp(clang::ConditionalOperator* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessFloatLiteral(clang::FloatingLiteral* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessExplicitCast(clang::ExplicitCastExpr* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessConstruct(clang::CXXConstructExpr* expr);
        std::unique_ptr<GLSL::LoweringStmt> ProcessInitList(clang::InitListExpr* expr);


        //Tool
        std::unordered_set<std::string> GetStructMember(clang::CXXRecordDecl* decl);
        void InsertRecordTypeToGraph(clang::QualType type); //剥掉引用和数组后, 自定义结构体入图; 内建类型、Accessor、Viewer 跳过
        void InsertGLSLFunc(std::unique_ptr<GLSL::FunctionDecl>&& funcDecl);
        void InsertGLSLStruct(std::unique_ptr<GLSL::StructDecl>&& structDecl);

        //IR Gen
        UniformDataType GetUniformDataType(clang::QualType type);
        UniformTypeInfo GetUniformTypeInfo(clang::QualType type, bool inStruct);

        static std::string GenerateNumString();

        GLSL::DeclGraph m_declGraph;
        std::unique_ptr<GLSL::Stmt> m_root;

        //当前状态记录, 记录当前处理的指针是否属于成员
        clang::CXXRecordDecl* m_currentStructDecl = nullptr;
        bool isFrag = false; //如果是frag 则部分索引需要处理成flat 防止被插值
        bool isInGlobalFunctionBody = false; //用来递归InsertFunction的定义
        std::unordered_set<const clang::FunctionDecl*> m_functionsInProgress; //正在翻译函数体的函数, 再次遇到说明是递归
        std::unordered_set<const clang::FunctionDecl*> m_functionsEmitted;    //已经入图的函数, 菱形调用时不重复翻译

        //特殊处理shared
        std::vector<std::unique_ptr<GLSL::Stmt>> m_sharedStmts;
    };
}
