#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace arcir {

struct Module;

enum class TypeKind {
    Void,
    Bool,
    I32,
    I64,
    F64,
    Str,
    Struct,
    Union,
    Ref,
    Box,
    Ptr,
    Fn,
};

struct Type;
using TypePtr = std::shared_ptr<Type>;

struct Type {
    TypeKind kind = TypeKind::Void;
    std::string name;                  // Struct, Union, or Ref class name
    TypePtr inner;                     // Box<T> or Ptr<T>
    std::vector<TypePtr> param_types;  // Fn
    TypePtr return_type;               // Fn

    static TypePtr make_prim(TypeKind k) {
        auto t = std::make_shared<Type>();
        t->kind = k;
        return t;
    }
    static TypePtr make_named(TypeKind k, const std::string& n) {
        auto t = std::make_shared<Type>();
        t->kind = k;
        t->name = n;
        return t;
    }
    static TypePtr make_wrapped(TypeKind k, TypePtr inner) {
        auto t = std::make_shared<Type>();
        t->kind = k;
        t->inner = std::move(inner);
        return t;
    }
    static TypePtr make_fn(std::vector<TypePtr> params, TypePtr ret) {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Fn;
        t->param_types = std::move(params);
        t->return_type = std::move(ret);
        return t;
    }
};

inline bool type_equals(const TypePtr& a, const TypePtr& b) {
    if (!a || !b) return a == b;
    if (a->kind != b->kind) return false;
    if (a->name != b->name) return false;
    if ((a->inner != nullptr) != (b->inner != nullptr)) return false;
    if (a->inner && !type_equals(a->inner, b->inner)) return false;
    if (a->param_types.size() != b->param_types.size()) return false;
    for (size_t i = 0; i < a->param_types.size(); ++i) {
        if (!type_equals(a->param_types[i], b->param_types[i])) return false;
    }
    if ((a->return_type != nullptr) != (b->return_type != nullptr)) return false;
    if (a->return_type && !type_equals(a->return_type, b->return_type)) return false;
    return true;
}

inline std::string type_to_string(const TypePtr& t) {
    if (!t) return "void";
    switch (t->kind) {
        case TypeKind::Void:   return "void";
        case TypeKind::Bool:   return "bool";
        case TypeKind::I32:    return "i32";
        case TypeKind::I64:    return "i64";
        case TypeKind::F64:    return "f64";
        case TypeKind::Str:    return "str";
        case TypeKind::Struct: return "struct " + t->name;
        case TypeKind::Union:  return "union " + t->name;
        case TypeKind::Ref:    return "ref " + t->name;
        case TypeKind::Box:    return "box " + type_to_string(t->inner);
        case TypeKind::Ptr:    return "ptr " + type_to_string(t->inner);
        case TypeKind::Fn: {
            std::string s = "fn(";
            for (size_t i = 0; i < t->param_types.size(); ++i) {
                if (i > 0) s += ", ";
                s += type_to_string(t->param_types[i]);
            }
            s += ") -> " + type_to_string(t->return_type);
            return s;
        }
    }
    return "?";
}

struct FieldDecl {
    std::string name;
    TypePtr type;
};

struct StructDecl {
    std::string name;
    std::vector<FieldDecl> fields;
};

struct UnionVariant {
    std::string name;
    TypePtr payload; // nullptr for unit variant
};

struct UnionDecl {
    std::string name;
    std::vector<UnionVariant> variants;
};

struct MethodDecl {
    std::string name;
    bool is_override = false;
    std::vector<TypePtr> param_types; // excluding implicit self
    TypePtr return_type;
    std::string impl_fn; // @ClassName_method
};

struct ClassDecl {
    std::string name;
    std::string base_name; // empty if root class
    std::vector<FieldDecl> fields;
    std::vector<MethodDecl> methods;
};

struct ExternFnDecl {
    std::string name;
    std::vector<TypePtr> param_types;
    TypePtr return_type;
};

enum class OpCode {
    Phi,
    Copy,
    ConstI32,
    ConstI64,
    ConstF64,
    ConstBool,
    ConstStr,
    ConstNull,

    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Neg,

    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,

    And,
    Or,
    Not,

    StructInit,
    StructGet,
    StructSet,

    UnionInit,
    UnionIs,
    UnionGet,

    NewObj,
    FieldGet,
    FieldSet,
    CastRef,

    MakeBox,
    BoxGet,
    BoxSet,

    Alloc,
    Load,
    Store,

    Closure,
    Call,
    VCall,
    CallClosure,

    // Inserted by ARC pass
    ArcRetain,
    ArcRelease,

    // Terminators
    Br,
    CondBr,
    SwitchUnion,
    Ret,
};

struct PhiIncoming {
    std::string block;
    std::string value;
};

struct FieldInitArg {
    std::string field;
    std::string value;
};

struct SwitchArm {
    std::string variant;
    std::string target_block;
};

struct EdgeArcOp {
    bool is_retain = false;
    std::string value;
    TypePtr type;
};

struct Instr {
    OpCode op = OpCode::Copy;
    std::string result;   // %name or empty
    TypePtr type;         // type of result (or operand type for retain/release/store/field_set/etc.)
    int line = 0;

    // Operands depending on op
    int64_t int_val = 0;
    double float_val = 0.0;
    bool bool_val = false;
    std::string str_val;

    std::string lhs;
    std::string rhs;
    std::string target_name; // function name, field name, variant name, class name, method name

    std::vector<std::string> args;
    std::vector<PhiIncoming> phi_incomings;
    std::vector<FieldInitArg> field_inits;
    std::vector<SwitchArm> switch_arms;

    // Terminator targets
    std::string target_block;
    std::string false_block;
    // Edge ARC actions indexed parallel to outgoing edges:
    // Br: [0] -> target_block
    // CondBr: [0] -> target_block (true), [1] -> false_block (false)
    // SwitchUnion: [0..N-1] -> switch_arms[i], [N] -> false_block (default)
    std::vector<std::vector<EdgeArcOp>> edge_arc_ops;
};

struct BasicBlock {
    std::string label;
    std::vector<Instr> instrs;
};

struct Param {
    std::string name;
    TypePtr type;
};

struct Function {
    std::string name; // without '@'
    std::vector<Param> params;
    TypePtr return_type;
    std::vector<BasicBlock> blocks;
    std::unordered_map<std::string, TypePtr> value_types; // %name -> TypePtr
};

struct Module {
    std::vector<StructDecl> structs;
    std::vector<UnionDecl> unions;
    std::vector<ClassDecl> classes;
    std::vector<ExternFnDecl> externs;
    std::vector<Function> functions;

    const StructDecl* find_struct(const std::string& name) const {
        for (const auto& s : structs) if (s.name == name) return &s;
        return nullptr;
    }
    const UnionDecl* find_union(const std::string& name) const {
        for (const auto& u : unions) if (u.name == name) return &u;
        return nullptr;
    }
    const ClassDecl* find_class(const std::string& name) const {
        for (const auto& c : classes) if (c.name == name) return &c;
        return nullptr;
    }
    const ExternFnDecl* find_extern(const std::string& name) const {
        for (const auto& e : externs) if (e.name == name) return &e;
        return nullptr;
    }
    const Function* find_function(const std::string& name) const {
        for (const auto& f : functions) if (f.name == name) return &f;
        return nullptr;
    }
};

inline bool type_needs_arc(const TypePtr& t, const Module& mod, int depth = 0) {
    if (!t || depth > 32) return false;
    switch (t->kind) {
        case TypeKind::Str:
        case TypeKind::Ref:
        case TypeKind::Box:
        case TypeKind::Fn:
            return true;
        case TypeKind::Struct: {
            const auto* s = mod.find_struct(t->name);
            if (!s) return false;
            for (const auto& f : s->fields) {
                if (type_needs_arc(f.type, mod, depth + 1)) return true;
            }
            return false;
        }
        case TypeKind::Union: {
            const auto* u = mod.find_union(t->name);
            if (!u) return false;
            for (const auto& v : u->variants) {
                if (v.payload && type_needs_arc(v.payload, mod, depth + 1)) return true;
            }
            return false;
        }
        default:
            return false;
    }
}

inline bool is_terminator(OpCode op) {
    return op == OpCode::Br || op == OpCode::CondBr ||
           op == OpCode::SwitchUnion || op == OpCode::Ret;
}

inline bool has_side_effect(OpCode op) {
    switch (op) {
        case OpCode::FieldSet:
        case OpCode::BoxSet:
        case OpCode::Alloc:
        case OpCode::Store:
        case OpCode::Call:
        case OpCode::VCall:
        case OpCode::CallClosure:
        case OpCode::ArcRetain:
        case OpCode::ArcRelease:
        case OpCode::Br:
        case OpCode::CondBr:
        case OpCode::SwitchUnion:
        case OpCode::Ret:
            return true;
        default:
            return false;
    }
}

inline std::vector<FieldDecl> all_class_fields(const ClassDecl* cls, const Module& mod) {
    std::vector<FieldDecl> out;
    if (!cls) return out;
    if (!cls->base_name.empty()) {
        out = all_class_fields(mod.find_class(cls->base_name), mod);
    }
    for (const auto& f : cls->fields) out.push_back(f);
    return out;
}

inline const FieldDecl* find_class_field(const ClassDecl* cls, const std::string& field, const Module& mod) {
    while (cls) {
        for (const auto& f : cls->fields) {
            if (f.name == field) return &f;
        }
        cls = cls->base_name.empty() ? nullptr : mod.find_class(cls->base_name);
    }
    return nullptr;
}

} // namespace arcir
