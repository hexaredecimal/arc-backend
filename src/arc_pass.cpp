#include "arc_pass.hpp"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace arcir {

namespace {

bool is_arc_var(const Function& fn, const Module& mod, const std::string& v) {
    if (v.empty() || v[0] != '%') return false;
    auto it = fn.value_types.find(v);
    if (it == fn.value_types.end()) return false;
    return type_needs_arc(it->second, mod);
}

TypePtr var_type(const Function& fn, const std::string& v) {
    auto it = fn.value_types.find(v);
    return it != fn.value_types.end() ? it->second : nullptr;
}

std::vector<std::string> instr_arc_uses(const Instr& ins, const Function& fn, const Module& mod) {
    std::vector<std::string> raw;
    auto add = [&](const std::string& v) {
        if (is_arc_var(fn, mod, v)) raw.push_back(v);
    };
    if (ins.op != OpCode::Phi) {
        add(ins.lhs);
        add(ins.rhs);
        for (const auto& a : ins.args) add(a);
        for (const auto& fa : ins.field_inits) add(fa.value);
    }
    // Deduplicate while preserving deterministic order
    std::vector<std::string> uniq;
    for (const auto& v : raw) {
        if (std::find(uniq.begin(), uniq.end(), v) == uniq.end()) {
            uniq.push_back(v);
        }
    }
    return uniq;
}

bool result_needs_borrow_retain(OpCode op) {
    switch (op) {
        case OpCode::Load:
        case OpCode::FieldGet:
        case OpCode::BoxGet:
        case OpCode::StructGet:
        case OpCode::UnionGet:
        case OpCode::CastRef:
        case OpCode::Copy:
            return true;
        default:
            return false;
    }
}

struct EdgeTarget {
    std::string target_block;
};

std::vector<EdgeTarget> outgoing_edges(const Instr& term) {
    std::vector<EdgeTarget> edges;
    if (term.op == OpCode::Br) {
        edges.push_back({term.target_block});
    } else if (term.op == OpCode::CondBr) {
        edges.push_back({term.target_block});
        edges.push_back({term.false_block});
    } else if (term.op == OpCode::SwitchUnion) {
        for (const auto& arm : term.switch_arms) {
            edges.push_back({arm.target_block});
        }
        if (!term.false_block.empty()) {
            edges.push_back({term.false_block});
        }
    }
    return edges;
}

void process_function(Function& fn, const Module& mod, ArcStats& stats, bool optimize_arc) {
    const size_t nblocks = fn.blocks.size();
    if (nblocks == 0) return;

    std::unordered_map<std::string, size_t> block_idx;
    for (size_t i = 0; i < nblocks; ++i) block_idx[fn.blocks[i].label] = i;

    std::vector<std::unordered_set<std::string>> live_in(nblocks), live_out(nblocks);
    std::vector<std::unordered_set<std::string>> phi_defs(nblocks), body_defs(nblocks), body_uses(nblocks);

    for (size_t b = 0; b < nblocks; ++b) {
        const auto& bb = fn.blocks[b];
        for (const auto& ins : bb.instrs) {
            if (ins.op == OpCode::Phi) {
                if (!ins.result.empty() && is_arc_var(fn, mod, ins.result)) {
                    phi_defs[b].insert(ins.result);
                }
            } else {
                for (const auto& u : instr_arc_uses(ins, fn, mod)) {
                    if (!body_defs[b].count(u) && !phi_defs[b].count(u)) {
                        body_uses[b].insert(u);
                    }
                }
                if (!ins.result.empty() && is_arc_var(fn, mod, ins.result)) {
                    body_defs[b].insert(ins.result);
                }
            }
        }
    }

    // Backward liveness fixed point
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t b = nblocks; b-- > 0;) {
            std::unordered_set<std::string> out;
            const auto& term = fn.blocks[b].instrs.back();
            for (const auto& edge : outgoing_edges(term)) {
                auto sit = block_idx.find(edge.target_block);
                if (sit == block_idx.end()) continue;
                size_t s = sit->second;
                for (const auto& v : live_in[s]) out.insert(v);
                for (const auto& ins : fn.blocks[s].instrs) {
                    if (ins.op != OpCode::Phi) break;
                    for (const auto& pi : ins.phi_incomings) {
                        if (pi.block == fn.blocks[b].label && is_arc_var(fn, mod, pi.value)) {
                            out.insert(pi.value);
                        }
                    }
                }
            }

            std::unordered_set<std::string> in = body_uses[b];
            for (const auto& v : out) {
                if (!body_defs[b].count(v) && !phi_defs[b].count(v)) {
                    in.insert(v);
                }
            }

            if (out != live_out[b] || in != live_in[b]) {
                live_out[b] = std::move(out);
                live_in[b] = std::move(in);
                changed = true;
            }
        }
    }

    // Collect function-scoped alloc slots that hold ARC-managed values
    std::vector<std::pair<std::string, TypePtr>> arc_alloc_slots;
    for (const auto& bb : fn.blocks) {
        for (const auto& ins : bb.instrs) {
            if (ins.op == OpCode::Alloc && ins.type && ins.type->kind == TypeKind::Ptr &&
                type_needs_arc(ins.type->inner, mod)) {
                arc_alloc_slots.push_back({ins.result, ins.type->inner});
            }
        }
    }

    // Insert retain/release instructions per block and per outgoing edge
    for (size_t b = 0; b < nblocks; ++b) {
        auto& bb = fn.blocks[b];
        auto& term = bb.instrs.back();

        auto term_uses = instr_arc_uses(term, fn, mod);
        if (term.op != OpCode::Ret) {
            auto edges = outgoing_edges(term);
            term.edge_arc_ops.assign(edges.size(), {});

            std::unordered_set<std::string> pre_term_live = live_out[b];
            for (const auto& u : term_uses) pre_term_live.insert(u);

            std::vector<std::string> sorted_candidates(pre_term_live.begin(), pre_term_live.end());
            std::sort(sorted_candidates.begin(), sorted_candidates.end());

            for (size_t e = 0; e < edges.size(); ++e) {
                size_t s = block_idx[edges[e].target_block];
                for (const auto& v : sorted_candidates) {
                    int phi_count = 0;
                    for (const auto& sins : fn.blocks[s].instrs) {
                        if (sins.op != OpCode::Phi) break;
                        for (const auto& pi : sins.phi_incomings) {
                            if (pi.block == bb.label && pi.value == v) phi_count++;
                        }
                    }
                    int live_s = live_in[s].count(v) ? 1 : 0;
                    int total_uses = phi_count + live_s;
                    if (total_uses == 0) {
                        term.edge_arc_ops[e].push_back({false, v, var_type(fn, v)});
                        stats.edge_releases_inserted++;
                    } else if (total_uses > 1) {
                        for (int k = 1; k < total_uses; ++k) {
                            term.edge_arc_ops[e].push_back({true, v, var_type(fn, v)});
                            stats.edge_retains_inserted++;
                        }
                    }
                }
            }
        }

        // Backward scan through instructions in bb
        std::unordered_set<std::string> live = live_out[b];
        std::vector<Instr> new_instrs;

        // Handle terminator first
        Instr term_copy = term;
        if (term_copy.op == OpCode::Ret) {
            // Release all live ARC variables except the returned value itself (ret consumes its +1),
            // and release all ARC alloc slots before returning.
            std::vector<std::string> extra_releases;
            for (const auto& v : live) {
                if (v != term_copy.lhs) extra_releases.push_back(v);
            }
            std::sort(extra_releases.begin(), extra_releases.end());
            new_instrs.push_back(term_copy);
            for (const auto& slot_info : arc_alloc_slots) {
                Instr rel;
                rel.op = OpCode::ArcRelease;
                rel.lhs = slot_info.first;
                rel.type = Type::make_wrapped(TypeKind::Ptr, slot_info.second);
                new_instrs.push_back(rel);
                stats.releases_inserted++;
            }
            for (const auto& v : extra_releases) {
                Instr rel;
                rel.op = OpCode::ArcRelease;
                rel.lhs = v;
                rel.type = var_type(fn, v);
                new_instrs.push_back(rel);
                stats.releases_inserted++;
            }
            if (!term_copy.lhs.empty() && is_arc_var(fn, mod, term_copy.lhs)) {
                live.insert(term_copy.lhs);
            }
        } else {
            new_instrs.push_back(term_copy);
            for (const auto& u : term_uses) live.insert(u);
        }

        // Walk non-phi instructions backward
        size_t first_non_phi = 0;
        while (first_non_phi < bb.instrs.size() && bb.instrs[first_non_phi].op == OpCode::Phi) {
            first_non_phi++;
        }

        for (size_t idx = bb.instrs.size() - 1; idx-- > first_non_phi;) {
            const Instr& ins = bb.instrs[idx];
            auto uses = instr_arc_uses(ins, fn, mod);

            // Dead operands used for the last time here get released AFTER ins
            // Note: we push in reverse order because new_instrs will be reversed!
            for (auto it = uses.rbegin(); it != uses.rend(); ++it) {
                if (!live.count(*it)) {
                    Instr rel;
                    rel.op = OpCode::ArcRelease;
                    rel.lhs = *it;
                    rel.type = var_type(fn, *it);
                    new_instrs.push_back(rel);
                    stats.releases_inserted++;
                }
            }

            // If ins produces an ARC-managed value:
            if (!ins.result.empty() && is_arc_var(fn, mod, ins.result)) {
                if (!live.count(ins.result)) {
                    // Result is completely unused!
                    // If ins is a borrowing read (load/field_get/etc.) we don't even need retain+release,
                    // whereas owning producers (call/new/closure/make_box/const str/struct_init/union_init)
                    // return +1 and must be released immediately!
                    if (!result_needs_borrow_retain(ins.op)) {
                        Instr rel;
                        rel.op = OpCode::ArcRelease;
                        rel.lhs = ins.result;
                        rel.type = var_type(fn, ins.result);
                        new_instrs.push_back(rel);
                        stats.releases_inserted++;
                    }
                } else {
                    // Result IS live; if borrowing read, retain BEFORE releasing dead operands!
                    if (result_needs_borrow_retain(ins.op)) {
                        Instr ret_op;
                        ret_op.op = OpCode::ArcRetain;
                        ret_op.lhs = ins.result;
                        ret_op.type = var_type(fn, ins.result);
                        new_instrs.push_back(ret_op);
                        stats.retains_inserted++;
                    }
                }
                live.erase(ins.result);
            }

            new_instrs.push_back(ins);
            for (const auto& u : uses) live.insert(u);
        }

        // Handle dead Phi results right after Phi instructions
        for (size_t p = first_non_phi; p-- > 0;) {
            const Instr& pins = bb.instrs[p];
            if (!pins.result.empty() && is_arc_var(fn, mod, pins.result)) {
                if (!live.count(pins.result)) {
                    Instr rel;
                    rel.op = OpCode::ArcRelease;
                    rel.lhs = pins.result;
                    rel.type = var_type(fn, pins.result);
                    new_instrs.push_back(rel);
                    stats.releases_inserted++;
                }
                live.erase(pins.result);
            }
        }
        for (size_t p = first_non_phi; p-- > 0;) {
            new_instrs.push_back(bb.instrs[p]);
        }

        // At entry block, retain any borrowed ARC-typed parameters that are live
        if (b == 0) {
            for (auto it = fn.params.rbegin(); it != fn.params.rend(); ++it) {
                if (type_needs_arc(it->type, mod) && live.count(it->name)) {
                    Instr ret_op;
                    ret_op.op = OpCode::ArcRetain;
                    ret_op.lhs = it->name;
                    ret_op.type = it->type;
                    new_instrs.push_back(ret_op);
                    stats.retains_inserted++;
                }
            }
        }

        std::reverse(new_instrs.begin(), new_instrs.end());
        bb.instrs = std::move(new_instrs);
    }

    if (!optimize_arc) return;

    // ARC Peephole Optimization Pass:
    // 1. Eliminate adjacent ArcRetain(x) + ArcRelease(x)
    for (auto& bb : fn.blocks) {
        bool local_changed = true;
        while (local_changed) {
            local_changed = false;
            for (size_t i = 0; i + 1 < bb.instrs.size(); ++i) {
                if (bb.instrs[i].op == OpCode::ArcRetain &&
                    bb.instrs[i + 1].op == OpCode::ArcRelease &&
                    bb.instrs[i].lhs == bb.instrs[i + 1].lhs) {
                    bb.instrs.erase(bb.instrs.begin() + (long)i, bb.instrs.begin() + (long)i + 2);
                    stats.ops_elided += 2;
                    local_changed = true;
                    break;
                }
            }
        }
    }

    // 2. Pure-function parameter borrow elision:
    // If a function contains NO mutating/calling ops (Call, VCall, CallClosure, FieldSet, BoxSet, Store),
    // and only 1 block (or all paths release %param cleanly without escaping it),
    // then retaining %param at entry and releasing %param later is redundant if %param never escapes!
    bool has_mutating_or_call = false;
    for (const auto& bb : fn.blocks) {
        for (const auto& ins : bb.instrs) {
            if (ins.op == OpCode::Call || ins.op == OpCode::VCall ||
                ins.op == OpCode::CallClosure || ins.op == OpCode::FieldSet ||
                ins.op == OpCode::BoxSet || ins.op == OpCode::Store) {
                has_mutating_or_call = true;
                break;
            }
        }
        if (has_mutating_or_call) break;
    }

    if (!has_mutating_or_call && fn.blocks.size() == 1) {
        auto& instrs = fn.blocks[0].instrs;
        for (const auto& p : fn.params) {
            if (!type_needs_arc(p.type, mod)) continue;
            // Count retains and releases on p.name in single block; if 1 retain and 1 release and not returned
            const auto& term = instrs.back();
            if (term.op == OpCode::Ret && term.lhs == p.name) continue;
            int ret_idx = -1, rel_idx = -1;
            int ret_cnt = 0, rel_cnt = 0;
            bool escaped = false;
            for (size_t i = 0; i < instrs.size(); ++i) {
                const auto& ins = instrs[i];
                if (ins.op == OpCode::ArcRetain && ins.lhs == p.name) { ret_idx = (int)i; ret_cnt++; }
                else if (ins.op == OpCode::ArcRelease && ins.lhs == p.name) { rel_idx = (int)i; rel_cnt++; }
                else if (ins.op == OpCode::StructInit || ins.op == OpCode::StructSet ||
                         ins.op == OpCode::UnionInit || ins.op == OpCode::NewObj ||
                         ins.op == OpCode::MakeBox || ins.op == OpCode::Closure) {
                    if (ins.lhs == p.name || ins.rhs == p.name) escaped = true;
                    for (const auto& a : ins.args) if (a == p.name) escaped = true;
                    for (const auto& fa : ins.field_inits) if (fa.value == p.name) escaped = true;
                }
            }
            if (!escaped && ret_cnt == 1 && rel_cnt == 1 && ret_idx >= 0 && rel_idx > ret_idx) {
                instrs.erase(instrs.begin() + rel_idx);
                instrs.erase(instrs.begin() + ret_idx);
                stats.ops_elided += 2;
            }
        }
    }
}

} // namespace

ArcStats run_arc_insertion(Module& mod, bool optimize_arc) {
    ArcStats stats;
    for (auto& fn : mod.functions) {
        process_function(fn, mod, stats, optimize_arc);
    }
    return stats;
}

} // namespace arcir
