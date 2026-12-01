#pragma once

#include "arc_pass.hpp"
#include "ir.hpp"
#include "passes.hpp"
#include <string>

namespace arcir {

std::string generate_c(const Module& mod, const OptStats* opt_stats = nullptr, const ArcStats* arc_stats = nullptr);

} // namespace arcir
