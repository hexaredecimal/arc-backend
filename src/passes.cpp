#include "passes.hpp"
#include <algorithm>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace arcir {

namespace {

struct ConstVal {
    enum Kind { None, I32, I64, F64, Bool } kind = None;
    int64_t i = 0;
    double f = 0.0;
    bool b = false;
};

void replace_var_in_instr(Instr& ins, const std::unordered_map<std::string, std::string>& repl) {
    auto sub = [&](std::string& s) {
        std::string cur = s;
        for (int hop = 0; hop < 16; ++hop) {
            auto it = repl.find(cur);
            if (it == repl.end() || it->second == cur) break;
            cur = it->second;
        }
        s = cur;
    };
    if (!ins.lhs.empty()) sub(ins.lhs);
    if (!ins.rhs.empty()) sub(ins.rhs);
    for (auto& a : ins.args) sub(a);
    for (auto& pi : ins.phi_incomings) sub(pi.value);
    for (auto& fa : ins.field_inits) sub(fa.value);
}

void remove_phi_incoming_from(BasicBlock& bb, const std::string& dead_pred) {
    for (auto& ins : bb.instrs) {
        if (ins.op != OpCode::Phi) break;
        ins.phi_incomings.erase(
            std::remove_if(ins.phi_incomings.begin(), ins.phi_incomings.end(),
                           [&](const PhiIncoming& pi) { return pi.block == dead_pred; }),
            ins.phi_incomings.end());
    }
}

std::vector<std::string> successors_of(const BasicBlock& bb) {
    std::vector<std::string> out;
    if (bb.instrs.empty()) return out;
    const auto& term = bb.instrs.back();
    if (term.op == OpCode::Br) {
        out.push_back(term.target_block);
    } else if (term.op == OpCode::CondBr) {
        out.push_back(term.target_block);
        out.push_back(term.false_block);
    } else if (term.op == OpCode::SwitchUnion) {
        for (const auto& arm : term.switch_arms) out.push_back(arm.target_block);
        if (!term.false_block.empty()) out.push_back(term.false_block);
    }
    return out;
}

bool prune_unreachable_blocks(Function& fn, OptStats& stats) {
    if (fn.blocks.empty()) return false;
    std::unordered_map<std::string, size_t> idx_map;
    for (size_t i = 0; i < fn.blocks.size(); ++i) idx_map[fn.blocks[i].label] = i;

    std::unordered_set<std::string> visited;
    std::queue<std::string> q;
    visited.insert(fn.blocks[0].label);
    q.push(fn.blocks[0].label);

    while (!q.empty()) {
        std::string cur = q.front();
        q.pop();
        auto it = idx_map.find(cur);
        if (it == idx_map.end()) continue;
        for (const auto& succ : successors_of(fn.blocks[it->second])) {
            if (!visited.count(succ)) {
                visited.insert(succ);
                q.push(succ);
            }
        }
    }

    if (visited.size() == fn.blocks.size()) return false;

    std::vector<std::string> dead_labels;
    std::vector<BasicBlock> kept;
    for (auto& bb : fn.blocks) {
        if (visited.count(bb.label)) kept.push_back(std::move(bb));
        else {
            dead_labels.push_back(bb.label);
            stats.blocks_pruned++;
        }
    }
    fn.blocks = std::move(kept);
    for (auto& bb : fn.blocks) {
        for (const auto& dl : dead_labels) {
            remove_phi_incoming_from(bb, dl);
        }
    }
    return true;
}

bool fold_constants(Function& fn, OptStats& stats) {
    bool changed = false;
    std::unordered_map<std::string, ConstVal> consts;
    for (const auto& bb : fn.blocks) {
        for (const auto& ins : bb.instrs) {
            if (ins.result.empty()) continue;
            if (ins.op == OpCode::ConstI32) consts[ins.result] = {ConstVal::I32, ins.int_val, 0.0, false};
            else if (ins.op == OpCode::ConstI64) consts[ins.result] = {ConstVal::I64, ins.int_val, 0.0, false};
            else if (ins.op == OpCode::ConstF64) consts[ins.result] = {ConstVal::F64, 0, ins.float_val, false};
            else if (ins.op == OpCode::ConstBool) consts[ins.result] = {ConstVal::Bool, 0, 0.0, ins.bool_val};
        }
    }

    auto find_block = [&](const std::string& lbl) -> BasicBlock* {
        for (auto& b : fn.blocks) if (b.label == lbl) return &b;
        return nullptr;
    };

    for (auto& bb : fn.blocks) {
        for (auto& ins : bb.instrs) {
            if (ins.op == OpCode::CondBr) {
                auto it = consts.find(ins.lhs);
                if (it != consts.end() && it->second.kind == ConstVal::Bool) {
                    std::string keep = it->second.b ? ins.target_block : ins.false_block;
                    std::string drop = it->second.b ? ins.false_block : ins.target_block;
                    ins.op = OpCode::Br;
                    ins.lhs.clear();
                    ins.target_block = keep;
                    ins.false_block.clear();
                    if (keep != drop) {
                        if (BasicBlock* db = find_block(drop)) {
                            remove_phi_incoming_from(*db, bb.label);
                        }
                    }
                    stats.constants_folded++;
                    changed = true;
                }
                continue;
            }
            if (ins.result.empty()) continue;

            auto make_i = [&](OpCode cop, int64_t val) {
                ins.op = cop;
                ins.int_val = val;
                ins.lhs.clear();
                ins.rhs.clear();
                stats.constants_folded++;
                changed = true;
            };
            auto make_b = [&](bool val) {
                ins.op = OpCode::ConstBool;
                ins.bool_val = val;
                ins.lhs.clear();
                ins.rhs.clear();
                stats.constants_folded++;
                changed = true;
            };

            if (ins.op == OpCode::Not) {
                auto it = consts.find(ins.lhs);
                if (it != consts.end() && it->second.kind == ConstVal::Bool) {
                    make_b(!it->second.b);
                }
                continue;
            }
            if (ins.op == OpCode::Neg) {
                auto it = consts.find(ins.lhs);
                if (it != consts.end()) {
                    if (it->second.kind == ConstVal::I64) make_i(OpCode::ConstI64, -it->second.i);
                    else if (it->second.kind == ConstVal::I32) make_i(OpCode::ConstI32, -(int32_t)it->second.i);
                }
                continue;
            }

            if (ins.lhs.empty() || ins.rhs.empty()) continue;
            auto li = consts.find(ins.lhs);
            auto ri = consts.find(ins.rhs);
            bool l_const = (li != consts.end());
            bool r_const = (ri != consts.end());

            if (l_const && r_const && li->second.kind == ri->second.kind) {
                auto k = li->second.kind;
                if (k == ConstVal::I64 || k == ConstVal::I32) {
                    int64_t a = li->second.i, b = ri->second.i;
                    OpCode cop = (k == ConstVal::I64) ? OpCode::ConstI64 : OpCode::ConstI32;
                    switch (ins.op) {
                        case OpCode::Add: make_i(cop, a + b); break;
                        case OpCode::Sub: make_i(cop, a - b); break;
                        case OpCode::Mul: make_i(cop, a * b); break;
                        case OpCode::Div: if (b != 0) make_i(cop, a / b); break;
                        case OpCode::Mod: if (b != 0) make_i(cop, a % b); break;
                        case OpCode::Eq: make_b(a == b); break;
                        case OpCode::Ne: make_b(a != b); break;
                        case OpCode::Lt: make_b(a < b); break;
                        case OpCode::Le: make_b(a <= b); break;
                        case OpCode::Gt: make_b(a > b); break;
                        case OpCode::Ge: make_b(a >= b); break;
                        default: break;
                    }
                } else if (k == ConstVal::Bool) {
                    bool a = li->second.b, b = ri->second.b;
                    switch (ins.op) {
                        case OpCode::And: make_b(a && b); break;
                        case OpCode::Or:  make_b(a || b); break;
                        case OpCode::Eq:  make_b(a == b); break;
                        case OpCode::Ne:  make_b(a != b); break;
                        default: break;
                    }
                }
            } else {
                // Algebraic identities
                auto is_zero = [&](const ConstVal& c) {
                    return (c.kind == ConstVal::I64 || c.kind == ConstVal::I32) && c.i == 0;
                };
                auto is_one = [&](const ConstVal& c) {
                    return (c.kind == ConstVal::I64 || c.kind == ConstVal::I32) && c.i == 1;
                };
                if (ins.op == OpCode::Add) {
                    if (r_const && is_zero(ri->second)) {
                        ins.op = OpCode::Copy; ins.rhs.clear(); stats.constants_folded++; changed = true;
                    } else if (l_const && is_zero(li->second)) {
                        ins.op = OpCode::Copy; ins.lhs = ins.rhs; ins.rhs.clear(); stats.constants_folded++; changed = true;
                    }
                } else if (ins.op == OpCode::Sub && r_const && is_zero(ri->second)) {
                    ins.op = OpCode::Copy; ins.rhs.clear(); stats.constants_folded++; changed = true;
                } else if (ins.op == OpCode::Mul) {
                    if (r_const && is_one(ri->second)) {
                        ins.op = OpCode::Copy; ins.rhs.clear(); stats.constants_folded++; changed = true;
                    } else if (l_const && is_one(li->second)) {
                        ins.op = OpCode::Copy; ins.lhs = ins.rhs; ins.rhs.clear(); stats.constants_folded++; changed = true;
                    } else if ((r_const && is_zero(ri->second)) || (l_const && is_zero(li->second))) {
                        OpCode cop = (ins.type && ins.type->kind == TypeKind::I32) ? OpCode::ConstI32 : OpCode::ConstI64;
                        make_i(cop, 0);
                    }
                }
            }
        }
    }
    return changed;
}

bool propagate_copies_and_simplify_phis(Function& fn, OptStats& stats) {
    std::unordered_map<std::string, std::string> repl;
    bool changed = false;

    for (auto& bb : fn.blocks) {
        for (auto& ins : bb.instrs) {
            if (ins.op == OpCode::Copy && !ins.result.empty() && !ins.lhs.empty()) {
                repl[ins.result] = ins.lhs;
                stats.copies_propagated++;
                changed = true;
            } else if (ins.op == OpCode::Phi && !ins.result.empty()) {
                std::string unique;
                bool trivial = true;
                for (const auto& pi : ins.phi_incomings) {
                    if (pi.value == ins.result) continue;
                    if (unique.empty()) unique = pi.value;
                    else if (unique != pi.value) { trivial = false; break; }
                }
                if (trivial && !unique.empty()) {
                    ins.op = OpCode::Copy;
                    ins.lhs = unique;
                    ins.phi_incomings.clear();
                    repl[ins.result] = unique;
                    stats.phis_simplified++;
                    changed = true;
                }
            }
        }
    }

    if (!repl.empty()) {
        for (auto& bb : fn.blocks) {
            for (auto& ins : bb.instrs) {
                replace_var_in_instr(ins, repl);
            }
        }
    }
    return changed;
}

void add_uses_from_instr(const Instr& ins, std::unordered_map<std::string, int>& uses) {
    auto add = [&](const std::string& v) {
        if (!v.empty() && v[0] == '%') uses[v]++;
    };
    add(ins.lhs);
    add(ins.rhs);
    for (const auto& a : ins.args) add(a);
    for (const auto& pi : ins.phi_incomings) add(pi.value);
    for (const auto& fa : ins.field_inits) add(fa.value);
}

bool run_dce(Function& fn, OptStats& stats) {
    bool any_changed = false;
    bool changed = true;
    while (changed) {
        changed = false;
        std::unordered_map<std::string, int> uses;
        for (const auto& bb : fn.blocks) {
            for (const auto& ins : bb.instrs) {
                add_uses_from_instr(ins, uses);
            }
        }
        for (auto& bb : fn.blocks) {
            auto it = bb.instrs.begin();
            while (it != bb.instrs.end()) {
                if (!it->result.empty() && !has_side_effect(it->op) && uses[it->result] == 0) {
                    it = bb.instrs.erase(it);
                    stats.dead_instrs_removed++;
                    changed = true;
                    any_changed = true;
                } else {
                    ++it;
                }
            }
        }
    }
    return any_changed;
}

std::string format_instr(const Instr& ins) {
    std::ostringstream os;
    if (!ins.result.empty()) os << ins.result << " = ";
    switch (ins.op) {
        case OpCode::Phi:
            os << "phi " << type_to_string(ins.type) << " [";
            for (size_t i = 0; i < ins.phi_incomings.size(); ++i) {
                if (i > 0) os << ", ";
                os << "@" << ins.phi_incomings[i].block << ": " << ins.phi_incomings[i].value;
            }
            os << "]";
            break;
        case OpCode::Copy: os << "copy " << ins.lhs; break;
        case OpCode::ConstI32: os << "const i32 " << ins.int_val; break;
        case OpCode::ConstI64: os << "const i64 " << ins.int_val; break;
        case OpCode::ConstF64: os << "const f64 " << ins.float_val; break;
        case OpCode::ConstBool: os << "const bool " << (ins.bool_val ? "true" : "false"); break;
        case OpCode::ConstStr: os << "const str \"" << ins.str_val << "\""; break;
        case OpCode::ConstNull: os << "const null " << type_to_string(ins.type); break;
        case OpCode::Add: os << "add " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Sub: os << "sub " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Mul: os << "mul " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Div: os << "div " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Mod: os << "mod " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Neg: os << "neg " << ins.lhs; break;
        case OpCode::Eq: os << "eq " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Ne: os << "ne " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Lt: os << "lt " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Le: os << "le " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Gt: os << "gt " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Ge: os << "ge " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::And: os << "and " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Or:  os << "or " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Not: os << "not " << ins.lhs; break;
        case OpCode::StructInit:
            os << "struct_init " << ins.target_name << " { ";
            for (size_t i = 0; i < ins.field_inits.size(); ++i) {
                if (i > 0) os << ", ";
                os << ins.field_inits[i].field << ": " << ins.field_inits[i].value;
            }
            os << " }";
            break;
        case OpCode::StructGet: os << "struct_get " << ins.lhs << ", " << ins.target_name; break;
        case OpCode::StructSet: os << "struct_set " << ins.lhs << ", " << ins.target_name << ", " << ins.rhs; break;
        case OpCode::UnionInit:
            os << "union_init " << ins.type->name << "::" << ins.target_name;
            if (!ins.lhs.empty()) os << "(" << ins.lhs << ")";
            break;
        case OpCode::UnionIs: os << "union_is " << ins.lhs << ", " << ins.target_name; break;
        case OpCode::UnionGet: os << "union_get " << ins.lhs << ", " << ins.target_name; break;
        case OpCode::NewObj:
            os << "new " << ins.target_name << " { ";
            for (size_t i = 0; i < ins.field_inits.size(); ++i) {
                if (i > 0) os << ", ";
                os << ins.field_inits[i].field << ": " << ins.field_inits[i].value;
            }
            os << " }";
            break;
        case OpCode::FieldGet: os << "field_get " << ins.lhs << ", " << ins.target_name; break;
        case OpCode::FieldSet: os << "field_set " << ins.lhs << ", " << ins.target_name << ", " << ins.rhs; break;
        case OpCode::CastRef: os << "cast " << ins.lhs << " to " << type_to_string(ins.type); break;
        case OpCode::MakeBox: os << "make_box " << ins.lhs; break;
        case OpCode::BoxGet: os << "box_get " << ins.lhs; break;
        case OpCode::BoxSet: os << "box_set " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Alloc: os << "alloc " << type_to_string(ins.type->inner); break;
        case OpCode::Load: os << "load " << ins.lhs; break;
        case OpCode::Store: os << "store " << ins.lhs << ", " << ins.rhs; break;
        case OpCode::Closure:
            os << "closure @" << ins.target_name << " [";
            for (size_t i = 0; i < ins.args.size(); ++i) {
                if (i > 0) os << ", ";
                os << ins.args[i];
            }
            os << "]";
            break;
        case OpCode::Call:
            os << "call @" << ins.target_name << "(";
            for (size_t i = 0; i < ins.args.size(); ++i) {
                if (i > 0) os << ", ";
                os << ins.args[i];
            }
            os << ")";
            break;
        case OpCode::VCall:
            os << "vcall " << ins.lhs << "." << ins.target_name << "(";
            for (size_t i = 0; i < ins.args.size(); ++i) {
                if (i > 0) os << ", ";
                os << ins.args[i];
            }
            os << ")";
            break;
        case OpCode::CallClosure:
            os << "call_closure " << ins.lhs << "(";
            for (size_t i = 0; i < ins.args.size(); ++i) {
                if (i > 0) os << ", ";
                os << ins.args[i];
            }
            os << ")";
            break;
        case OpCode::ArcRetain:
            os << "arc_retain " << ins.lhs << " : " << type_to_string(ins.type);
            break;
        case OpCode::ArcRelease:
            os << "arc_release " << ins.lhs << " : " << type_to_string(ins.type);
            break;
        case OpCode::Br:
            os << "br @" << ins.target_block;
            break;
        case OpCode::CondBr:
            os << "cond_br " << ins.lhs << ", @" << ins.target_block << ", @" << ins.false_block;
            break;
        case OpCode::SwitchUnion:
            os << "switch_union " << ins.lhs << " { ";
            for (size_t i = 0; i < ins.switch_arms.size(); ++i) {
                if (i > 0) os << ", ";
                os << ins.switch_arms[i].variant << " => @" << ins.switch_arms[i].target_block;
            }
            if (!ins.false_block.empty()) {
                if (!ins.switch_arms.empty()) os << ", ";
                os << "default => @" << ins.false_block;
            }
            os << " }";
            break;
        case OpCode::Ret:
            os << "ret";
            if (!ins.lhs.empty()) os << " " << ins.lhs;
            break;
    }

    if (!ins.edge_arc_ops.empty()) {
        bool has_any = false;
        for (const auto& vec : ins.edge_arc_ops) if (!vec.empty()) { has_any = true; break; }
        if (has_any) {
            os << "  # edges:";
            for (size_t e = 0; e < ins.edge_arc_ops.size(); ++e) {
                if (ins.edge_arc_ops[e].empty()) continue;
                os << " [e" << e << ": ";
                for (size_t j = 0; j < ins.edge_arc_ops[e].size(); ++j) {
                    if (j > 0) os << ", ";
                    os << (ins.edge_arc_ops[e][j].is_retain ? "retain " : "release ")
                       << ins.edge_arc_ops[e][j].value;
                }
                os << "]";
            }
        }
    }
    return os.str();
}

} // namespace

OptStats run_ssa_optimizations(Module& mod) {
    OptStats stats;
    for (auto& fn : mod.functions) {
        for (int iter = 0; iter < 8; ++iter) {
            bool changed = false;
            changed |= prune_unreachable_blocks(fn, stats);
            changed |= fold_constants(fn, stats);
            changed |= propagate_copies_and_simplify_phis(fn, stats);
            changed |= run_dce(fn, stats);
            if (!changed) break;
        }
    }
    return stats;
}

std::string dump_module(const Module& mod) {
    std::ostringstream os;
    for (const auto& s : mod.structs) {
        os << "struct " << s.name << " { ";
        for (size_t i = 0; i < s.fields.size(); ++i) {
            if (i > 0) os << ", ";
            os << s.fields[i].name << ": " << type_to_string(s.fields[i].type);
        }
        os << " }\n";
    }
    for (const auto& u : mod.unions) {
        os << "union " << u.name << " { ";
        for (size_t i = 0; i < u.variants.size(); ++i) {
            if (i > 0) os << ", ";
            os << u.variants[i].name;
            if (u.variants[i].payload) os << "(" << type_to_string(u.variants[i].payload) << ")";
        }
        os << " }\n";
    }
    for (const auto& fn : mod.functions) {
        os << "fn @" << fn.name << "(";
        for (size_t i = 0; i < fn.params.size(); ++i) {
            if (i > 0) os << ", ";
            os << fn.params[i].name << ": " << type_to_string(fn.params[i].type);
        }
        os << ") -> " << type_to_string(fn.return_type) << " {\n";
        for (const auto& bb : fn.blocks) {
            os << "@" << bb.label << ":\n";
            for (const auto& ins : bb.instrs) {
                os << "  " << format_instr(ins) << "\n";
            }
        }
        os << "}\n\n";
    }
    return os.str();
}

} // namespace arcir
