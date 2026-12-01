#pragma once

#include "ir.hpp"
#include <stdexcept>
#include <string>

namespace arcir {

struct ParseError : public std::runtime_error {
    int line;
    int col;
    ParseError(const std::string& msg, int l, int c)
        : std::runtime_error("line " + std::to_string(l) + ":" + std::to_string(c) + ": " + msg),
          line(l),
          col(c) {}
};

Module parse_module(const std::string& source);

} // namespace arcir
