#include "arc_pass.hpp"
#include "codegen_c.hpp"
#include "lexer_parser.hpp"
#include "passes.hpp"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

static std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("Could not open input file: " + path);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void write_file(const std::string& path, const std::string& content) {
    std::ofstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("Could not open output file: " + path);
    f << content;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: arcir <input.arcir> [-o output.c] [--no-opt] [--no-arc-opt] [--dump-ir] [--dump-arc] [--json-diag]\n";
        return 1;
    }

    std::string input_path;
    std::string output_path;
    bool enable_opt = true;
    bool enable_arc_opt = true;
    bool dump_ir = false;
    bool dump_arc = false;
    bool json_diag = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-o" && i + 1 < argc) {
            output_path = argv[++i];
        } else if (arg == "--no-opt") {
            enable_opt = false;
        } else if (arg == "--no-arc-opt") {
            enable_arc_opt = false;
        } else if (arg == "--dump-ir") {
            dump_ir = true;
        } else if (arg == "--dump-arc") {
            dump_arc = true;
        } else if (arg == "--json-diag") {
            json_diag = true;
        } else if (arg == "-h" || arg == "--help") {
            std::cout << "ArcIR SSA-to-C Compiler Backend\n"
                      << "Usage: arcir <input.arcir> [-o output.c] [--no-opt] [--no-arc-opt] [--dump-ir] [--dump-arc] [--json-diag]\n";
            return 0;
        } else if (arg[0] != '-') {
            input_path = arg;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        }
    }

    if (input_path.empty()) {
        std::cerr << "Error: no input file specified\n";
        return 1;
    }

    try {
        std::string source = read_file(input_path);
        arcir::Module mod = arcir::parse_module(source);

        arcir::OptStats opt_stats;
        if (enable_opt) {
            opt_stats = arcir::run_ssa_optimizations(mod);
        }
        std::string opt_ir_text = dump_ir ? arcir::dump_module(mod) : "";

        arcir::ArcStats arc_stats = arcir::run_arc_insertion(mod, enable_arc_opt);
        std::string arc_ir_text = dump_arc ? arcir::dump_module(mod) : "";

        std::string c_code = arcir::generate_c(mod, &opt_stats, &arc_stats);

        if (!output_path.empty()) {
            write_file(output_path, c_code);
        } else if (!dump_ir && !dump_arc && !json_diag) {
            std::cout << c_code;
        }

        if (dump_ir) {
            std::cout << "=== OPTIMIZED SSA IR ===\n" << opt_ir_text;
        }
        if (dump_arc) {
            std::cout << "=== ARC-LOWERED SSA IR ===\n" << arc_ir_text;
        }
        if (json_diag) {
            std::cout << "{"
                      << "\"constantsFolded\":" << opt_stats.constants_folded << ","
                      << "\"copiesPropagated\":" << opt_stats.copies_propagated << ","
                      << "\"phisSimplified\":" << opt_stats.phis_simplified << ","
                      << "\"deadInstrsRemoved\":" << opt_stats.dead_instrs_removed << ","
                      << "\"blocksPruned\":" << opt_stats.blocks_pruned << ","
                      << "\"retainsInserted\":" << (arc_stats.retains_inserted + arc_stats.edge_retains_inserted) << ","
                      << "\"releasesInserted\":" << (arc_stats.releases_inserted + arc_stats.edge_releases_inserted) << ","
                      << "\"arcOpsElided\":" << arc_stats.ops_elided
                      << "}\n";
        }
    } catch (const arcir::ParseError& e) {
        std::cerr << "Parse error at " << e.what() << "\n";
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
