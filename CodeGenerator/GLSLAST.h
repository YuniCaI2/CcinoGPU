#pragma once
#include <cstdint>
#include <vector>
#include <memory>
#include <string>
#include <unordered_map>

namespace Ccino::GLSL {
    enum class Kind {
        //Stmt
        DeclStmt,
        IfStmt,
        ForStmt,
        WhileStmt,
        ReturnStmt,
        BreakStmt,
        ContinueStmt,
        NullStmt,
        CompoundStmt,
        Expr,
        LoweringStmt,

        //Decl
        FunctionDecl,
        StructDecl,
        BufferRefDecl,
    };
    struct Expr;

    struct Stmt {
        virtual ~Stmt() = default;
        virtual std::string EmitGLSL() = 0;
        virtual Kind GetKind() = 0;
    };

    struct VarDecl {
        std::string type;
        std::string name;
        std::string dimensions;
        std::unique_ptr<Stmt> initStmt;
    };

    struct DeclStmt : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::vector<VarDecl> decls;
    };

    struct IfStmt : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::unique_ptr<Stmt> condStmt;
        std::unique_ptr<Stmt> thenStmt;
        std::unique_ptr<Stmt> elseStmt;
    };

    struct ForStmt : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::unique_ptr<Stmt> initStmt;
        std::unique_ptr<Stmt> condStmt;
        std::unique_ptr<Stmt> incStmt;
        std::unique_ptr<Stmt> body;
    };


    struct WhileStmt : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::unique_ptr<Stmt> condStmt;
        std::unique_ptr<Stmt> body;
    };

    struct ReturnStmt : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::string text = "return";
        std::unique_ptr<Stmt> returnStmt;
    };

    struct BreakStmt : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::string text = "break";
    };

    struct ContinueStmt : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::string text = "continue";
    };

    struct NullStmt : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::string text = ";";
    };

    struct CompoundStmt : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::vector<std::unique_ptr<Stmt>> fields;
    };

    struct Expr : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::string text;
    };


    struct LoweringStmt : Stmt {
        Kind GetKind() override;
        std::string EmitGLSL() override;
        std::vector<std::unique_ptr<Stmt>> fields;
        std::unique_ptr<Expr> expr; //现在
    };

    struct Decl {
        virtual ~Decl() = default;
        virtual Kind GetKind() = 0;
        virtual std::string EmitGLSL() = 0;
        std::string name;
    };

    struct DeclField {
        std::string type;
        std::string name;
        std::string dimensions; //这个是扩展值
        std::string EmitGLSL();
    };

    struct FunctionDecl : Decl {
        virtual Kind GetKind() override;
        virtual std::string EmitGLSL() override;
        std::string returnType;
        std::vector<std::unique_ptr<DeclField>> fields;
        std::unique_ptr<Stmt> body;
        std::vector<std::string> depDeclNames; //body 内部的对象
    };


    struct StructDecl : Decl {
        virtual Kind GetKind() override;
        virtual std::string EmitGLSL() override;
        std::vector<std::unique_ptr<DeclField>> fields;
        bool isBufferReference = false; //是否是SSBO的BufferReference
        bool isBuiltin = false; //是否是内置类型
        uint32_t bufferReferenceAlign = 16; //buffer_reference_align, 决定 ref[i] 的步长: 块大小向上取整到它的倍数
    };

    struct BufferRefDecl : StructDecl {
        virtual Kind GetKind() override;
    };


    //这是严格的DAG
    struct DeclGraph {
        std::unordered_map<std::string, std::unique_ptr<Decl>> nodes;
        std::unordered_map<std::string, std::vector<std::string>> edges;
    };

    //Binding
    struct UniformBinding {
        std::vector<std::unique_ptr<DeclField>> fields;
        std::string EmitGLSL();
    };

    struct PushConstantBinding {
        std::string EmitGLSL();
    };

    struct TextureBinding {
        std::string EmitGLSL();
    };


    struct OutBinding {
        std::vector<std::unique_ptr<DeclField>> fields;
        std::string EmitGLSL(bool in = false);
    };
    //FSIn 即是VSOut，所以此处不需要再创建一个FSIn

    //TODO: 全局的Texture 的descriptor indexing 绑定

}
