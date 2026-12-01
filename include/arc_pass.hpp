#pragma once

#include "ir.hpp"

namespace arcir {

struct ArcStats {
    int retains_inserted = 0;
    int releases_inserted = 0;
    int edge_retains_inserted = 0;
    int edge_releases_inserted = 0;
    int ops_elided = 0;
};

ArcStats run_arc_insertion(Module& mod, bool optimize_arc = true);

} // namespace arcir
