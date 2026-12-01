#include "codegen_c.hpp"
#include <algorithm>
#include <iomanip>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace arcir {

namespace {

std::string c_ident(const std::string& s) {
    if (s.empty()) return "_empty";
    if (s[0] == '%') return "v_" + s.substr(1);
    if (s[0] == '@') return s.substr(1);
    return s;
}

std::string c_fn_name(const std::string& fn_name, const Module& mod) {
    if (fn_name == "main") return "arcir_user_main";
    if (mod.find_extern(fn_name) != nullptr) {
        if (fn_name == "print_i64") return "arc_print_i64";
        if (fn_name == "print_f64") return "arc_print_f64";
        if (fn_name == "print_bool") return "arc_print_bool";
        if (fn_name == "print_str") return "arc_print_str";
        if (fn_name == "str_concat") return "arc_str_concat";
        if (fn_name == "str_len") return "arc_str_len";
        if (fn_name == "str_eq") return "arc_str_eq";
        if (fn_name == "assert_eq_i64") return "arc_assert_eq_i64";
        if (fn_name == "assert_true") return "arc_assert_true";
    }
    return fn_name;
}

std::string mangle_type(const TypePtr& t) {
    if (!t) return "void";
    switch (t->kind) {
        case TypeKind::Void: return "void";
        case TypeKind::Bool: return "bool";
        case TypeKind::I32:  return "i32";
        case TypeKind::I64:  return "i64";
        case TypeKind::F64:  return "f64";
        case TypeKind::Str:  return "str";
        case TypeKind::Struct: return "S_" + t->name;
        case TypeKind::Union:  return "U_" + t->name;
        case TypeKind::Ref:    return "R_" + t->name;
        case TypeKind::Box:    return "B_" + mangle_type(t->inner);
        case TypeKind::Ptr:    return "P_" + mangle_type(t->inner);
        case TypeKind::Fn: {
            std::string s = "Fn_" + mangle_type(t->return_type);
            for (const auto& p : t->param_types) s += "_" + mangle_type(p);
            return s;
        }
    }
    return "unk";
}

std::string c_type(const TypePtr& t) {
    if (!t) return "void";
    switch (t->kind) {
        case TypeKind::Void:   return "void";
        case TypeKind::Bool:   return "bool";
        case TypeKind::I32:    return "int32_t";
        case TypeKind::I64:    return "int64_t";
        case TypeKind::F64:    return "double";
        case TypeKind::Str:    return "ArcStr*";
        case TypeKind::Struct: return t->name;
        case TypeKind::Union:  return t->name;
        case TypeKind::Ref:    return t->name + "*";
        case TypeKind::Box:    return "ArcBox_" + mangle_type(t->inner) + "*";
        case TypeKind::Ptr:    return c_type(t->inner) + "*";
        case TypeKind::Fn:     return "ArcClosure";
    }
    return "void";
}

std::string c_escape_str(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            default:
                if (c < 32 || c >= 127) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\x%02x", c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    out += "\"";
    return out;
}

std::string class_field_access(const ClassDecl* cls, const std::string& field, const Module& mod) {
    if (!cls) return field;
    for (const auto& f : cls->fields) {
        if (f.name == field) return f.name;
    }
    if (!cls->base_name.empty()) {
        std::string inner = class_field_access(mod.find_class(cls->base_name), field, mod);
        if (!inner.empty()) return "base." + inner;
    }
    return field;
}

const ClassDecl* find_method_owner(const ClassDecl* cls, const std::string& method, const Module& mod) {
    const ClassDecl* owner = nullptr;
    const ClassDecl* cur = cls;
    while (cur) {
        for (const auto& m : cur->methods) {
            if (m.name == method && !m.is_override) {
                owner = cur;
                break;
            }
        }
        cur = cur->base_name.empty() ? nullptr : mod.find_class(cur->base_name);
    }
    if (!owner) return cls;
    return owner;
}

std::string vtable_path_to(const ClassDecl* cls, const ClassDecl* owner, const Module& mod) {
    std::string prefix = "";
    const ClassDecl* cur = cls;
    while (cur && cur->name != owner->name) {
        prefix += "base.";
        cur = cur->base_name.empty() ? nullptr : mod.find_class(cur->base_name);
    }
    return prefix;
}

const MethodDecl* find_effective_method(const ClassDecl* cls, const std::string& method, const Module& mod) {
    const ClassDecl* cur = cls;
    while (cur) {
        for (const auto& m : cur->methods) {
            if (m.name == method) return &m;
        }
        cur = cur->base_name.empty() ? nullptr : mod.find_class(cur->base_name);
    }
    return nullptr;
}

void emit_retain_expr(std::ostream& os, const std::string& expr, const TypePtr& t, const Module& mod, const std::string& indent) {
    if (!t || !type_needs_arc(t, mod)) return;
    switch (t->kind) {
        case TypeKind::Str:
        case TypeKind::Ref:
        case TypeKind::Box:
            os << indent << "arc_retain(" << expr << ");\n";
            break;
        case TypeKind::Fn:
            os << indent << "arc_closure_retain(" << expr << ");\n";
            break;
        case TypeKind::Struct:
            os << indent << t->name << "_retain(&(" << expr << "));\n";
            break;
        case TypeKind::Union:
            os << indent << t->name << "_retain(&(" << expr << "));\n";
            break;
        default:
            break;
    }
}

void emit_release_expr(std::ostream& os, const std::string& expr, const TypePtr& t, const Module& mod, const std::string& indent) {
    if (!t || !type_needs_arc(t, mod)) return;
    switch (t->kind) {
        case TypeKind::Str:
        case TypeKind::Ref:
        case TypeKind::Box:
            os << indent << "arc_release(" << expr << ");\n";
            break;
        case TypeKind::Fn:
            os << indent << "arc_closure_release(" << expr << ");\n";
            break;
        case TypeKind::Struct:
            os << indent << t->name << "_release(&(" << expr << "));\n";
            break;
        case TypeKind::Union:
            os << indent << t->name << "_release(&(" << expr << "));\n";
            break;
        default:
            break;
    }
}

struct BoxDesc {
    std::string mangled;
    TypePtr inner;
};

struct ClosureSite {
    std::string env_name;
    std::string thunk_name;
    std::string target_fn;
    std::vector<TypePtr> cap_types;
    std::vector<TypePtr> call_param_types;
    TypePtr ret_type;
};

void collect_boxes_in_type(const TypePtr& t, const Module& mod,
                           std::unordered_map<std::string, BoxDesc>& boxes) {
    if (!t) return;
    if (t->kind == TypeKind::Box && t->inner) {
        std::string m = mangle_type(t->inner);
        if (!boxes.count(m)) boxes[m] = {m, t->inner};
        collect_boxes_in_type(t->inner, mod, boxes);
    } else if (t->kind == TypeKind::Ptr && t->inner) {
        collect_boxes_in_type(t->inner, mod, boxes);
    } else if (t->kind == TypeKind::Fn) {
        for (const auto& p : t->param_types) collect_boxes_in_type(p, mod, boxes);
        collect_boxes_in_type(t->return_type, mod, boxes);
    }
}

void topo_sort_aggregates(const Module& mod,
                          std::vector<std::pair<bool, std::string>>& order) {
    // bool is_union, name
    std::unordered_set<std::string> emitted;
    auto visit_type = [&](auto& self, const TypePtr& t) -> void {
        if (!t) return;
        if (t->kind == TypeKind::Struct && !emitted.count("S:" + t->name)) {
            emitted.insert("S:" + t->name);
            if (const auto* s = mod.find_struct(t->name)) {
                for (const auto& f : s->fields) self(self, f.type);
            }
            order.push_back({false, t->name});
        } else if (t->kind == TypeKind::Union && !emitted.count("U:" + t->name)) {
            emitted.insert("U:" + t->name);
            if (const auto* u = mod.find_union(t->name)) {
                for (const auto& v : u->variants) {
                    if (v.payload) self(self, v.payload);
                }
            }
            order.push_back({true, t->name});
        }
    };
    for (const auto& s : mod.structs) {
        if (!emitted.count("S:" + s.name)) {
            emitted.insert("S:" + s.name);
            for (const auto& f : s.fields) visit_type(visit_type, f.type);
            order.push_back({false, s.name});
        }
    }
    for (const auto& u : mod.unions) {
        if (!emitted.count("U:" + u.name)) {
            emitted.insert("U:" + u.name);
            for (const auto& v : u.variants) {
                if (v.payload) visit_type(visit_type, v.payload);
            }
            order.push_back({true, u.name});
        }
    }
}

void topo_sort_classes(const Module& mod, std::vector<const ClassDecl*>& out) {
    std::unordered_set<std::string> done;
    auto visit = [&](auto& self, const ClassDecl* c) -> void {
        if (!c || done.count(c->name)) return;
        if (!c->base_name.empty()) {
            self(self, mod.find_class(c->base_name));
        }
        done.insert(c->name);
        out.push_back(c);
    };
    for (const auto& c : mod.classes) visit(visit, &c);
}

std::string root_class_name(const ClassDecl* c, const Module& mod) {
    while (c && !c->base_name.empty()) {
        const ClassDecl* b = mod.find_class(c->base_name);
        if (!b) break;
        c = b;
    }
    return c ? c->name : "";
}

} // namespace

std::string generate_c(const Module& mod, const OptStats* opt_stats, const ArcStats* arc_stats) {
    std::ostringstream os;

    os << "/* Generated by ArcIR SSA-to-C Compiler Backend */\n";
    if (opt_stats || arc_stats) {
        os << "/* Pipeline Summary:";
        if (opt_stats) {
            os << " const_folded=" << opt_stats->constants_folded
               << " copies_prop=" << opt_stats->copies_propagated
               << " phis_simp=" << opt_stats->phis_simplified
               << " dce=" << opt_stats->dead_instrs_removed
               << " blocks_pruned=" << opt_stats->blocks_pruned;
        }
        if (arc_stats) {
            os << " | ARC: retains=" << (arc_stats->retains_inserted + arc_stats->edge_retains_inserted)
               << " releases=" << (arc_stats->releases_inserted + arc_stats->edge_releases_inserted)
               << " elided=" << arc_stats->ops_elided;
        }
        os << " */\n";
    }
    os << "#include \"arc_rt.h\"\n\n";

    // Forward declarations for structs, unions, classes
    for (const auto& s : mod.structs) {
        os << "typedef struct " << s.name << " " << s.name << ";\n";
    }
    for (const auto& u : mod.unions) {
        os << "typedef struct " << u.name << " " << u.name << ";\n";
    }
    for (const auto& c : mod.classes) {
        os << "typedef struct " << c.name << " " << c.name << ";\n";
        os << "typedef struct " << c.name << "_VTable " << c.name << "_VTable;\n";
    }
    if (!mod.structs.empty() || !mod.unions.empty() || !mod.classes.empty()) os << "\n";

    // Collect all Box types
    std::unordered_map<std::string, BoxDesc> boxes;
    for (const auto& s : mod.structs) for (const auto& f : s.fields) collect_boxes_in_type(f.type, mod, boxes);
    for (const auto& u : mod.unions) for (const auto& v : u.variants) collect_boxes_in_type(v.payload, mod, boxes);
    for (const auto& c : mod.classes) for (const auto& f : c.fields) collect_boxes_in_type(f.type, mod, boxes);
    for (const auto& fn : mod.functions) {
        for (const auto& p : fn.params) collect_boxes_in_type(p.type, mod, boxes);
        collect_boxes_in_type(fn.return_type, mod, boxes);
        for (const auto& kv : fn.value_types) collect_boxes_in_type(kv.second, mod, boxes);
    }
    for (const auto& kv : boxes) {
        os << "typedef struct ArcBox_" << kv.second.mangled << " ArcBox_" << kv.second.mangled << ";\n";
    }
    if (!boxes.empty()) os << "\n";

    // Emit structs and unions in topological value order
    std::vector<std::pair<bool, std::string>> agg_order;
    topo_sort_aggregates(mod, agg_order);

    for (const auto& item : agg_order) {
        if (!item.first) {
            const StructDecl* s = mod.find_struct(item.second);
            if (!s) continue;
            os << "struct " << s->name << " {\n";
            if (s->fields.empty()) {
                os << "    uint8_t _dummy;\n";
            } else {
                for (const auto& f : s->fields) {
                    os << "    " << c_type(f.type) << " " << f.name << ";\n";
                }
            }
            os << "};\n\n";
        } else {
            const UnionDecl* u = mod.find_union(item.second);
            if (!u) continue;
            os << "typedef enum " << u->name << "_Tag {\n";
            for (size_t i = 0; i < u->variants.size(); ++i) {
                os << "    " << u->name << "_TAG_" << u->variants[i].name << " = " << (i + 1) << ",\n";
            }
            os << "} " << u->name << "_Tag;\n\n";
            os << "struct " << u->name << " {\n";
            os << "    int32_t tag; /* 0 = uninitialized/empty */\n";
            bool has_payload = false;
            for (const auto& v : u->variants) if (v.payload) has_payload = true;
            if (has_payload) {
                os << "    union {\n";
                for (const auto& v : u->variants) {
                    if (v.payload) {
                        os << "        " << c_type(v.payload) << " " << v.name << ";\n";
                    }
                }
                os << "    } as;\n";
            }
            os << "};\n\n";
        }
    }

    // Emit struct & union ARC retain/release helpers (forward-declared first so mutual refs via Ref/Box work)
    for (const auto& item : agg_order) {
        const std::string& name = item.second;
        TypePtr t = Type::make_named(item.first ? TypeKind::Union : TypeKind::Struct, name);
        if (type_needs_arc(t, mod)) {
            os << "static inline void " << name << "_retain(" << name << "* v);\n";
            os << "static inline void " << name << "_release(" << name << "* v);\n";
        }
    }
    os << "\n";

    // Emit class layouts & vtable structs in inheritance order
    std::vector<const ClassDecl*> class_order;
    topo_sort_classes(mod, class_order);

    for (const ClassDecl* c : class_order) {
        os << "struct " << c->name << "_VTable {\n";
        if (c->base_name.empty()) {
            os << "    void (*destroy)(void* self);\n";
        } else {
            os << "    " << c->base_name << "_VTable base;\n";
        }
        for (const auto& m : c->methods) {
            if (!m.is_override) {
                os << "    " << c_type(m.return_type) << " (*" << m.name << ")(" << c->name << "* self";
                for (const auto& pt : m.param_types) os << ", " << c_type(pt);
                os << ");\n";
            }
        }
        os << "};\n\n";

        os << "struct " << c->name << " {\n";
        if (c->base_name.empty()) {
            os << "    ArcHeader hdr;\n";
            os << "    const " << c->name << "_VTable* vtable;\n";
        } else {
            os << "    " << c->base_name << " base;\n";
        }
        for (const auto& f : c->fields) {
            os << "    " << c_type(f.type) << " " << f.name << ";\n";
        }
        os << "};\n\n";
    }

    // Emit Box definitions and destructors
    for (const auto& kv : boxes) {
        const auto& bd = kv.second;
        os << "struct ArcBox_" << bd.mangled << " {\n";
        os << "    ArcHeader hdr;\n";
        os << "    " << c_type(bd.inner) << " value;\n";
        os << "};\n";
        if (type_needs_arc(bd.inner, mod)) {
            os << "static void ArcBox_" << bd.mangled << "_destroy(void* raw) {\n";
            os << "    ArcBox_" << bd.mangled << "* b = (ArcBox_" << bd.mangled << "*)raw;\n";
            emit_release_expr(os, "b->value", bd.inner, mod, "    ");
            os << "}\n";
            os << "static const ArcTypeInfo ARC_BOX_" << bd.mangled << "_TYPE = {\"box\", ArcBox_" << bd.mangled << "_destroy};\n\n";
        } else {
            os << "static const ArcTypeInfo ARC_BOX_" << bd.mangled << "_TYPE = {\"box\", NULL};\n\n";
        }
    }

    // Forward declare all user functions
    for (const auto& fn : mod.functions) {
        os << "static " << c_type(fn.return_type) << " " << c_fn_name(fn.name, mod) << "(";
        if (fn.params.empty()) {
            os << "void";
        } else {
            for (size_t i = 0; i < fn.params.size(); ++i) {
                if (i > 0) os << ", ";
                os << c_type(fn.params[i].type) << " " << c_ident(fn.params[i].name);
            }
        }
        os << ");\n";
    }
    os << "\n";

    // Emit struct & union ARC helper bodies now that classes & boxes are declared
    for (const auto& item : agg_order) {
        if (!item.first) {
            const StructDecl* s = mod.find_struct(item.second);
            if (!s) continue;
            TypePtr st = Type::make_named(TypeKind::Struct, s->name);
            if (!type_needs_arc(st, mod)) continue;

            os << "static inline void " << s->name << "_retain(" << s->name << "* v) {\n";
            os << "    if (!v) return;\n";
            for (const auto& f : s->fields) {
                emit_retain_expr(os, "v->" + f.name, f.type, mod, "    ");
            }
            os << "}\n";

            os << "static inline void " << s->name << "_release(" << s->name << "* v) {\n";
            os << "    if (!v) return;\n";
            for (const auto& f : s->fields) {
                emit_release_expr(os, "v->" + f.name, f.type, mod, "    ");
            }
            os << "}\n\n";
        } else {
            const UnionDecl* u = mod.find_union(item.second);
            if (!u) continue;
            TypePtr ut = Type::make_named(TypeKind::Union, u->name);
            if (!type_needs_arc(ut, mod)) continue;

            os << "static inline void " << u->name << "_retain(" << u->name << "* v) {\n";
            os << "    if (!v) return;\n";
            os << "    switch (v->tag) {\n";
            for (const auto& v : u->variants) {
                if (v.payload && type_needs_arc(v.payload, mod)) {
                    os << "        case " << u->name << "_TAG_" << v.name << ":\n";
                    emit_retain_expr(os, "v->as." + v.name, v.payload, mod, "            ");
                    os << "            break;\n";
                }
            }
            os << "        default: break;\n";
            os << "    }\n";
            os << "}\n";

            os << "static inline void " << u->name << "_release(" << u->name << "* v) {\n";
            os << "    if (!v) return;\n";
            os << "    switch (v->tag) {\n";
            for (const auto& v : u->variants) {
                if (v.payload && type_needs_arc(v.payload, mod)) {
                    os << "        case " << u->name << "_TAG_" << v.name << ":\n";
                    emit_release_expr(os, "v->as." + v.name, v.payload, mod, "            ");
                    os << "            break;\n";
                }
            }
            os << "        default: break;\n";
            os << "    }\n";
            os << "}\n\n";
        }
    }

    // Emit class field destructors, full destructors, TypeInfo, and VTable instances
    for (const ClassDecl* c : class_order) {
        os << "static void " << c->name << "_destroy_fields(" << c->name << "* self) {\n";
        for (const auto& f : c->fields) {
            emit_release_expr(os, "self->" + f.name, f.type, mod, "    ");
        }
        if (!c->base_name.empty()) {
            os << "    " << c->base_name << "_destroy_fields(&self->base);\n";
        }
        os << "}\n";

        os << "static void " << c->name << "_destroy(void* raw) {\n";
        os << "    " << c->name << "_destroy_fields((" << c->name << "*)raw);\n";
        os << "}\n";

        os << "static const ArcTypeInfo " << c->name << "_TYPE = {\"" << c->name << "\", " << c->name << "_destroy};\n";

        // Build effective vtable initializer recursively
        os << "static const " << c->name << "_VTable " << c->name << "_VTABLE = {\n";
        auto emit_vtable_init = [&](auto& self, const ClassDecl* cur, const std::string& indent) -> void {
            if (!cur->base_name.empty()) {
                os << indent << ".base = {\n";
                self(self, mod.find_class(cur->base_name), indent + "    ");
                os << indent << "},\n";
            } else {
                os << indent << ".destroy = " << c->name << "_destroy,\n";
            }
            for (const auto& m : cur->methods) {
                if (!m.is_override) {
                    const MethodDecl* eff = find_effective_method(c, m.name, mod);
                    std::string impl = eff ? c_fn_name(eff->impl_fn, mod) : c_fn_name(m.impl_fn, mod);
                    os << indent << "." << m.name << " = (" << c_type(m.return_type) << " (*)(" << cur->name << "*";
                    for (const auto& pt : m.param_types) os << ", " << c_type(pt);
                    os << "))" << impl << ",\n";
                }
            }
        };
        emit_vtable_init(emit_vtable_init, c, "    ");
        os << "};\n\n";
    }

    // Collect and emit Closure environment structs & thunks
    std::unordered_map<const Instr*, ClosureSite> closure_sites;
    int closure_seq = 0;
    for (const auto& fn : mod.functions) {
        for (const auto& bb : fn.blocks) {
            for (const auto& ins : bb.instrs) {
                if (ins.op == OpCode::Closure) {
                    ClosureSite cs;
                    cs.env_name = "ArcEnv_" + ins.target_name + "_" + std::to_string(closure_seq);
                    cs.thunk_name = "ArcThunk_" + ins.target_name + "_" + std::to_string(closure_seq);
                    closure_seq++;
                    cs.target_fn = ins.target_name;
                    for (const auto& cap : ins.args) {
                        auto it = fn.value_types.find(cap);
                        cs.cap_types.push_back(it != fn.value_types.end() ? it->second : Type::make_prim(TypeKind::I64));
                    }
                    if (ins.type && ins.type->kind == TypeKind::Fn) {
                        cs.call_param_types = ins.type->param_types;
                        cs.ret_type = ins.type->return_type;
                    } else if (const Function* tf = mod.find_function(ins.target_name)) {
                        for (size_t i = cs.cap_types.size(); i < tf->params.size(); ++i) {
                            cs.call_param_types.push_back(tf->params[i].type);
                        }
                        cs.ret_type = tf->return_type;
                    }
                    closure_sites[&ins] = cs;

                    if (!cs.cap_types.empty()) {
                        os << "typedef struct " << cs.env_name << " {\n";
                        os << "    ArcHeader hdr;\n";
                        for (size_t i = 0; i < cs.cap_types.size(); ++i) {
                            os << "    " << c_type(cs.cap_types[i]) << " cap_" << i << ";\n";
                        }
                        os << "} " << cs.env_name << ";\n";

                        bool env_has_arc = false;
                        for (const auto& ct : cs.cap_types) if (type_needs_arc(ct, mod)) env_has_arc = true;
                        if (env_has_arc) {
                            os << "static void " << cs.env_name << "_destroy(void* raw) {\n";
                            os << "    " << cs.env_name << "* env = (" << cs.env_name << "*)raw;\n";
                            for (size_t i = 0; i < cs.cap_types.size(); ++i) {
                                emit_release_expr(os, "env->cap_" + std::to_string(i), cs.cap_types[i], mod, "    ");
                            }
                            os << "}\n";
                            os << "static const ArcTypeInfo " << cs.env_name << "_TYPE = {\"closure_env\", "
                               << cs.env_name << "_destroy};\n";
                        } else {
                            os << "static const ArcTypeInfo " << cs.env_name << "_TYPE = {\"closure_env\", NULL};\n";
                        }
                    }

                    os << "static " << c_type(cs.ret_type) << " " << cs.thunk_name << "(void* raw_env";
                    for (size_t i = 0; i < cs.call_param_types.size(); ++i) {
                        os << ", " << c_type(cs.call_param_types[i]) << " a_" << i;
                    }
                    os << ") {\n";
                    if (!cs.cap_types.empty()) {
                        os << "    " << cs.env_name << "* env = (" << cs.env_name << "*)raw_env;\n";
                    } else {
                        os << "    (void)raw_env;\n";
                    }
                    os << "    ";
                    if (cs.ret_type && cs.ret_type->kind != TypeKind::Void) os << "return ";
                    os << c_fn_name(cs.target_fn, mod) << "(";
                    bool first_arg = true;
                    for (size_t i = 0; i < cs.cap_types.size(); ++i) {
                        if (!first_arg) os << ", ";
                        first_arg = false;
                        os << "env->cap_" << i;
                    }
                    for (size_t i = 0; i < cs.call_param_types.size(); ++i) {
                        if (!first_arg) os << ", ";
                        first_arg = false;
                        os << "a_" << i;
                    }
                    os << ");\n";
                    os << "}\n\n";
                }
            }
        }
    }

    // Emit function definitions
    for (const auto& fn : mod.functions) {
        os << "static " << c_type(fn.return_type) << " " << c_fn_name(fn.name, mod) << "(";
        if (fn.params.empty()) {
            os << "void";
        } else {
            for (size_t i = 0; i < fn.params.size(); ++i) {
                if (i > 0) os << ", ";
                os << c_type(fn.params[i].type) << " " << c_ident(fn.params[i].name);
            }
        }
        os << ") {\n";

        // Declare all SSA value locals (excluding params) zero-initialized
        std::unordered_set<std::string> param_names;
        for (const auto& p : fn.params) param_names.insert(p.name);

        std::vector<std::string> local_names;
        for (const auto& bb : fn.blocks) {
            for (const auto& ins : bb.instrs) {
                if (!ins.result.empty() && !param_names.count(ins.result)) {
                    if (std::find(local_names.begin(), local_names.end(), ins.result) == local_names.end()) {
                        local_names.push_back(ins.result);
                    }
                }
            }
        }
        for (const auto& ln : local_names) {
            TypePtr lt = fn.value_types.at(ln);
            os << "    " << c_type(lt) << " " << c_ident(ln) << " = {0};\n";
        }

        // Declare stack alloc backing storage variables
        for (const auto& bb : fn.blocks) {
            for (const auto& ins : bb.instrs) {
                if (ins.op == OpCode::Alloc) {
                    os << "    " << c_type(ins.type->inner) << " slot_" << ins.result.substr(1) << " = {0};\n";
                }
            }
        }

        // Map block labels to BasicBlock*
        std::unordered_map<std::string, const BasicBlock*> bmap;
        for (const auto& bb : fn.blocks) bmap[bb.label] = &bb;

        auto emit_edge_transition = [&](const BasicBlock& from_bb, const Instr& term,
                                        size_t edge_idx, const std::string& target_label,
                                        const std::string& indent) {
            const auto& ops = (edge_idx < term.edge_arc_ops.size()) ? term.edge_arc_ops[edge_idx] : std::vector<EdgeArcOp>{};
            // 1. Edge retains
            for (const auto& eop : ops) {
                if (eop.is_retain) {
                    emit_retain_expr(os, c_ident(eop.value), eop.type, mod, indent);
                }
            }
            // 2. Simultaneous Phi assignments
            const BasicBlock* target = bmap[target_label];
            std::vector<std::pair<std::string, std::string>> phi_copies;
            std::vector<TypePtr> phi_types;
            for (const auto& pins : target->instrs) {
                if (pins.op != OpCode::Phi) break;
                for (const auto& pi : pins.phi_incomings) {
                    if (pi.block == from_bb.label) {
                        phi_copies.push_back({c_ident(pins.result), c_ident(pi.value)});
                        phi_types.push_back(pins.type);
                        break;
                    }
                }
            }
            if (!phi_copies.empty()) {
                os << indent << "{\n";
                for (size_t k = 0; k < phi_copies.size(); ++k) {
                    os << indent << "    " << c_type(phi_types[k]) << " _phi_tmp_" << k
                       << " = " << phi_copies[k].second << ";\n";
                }
                for (size_t k = 0; k < phi_copies.size(); ++k) {
                    os << indent << "    " << phi_copies[k].first << " = _phi_tmp_" << k << ";\n";
                }
                os << indent << "}\n";
            }
            // 3. Edge releases
            for (const auto& eop : ops) {
                if (!eop.is_retain) {
                    emit_release_expr(os, c_ident(eop.value), eop.type, mod, indent);
                }
            }
            // 4. Jump
            os << indent << "goto bb_" << target_label << ";\n";
        };

        int tmp_seq = 0;

        for (size_t b = 0; b < fn.blocks.size(); ++b) {
            const auto& bb = fn.blocks[b];
            os << "bb_" << bb.label << ":;\n";

            for (size_t ii = 0; ii < bb.instrs.size(); ++ii) {
                const auto& ins = bb.instrs[ii];
                if (ins.op == OpCode::Phi) continue;

                std::string res = c_ident(ins.result);
                switch (ins.op) {
                    case OpCode::Copy:
                        os << "    " << res << " = " << c_ident(ins.lhs) << ";\n";
                        break;
                    case OpCode::ConstI32:
                        os << "    " << res << " = (int32_t)" << ins.int_val << ";\n";
                        break;
                    case OpCode::ConstI64:
                        os << "    " << res << " = (int64_t)" << ins.int_val << "LL;\n";
                        break;
                    case OpCode::ConstF64:
                        os << "    " << res << " = " << std::setprecision(17) << ins.float_val << ";\n";
                        break;
                    case OpCode::ConstBool:
                        os << "    " << res << " = " << (ins.bool_val ? "true" : "false") << ";\n";
                        break;
                    case OpCode::ConstStr:
                        os << "    " << res << " = arc_str_from_cstr(" << c_escape_str(ins.str_val) << ");\n";
                        break;
                    case OpCode::ConstNull:
                        if (ins.type && ins.type->kind == TypeKind::Fn) {
                            os << "    " << res << " = (ArcClosure){NULL, NULL};\n";
                        } else {
                            os << "    " << res << " = NULL;\n";
                        }
                        break;
                    case OpCode::Add:
                        os << "    " << res << " = " << c_ident(ins.lhs) << " + " << c_ident(ins.rhs) << ";\n";
                        break;
                    case OpCode::Sub:
                        os << "    " << res << " = " << c_ident(ins.lhs) << " - " << c_ident(ins.rhs) << ";\n";
                        break;
                    case OpCode::Mul:
                        os << "    " << res << " = " << c_ident(ins.lhs) << " * " << c_ident(ins.rhs) << ";\n";
                        break;
                    case OpCode::Div:
                        os << "    " << res << " = " << c_ident(ins.lhs) << " / " << c_ident(ins.rhs) << ";\n";
                        break;
                    case OpCode::Mod:
                        os << "    " << res << " = " << c_ident(ins.lhs) << " % " << c_ident(ins.rhs) << ";\n";
                        break;
                    case OpCode::Neg:
                        os << "    " << res << " = -" << c_ident(ins.lhs) << ";\n";
                        break;
                    case OpCode::Eq: {
                        auto it = fn.value_types.find(ins.lhs);
                        if (it != fn.value_types.end() && it->second->kind == TypeKind::Str) {
                            os << "    " << res << " = arc_str_eq(" << c_ident(ins.lhs) << ", " << c_ident(ins.rhs) << ");\n";
                        } else {
                            os << "    " << res << " = (" << c_ident(ins.lhs) << " == " << c_ident(ins.rhs) << ");\n";
                        }
                        break;
                    }
                    case OpCode::Ne: {
                        auto it = fn.value_types.find(ins.lhs);
                        if (it != fn.value_types.end() && it->second->kind == TypeKind::Str) {
                            os << "    " << res << " = !arc_str_eq(" << c_ident(ins.lhs) << ", " << c_ident(ins.rhs) << ");\n";
                        } else {
                            os << "    " << res << " = (" << c_ident(ins.lhs) << " != " << c_ident(ins.rhs) << ");\n";
                        }
                        break;
                    }
                    case OpCode::Lt: os << "    " << res << " = (" << c_ident(ins.lhs) << " < " << c_ident(ins.rhs) << ");\n"; break;
                    case OpCode::Le: os << "    " << res << " = (" << c_ident(ins.lhs) << " <= " << c_ident(ins.rhs) << ");\n"; break;
                    case OpCode::Gt: os << "    " << res << " = (" << c_ident(ins.lhs) << " > " << c_ident(ins.rhs) << ");\n"; break;
                    case OpCode::Ge: os << "    " << res << " = (" << c_ident(ins.lhs) << " >= " << c_ident(ins.rhs) << ");\n"; break;
                    case OpCode::And: os << "    " << res << " = (" << c_ident(ins.lhs) << " && " << c_ident(ins.rhs) << ");\n"; break;
                    case OpCode::Or:  os << "    " << res << " = (" << c_ident(ins.lhs) << " || " << c_ident(ins.rhs) << ");\n"; break;
                    case OpCode::Not: os << "    " << res << " = !" << c_ident(ins.lhs) << ";\n"; break;

                    case OpCode::StructInit: {
                        os << "    " << res << " = (" << ins.target_name << "){0};\n";
                        const StructDecl* sd = mod.find_struct(ins.target_name);
                        for (const auto& fa : ins.field_inits) {
                            os << "    " << res << "." << fa.field << " = " << c_ident(fa.value) << ";\n";
                            if (sd) {
                                for (const auto& f : sd->fields) {
                                    if (f.name == fa.field) {
                                        emit_retain_expr(os, res + "." + fa.field, f.type, mod, "    ");
                                    }
                                }
                            }
                        }
                        break;
                    }
                    case OpCode::StructGet:
                        os << "    " << res << " = " << c_ident(ins.lhs) << "." << ins.target_name << ";\n";
                        break;
                    case OpCode::StructSet: {
                        TypePtr st = fn.value_types.at(ins.lhs);
                        const StructDecl* sd = mod.find_struct(st->name);
                        TypePtr ft;
                        if (sd) for (const auto& f : sd->fields) if (f.name == ins.target_name) ft = f.type;
                        os << "    " << res << " = " << c_ident(ins.lhs) << ";\n";
                        if (type_needs_arc(st, mod)) {
                            os << "    " << st->name << "_retain(&" << res << ");\n";
                        }
                        if (ft && type_needs_arc(ft, mod)) {
                            emit_retain_expr(os, c_ident(ins.rhs), ft, mod, "    ");
                            emit_release_expr(os, res + "." + ins.target_name, ft, mod, "    ");
                        }
                        os << "    " << res << "." << ins.target_name << " = " << c_ident(ins.rhs) << ";\n";
                        break;
                    }
                    case OpCode::UnionInit: {
                        const UnionDecl* ud = mod.find_union(ins.type->name);
                        TypePtr pt;
                        if (ud) for (const auto& v : ud->variants) if (v.name == ins.target_name) pt = v.payload;
                        os << "    " << res << " = (" << ins.type->name << "){0};\n";
                        os << "    " << res << ".tag = " << ins.type->name << "_TAG_" << ins.target_name << ";\n";
                        if (!ins.lhs.empty()) {
                            os << "    " << res << ".as." << ins.target_name << " = " << c_ident(ins.lhs) << ";\n";
                            if (pt) emit_retain_expr(os, res + ".as." + ins.target_name, pt, mod, "    ");
                        }
                        break;
                    }
                    case OpCode::UnionIs: {
                        TypePtr ut = fn.value_types.at(ins.lhs);
                        os << "    " << res << " = (" << c_ident(ins.lhs) << ".tag == "
                           << ut->name << "_TAG_" << ins.target_name << ");\n";
                        break;
                    }
                    case OpCode::UnionGet:
                        os << "    " << res << " = " << c_ident(ins.lhs) << ".as." << ins.target_name << ";\n";
                        break;

                    case OpCode::NewObj: {
                        const ClassDecl* cls = mod.find_class(ins.target_name);
                        std::string root = root_class_name(cls, mod);
                        std::string vpath = vtable_path_to(cls, mod.find_class(root), mod);
                        os << "    " << res << " = (" << ins.target_name << "*)arc_alloc(sizeof("
                           << ins.target_name << "), &" << ins.target_name << "_TYPE);\n";
                        os << "    " << res << "->" << vpath << "vtable = (const " << root << "_VTable*)&"
                           << ins.target_name << "_VTABLE;\n";
                        for (const auto& fa : ins.field_inits) {
                            std::string fpath = class_field_access(cls, fa.field, mod);
                            os << "    " << res << "->" << fpath << " = " << c_ident(fa.value) << ";\n";
                            if (const auto* fd = find_class_field(cls, fa.field, mod)) {
                                emit_retain_expr(os, res + "->" + fpath, fd->type, mod, "    ");
                            }
                        }
                        break;
                    }
                    case OpCode::FieldGet: {
                        TypePtr ct = fn.value_types.at(ins.lhs);
                        const ClassDecl* cls = mod.find_class(ct->name);
                        std::string fpath = class_field_access(cls, ins.target_name, mod);
                        os << "    " << res << " = " << c_ident(ins.lhs) << "->" << fpath << ";\n";
                        break;
                    }
                    case OpCode::FieldSet: {
                        TypePtr ct = fn.value_types.at(ins.lhs);
                        const ClassDecl* cls = mod.find_class(ct->name);
                        std::string fpath = class_field_access(cls, ins.target_name, mod);
                        const FieldDecl* fd = find_class_field(cls, ins.target_name, mod);
                        if (fd && type_needs_arc(fd->type, mod)) {
                            emit_retain_expr(os, c_ident(ins.rhs), fd->type, mod, "    ");
                            emit_release_expr(os, c_ident(ins.lhs) + "->" + fpath, fd->type, mod, "    ");
                        }
                        os << "    " << c_ident(ins.lhs) << "->" << fpath << " = " << c_ident(ins.rhs) << ";\n";
                        break;
                    }
                    case OpCode::CastRef:
                        os << "    " << res << " = (" << c_type(ins.type) << ")" << c_ident(ins.lhs) << ";\n";
                        break;

                    case OpCode::MakeBox: {
                        std::string m = mangle_type(ins.type->inner);
                        os << "    " << res << " = (ArcBox_" << m << "*)arc_alloc(sizeof(ArcBox_" << m
                           << "), &ARC_BOX_" << m << "_TYPE);\n";
                        os << "    " << res << "->value = " << c_ident(ins.lhs) << ";\n";
                        emit_retain_expr(os, res + "->value", ins.type->inner, mod, "    ");
                        break;
                    }
                    case OpCode::BoxGet:
                        os << "    " << res << " = " << c_ident(ins.lhs) << "->value;\n";
                        break;
                    case OpCode::BoxSet: {
                        TypePtr bt = fn.value_types.at(ins.lhs);
                        if (bt && bt->kind == TypeKind::Box && type_needs_arc(bt->inner, mod)) {
                            emit_retain_expr(os, c_ident(ins.rhs), bt->inner, mod, "    ");
                            emit_release_expr(os, c_ident(ins.lhs) + "->value", bt->inner, mod, "    ");
                        }
                        os << "    " << c_ident(ins.lhs) << "->value = " << c_ident(ins.rhs) << ";\n";
                        break;
                    }

                    case OpCode::Alloc:
                        os << "    " << res << " = &slot_" << ins.result.substr(1) << ";\n";
                        break;
                    case OpCode::Load:
                        os << "    " << res << " = *(" << c_ident(ins.lhs) << ");\n";
                        break;
                    case OpCode::Store: {
                        TypePtr pt = fn.value_types.at(ins.lhs);
                        if (pt && pt->kind == TypeKind::Ptr && type_needs_arc(pt->inner, mod)) {
                            emit_retain_expr(os, c_ident(ins.rhs), pt->inner, mod, "    ");
                            emit_release_expr(os, "*(" + c_ident(ins.lhs) + ")", pt->inner, mod, "    ");
                        }
                        os << "    *(" << c_ident(ins.lhs) << ") = " << c_ident(ins.rhs) << ";\n";
                        break;
                    }

                    case OpCode::Closure: {
                        const auto& cs = closure_sites.at(&ins);
                        if (cs.cap_types.empty()) {
                            os << "    " << res << " = (ArcClosure){(void*)" << cs.thunk_name << ", NULL};\n";
                        } else {
                            std::string env_v = "_env_" + std::to_string(tmp_seq++);
                            os << "    " << cs.env_name << "* " << env_v << " = (" << cs.env_name
                               << "*)arc_alloc(sizeof(" << cs.env_name << "), &" << cs.env_name << "_TYPE);\n";
                            for (size_t i = 0; i < ins.args.size(); ++i) {
                                os << "    " << env_v << "->cap_" << i << " = " << c_ident(ins.args[i]) << ";\n";
                                emit_retain_expr(os, env_v + "->cap_" + std::to_string(i), cs.cap_types[i], mod, "    ");
                            }
                            os << "    " << res << " = (ArcClosure){(void*)" << cs.thunk_name << ", (void*)" << env_v << "};\n";
                        }
                        break;
                    }
                    case OpCode::Call: {
                        os << "    ";
                        if (!res.empty() && ins.type && ins.type->kind != TypeKind::Void) {
                            os << res << " = ";
                        }
                        os << c_fn_name(ins.target_name, mod) << "(";
                        for (size_t i = 0; i < ins.args.size(); ++i) {
                            if (i > 0) os << ", ";
                            os << c_ident(ins.args[i]);
                        }
                        os << ");\n";
                        break;
                    }
                    case OpCode::VCall: {
                        TypePtr ct = fn.value_types.at(ins.lhs);
                        const ClassDecl* cls = mod.find_class(ct->name);
                        const ClassDecl* owner = find_method_owner(cls, ins.target_name, mod);
                        std::string vpath = vtable_path_to(cls, owner, mod);
                        std::string obj_expr = c_ident(ins.lhs);
                        std::string owner_cast = "(" + owner->name + "*)" + obj_expr;
                        os << "    ";
                        if (!res.empty() && ins.type && ins.type->kind != TypeKind::Void) {
                            os << res << " = ";
                        }
                        os << "((" << obj_expr << "->" << vpath << "vtable)->" << ins.target_name << ")(" << owner_cast;
                        for (const auto& a : ins.args) {
                            os << ", " << c_ident(a);
                        }
                        os << ");\n";
                        break;
                    }
                    case OpCode::CallClosure: {
                        TypePtr ft = fn.value_types.at(ins.lhs);
                        std::string cl_v = c_ident(ins.lhs);
                        os << "    ";
                        if (!res.empty() && ins.type && ins.type->kind != TypeKind::Void) {
                            os << res << " = ";
                        }
                        os << "((" << c_type(ft->return_type) << " (*)(void*";
                        for (const auto& pt : ft->param_types) os << ", " << c_type(pt);
                        os << "))" << cl_v << ".fn)(" << cl_v << ".env";
                        for (const auto& a : ins.args) os << ", " << c_ident(a);
                        os << ");\n";
                        break;
                    }

                    case OpCode::ArcRetain:
                        emit_retain_expr(os, c_ident(ins.lhs), ins.type, mod, "    ");
                        break;
                    case OpCode::ArcRelease:
                        if (ins.type && ins.type->kind == TypeKind::Ptr) {
                            emit_release_expr(os, "*(" + c_ident(ins.lhs) + ")", ins.type->inner, mod, "    ");
                        } else {
                            emit_release_expr(os, c_ident(ins.lhs), ins.type, mod, "    ");
                        }
                        break;

                    case OpCode::Br:
                        emit_edge_transition(bb, ins, 0, ins.target_block, "    ");
                        break;
                    case OpCode::CondBr:
                        os << "    if (" << c_ident(ins.lhs) << ") {\n";
                        emit_edge_transition(bb, ins, 0, ins.target_block, "        ");
                        os << "    } else {\n";
                        emit_edge_transition(bb, ins, 1, ins.false_block, "        ");
                        os << "    }\n";
                        break;
                    case OpCode::SwitchUnion: {
                        TypePtr ut = fn.value_types.at(ins.lhs);
                        os << "    switch (" << c_ident(ins.lhs) << ".tag) {\n";
                        for (size_t e = 0; e < ins.switch_arms.size(); ++e) {
                            const auto& arm = ins.switch_arms[e];
                            os << "        case " << ut->name << "_TAG_" << arm.variant << ": {\n";
                            emit_edge_transition(bb, ins, e, arm.target_block, "            ");
                            os << "        }\n";
                        }
                        if (!ins.false_block.empty()) {
                            os << "        default: {\n";
                            emit_edge_transition(bb, ins, ins.switch_arms.size(), ins.false_block, "            ");
                            os << "        }\n";
                        }
                        os << "    }\n";
                        break;
                    }
                    case OpCode::Ret: {
                        bool has_ret_val = !ins.lhs.empty() && fn.return_type && fn.return_type->kind != TypeKind::Void;
                        std::string ret_tmp;
                        if (has_ret_val) {
                            ret_tmp = "_ret_" + std::to_string(tmp_seq++);
                            os << "    " << c_type(fn.return_type) << " " << ret_tmp << " = " << c_ident(ins.lhs) << ";\n";
                        }
                        // Emit any trailing ArcRelease instructions placed right after Ret in IR
                        for (size_t j = ii + 1; j < bb.instrs.size(); ++j) {
                            const auto& rel = bb.instrs[j];
                            if (rel.op == OpCode::ArcRelease) {
                                if (rel.type && rel.type->kind == TypeKind::Ptr) {
                                    emit_release_expr(os, "*(" + c_ident(rel.lhs) + ")", rel.type->inner, mod, "    ");
                                } else {
                                    emit_release_expr(os, c_ident(rel.lhs), rel.type, mod, "    ");
                                }
                            }
                        }
                        if (has_ret_val) {
                            os << "    return " << ret_tmp << ";\n";
                        } else {
                            os << "    return;\n";
                        }
                        ii = bb.instrs.size(); // done with this block
                        break;
                    }
                    case OpCode::Phi:
                        break;
                }
            }
        }
        os << "}\n\n";
    }

    // Emit C main entry wrapper with automatic ARC leak check if user defined @main
    if (const Function* umain = mod.find_function("main")) {
        os << "int main(void) {\n";
        if (umain->return_type && umain->return_type->kind != TypeKind::Void) {
            os << "    " << c_type(umain->return_type) << " exit_code = arcir_user_main();\n";
        } else {
            os << "    arcir_user_main();\n";
            os << "    int exit_code = 0;\n";
        }
        os << "    if (arc_rt_verify_no_leaks() != 0) {\n";
        os << "        return 1;\n";
        os << "    }\n";
        os << "    return (int)exit_code;\n";
        os << "}\n";
    }

    return os.str();
}

} // namespace arcir
