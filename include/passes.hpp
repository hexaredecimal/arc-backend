#pragma once

#include "ir.hpp"
#include <string>

namespace arcir {

struct OptStats {
    int constants_folded = 0;
    int copies_propagated = 0;
    int phis_simplified = 0;
    int dead_instrs_removed = 0;
    int blocks_pruned = 0;
};

OptStats run_ssa_optimizations(Module& mod);
std::string dump_module(const Module& mod);

} // namespace arcir
