#include "lexer_parser.hpp"
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <unordered_set>

namespace arcir {

namespace {

enum class TokKind {
    Eof,
    Ident,
    Local,   // %name
    Global,  // @name
    IntLit,
    FloatLit,
    StrLit,
    LBrace,
    RBrace,
    LParen,
    RParen,
    LBracket,
    RBracket,
    Colon,
    DoubleColon,
    Comma,
    Semi,
    Eq,
    Arrow,
    FatArrow,
    Dot,
};

struct Token {
    TokKind kind = TokKind::Eof;
    std::string text;
    int line = 1;
    int col = 1;
};

class Lexer {
public:
    explicit Lexer(const std::string& src) : src_(src) {}

    std::vector<Token> tokenize() {
        std::vector<Token> out;
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                advance();
                continue;
            }
            if (c == '#' || (c == '/' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '/')) {
                while (pos_ < src_.size() && src_[pos_] != '\n') advance();
                continue;
            }
            if (c == '/' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '*') {
                int sl = line_, sc = col_;
                advance(); advance();
                while (pos_ + 1 < src_.size() && !(src_[pos_] == '*' && src_[pos_ + 1] == '/')) {
                    advance();
                }
                if (pos_ + 1 >= src_.size()) {
                    throw ParseError("Unterminated block comment", sl, sc);
                }
                advance(); advance();
                continue;
            }

            int tl = line_, tc = col_;
            if (c == '{') { out.push_back({TokKind::LBrace, "{", tl, tc}); advance(); continue; }
            if (c == '}') { out.push_back({TokKind::RBrace, "}", tl, tc}); advance(); continue; }
            if (c == '(') { out.push_back({TokKind::LParen, "(", tl, tc}); advance(); continue; }
            if (c == ')') { out.push_back({TokKind::RParen, ")", tl, tc}); advance(); continue; }
            if (c == '[') { out.push_back({TokKind::LBracket, "[", tl, tc}); advance(); continue; }
            if (c == ']') { out.push_back({TokKind::RBracket, "]", tl, tc}); advance(); continue; }
            if (c == ',') { out.push_back({TokKind::Comma, ",", tl, tc}); advance(); continue; }
            if (c == ';') { out.push_back({TokKind::Semi, ";", tl, tc}); advance(); continue; }
            if (c == '.') { out.push_back({TokKind::Dot, ".", tl, tc}); advance(); continue; }
            if (c == ':') {
                advance();
                if (pos_ < src_.size() && src_[pos_] == ':') {
                    advance();
                    out.push_back({TokKind::DoubleColon, "::", tl, tc});
                } else {
                    out.push_back({TokKind::Colon, ":", tl, tc});
                }
                continue;
            }
            if (c == '=') {
                advance();
                if (pos_ < src_.size() && src_[pos_] == '>') {
                    advance();
                    out.push_back({TokKind::FatArrow, "=>", tl, tc});
                } else {
                    out.push_back({TokKind::Eq, "=", tl, tc});
                }
                continue;
            }
            if (c == '-' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '>') {
                advance(); advance();
                out.push_back({TokKind::Arrow, "->", tl, tc});
                continue;
            }

            if (c == '"') {
                out.push_back(lex_string());
                continue;
            }
            if (c == '%' || c == '@') {
                char prefix = c;
                advance();
                std::string name;
                while (pos_ < src_.size() && is_ident_char(src_[pos_])) {
                    name.push_back(src_[pos_]);
                    advance();
                }
                if (name.empty()) {
                    throw ParseError(std::string("Expected identifier after '") + prefix + "'", tl, tc);
                }
                out.push_back({prefix == '%' ? TokKind::Local : TokKind::Global,
                               std::string(1, prefix) + name, tl, tc});
                continue;
            }
            if (std::isdigit((unsigned char)c) ||
                (c == '-' && pos_ + 1 < src_.size() && std::isdigit((unsigned char)src_[pos_ + 1]))) {
                out.push_back(lex_number());
                continue;
            }
            if (is_ident_start(c)) {
                std::string ident;
                while (pos_ < src_.size() && is_ident_char(src_[pos_])) {
                    ident.push_back(src_[pos_]);
                    advance();
                }
                out.push_back({TokKind::Ident, ident, tl, tc});
                continue;
            }

            throw ParseError(std::string("Unexpected character '") + c + "'", tl, tc);
        }
        out.push_back({TokKind::Eof, "", line_, col_});
        return out;
    }

private:
    const std::string& src_;
    size_t pos_ = 0;
    int line_ = 1;
    int col_ = 1;

    static bool is_ident_start(char c) {
        return std::isalpha((unsigned char)c) || c == '_';
    }
    static bool is_ident_char(char c) {
        return std::isalnum((unsigned char)c) || c == '_';
    }
    void advance() {
        if (pos_ < src_.size()) {
            if (src_[pos_] == '\n') { line_++; col_ = 1; }
            else { col_++; }
            pos_++;
        }
    }

    Token lex_string() {
        int tl = line_, tc = col_;
        advance(); // skip opening "
        std::string val;
        while (pos_ < src_.size() && src_[pos_] != '"') {
            char c = src_[pos_];
            if (c == '\n') throw ParseError("Unterminated string literal", tl, tc);
            if (c == '\\') {
                advance();
                if (pos_ >= src_.size()) throw ParseError("Unterminated escape", tl, tc);
                char e = src_[pos_];
                switch (e) {
                    case 'n': val.push_back('\n'); break;
                    case 't': val.push_back('\t'); break;
                    case 'r': val.push_back('\r'); break;
                    case '\\': val.push_back('\\'); break;
                    case '"': val.push_back('"'); break;
                    case '0': val.push_back('\0'); break;
                    default: val.push_back(e); break;
                }
                advance();
            } else {
                val.push_back(c);
                advance();
            }
        }
        if (pos_ >= src_.size()) throw ParseError("Unterminated string literal", tl, tc);
        advance(); // skip closing "
        return {TokKind::StrLit, val, tl, tc};
    }

    Token lex_number() {
        int tl = line_, tc = col_;
        std::string s;
        if (src_[pos_] == '-') {
            s.push_back('-');
            advance();
        }
        bool is_float = false;
        while (pos_ < src_.size() && (std::isdigit((unsigned char)src_[pos_]) || src_[pos_] == '.')) {
            if (src_[pos_] == '.') {
                if (is_float) break;
                is_float = true;
            }
            s.push_back(src_[pos_]);
            advance();
        }
        return {is_float ? TokKind::FloatLit : TokKind::IntLit, s, tl, tc};
    }
};

class Parser {
public:
    explicit Parser(std::vector<Token> toks) : toks_(std::move(toks)) {}

    Module parse() {
        Module mod;
        while (!at(TokKind::Eof)) {
            if (peek().kind != TokKind::Ident) {
                throw error_here("Expected top-level declaration (struct, union, class, extern, fn)");
            }
            const std::string& kw = peek().text;
            if (kw == "struct") {
                mod.structs.push_back(parse_struct());
            } else if (kw == "union") {
                mod.unions.push_back(parse_union());
            } else if (kw == "class") {
                mod.classes.push_back(parse_class());
            } else if (kw == "extern") {
                mod.externs.push_back(parse_extern());
            } else if (kw == "fn") {
                mod.functions.push_back(parse_function());
            } else {
                throw error_here("Unknown top-level keyword '" + kw + "'");
            }
        }
        resolve_and_validate(mod);
        return mod;
    }

private:
    std::vector<Token> toks_;
    size_t idx_ = 0;

    const Token& peek(size_t offset = 0) const {
        if (idx_ + offset >= toks_.size()) return toks_.back();
        return toks_[idx_ + offset];
    }
    const Token& advance() {
        const Token& t = peek();
        if (idx_ + 1 < toks_.size()) idx_++;
        return t;
    }
    bool at(TokKind k) const { return peek().kind == k; }
    bool at_ident(const std::string& s) const {
        return peek().kind == TokKind::Ident && peek().text == s;
    }
    bool match(TokKind k) {
        if (at(k)) { advance(); return true; }
        return false;
    }
    const Token& expect(TokKind k, const std::string& what) {
        if (!at(k)) throw error_here("Expected " + what + ", got '" + peek().text + "'");
        return advance();
    }
    const Token& expect_ident(const std::string& what) {
        if (!at(TokKind::Ident)) throw error_here("Expected " + what + ", got '" + peek().text + "'");
        return advance();
    }
    void expect_kw(const std::string& kw) {
        if (!at_ident(kw)) throw error_here("Expected '" + kw + "', got '" + peek().text + "'");
        advance();
    }
    ParseError error_here(const std::string& msg) const {
        return ParseError(msg, peek().line, peek().col);
    }

    bool looks_like_type_start() const {
        if (peek().kind != TokKind::Ident) return false;
        const std::string& t = peek().text;
        return t == "void" || t == "bool" || t == "i32" || t == "i64" || t == "f64" ||
               t == "str" || t == "struct" || t == "union" || t == "ref" ||
               t == "box" || t == "ptr" || t == "fn";
    }

    TypePtr parse_type() {
        const Token& t = expect_ident("type");
        if (t.text == "void") return Type::make_prim(TypeKind::Void);
        if (t.text == "bool") return Type::make_prim(TypeKind::Bool);
        if (t.text == "i32") return Type::make_prim(TypeKind::I32);
        if (t.text == "i64") return Type::make_prim(TypeKind::I64);
        if (t.text == "f64") return Type::make_prim(TypeKind::F64);
        if (t.text == "str") return Type::make_prim(TypeKind::Str);
        if (t.text == "struct") {
            return Type::make_named(TypeKind::Struct, expect_ident("struct name").text);
        }
        if (t.text == "union") {
            return Type::make_named(TypeKind::Union, expect_ident("union name").text);
        }
        if (t.text == "ref") {
            return Type::make_named(TypeKind::Ref, expect_ident("class name").text);
        }
        if (t.text == "box") {
            return Type::make_wrapped(TypeKind::Box, parse_type());
        }
        if (t.text == "ptr") {
            return Type::make_wrapped(TypeKind::Ptr, parse_type());
        }
        if (t.text == "fn") {
            expect(TokKind::LParen, "'(' in fn type");
            std::vector<TypePtr> params;
            while (!at(TokKind::RParen)) {
                params.push_back(parse_type());
                if (!match(TokKind::Comma)) break;
            }
            expect(TokKind::RParen, "')' in fn type");
            TypePtr ret = Type::make_prim(TypeKind::Void);
            if (match(TokKind::Arrow)) ret = parse_type();
            return Type::make_fn(std::move(params), std::move(ret));
        }
        // Bare user type name (resolved later against structs/unions)
        return Type::make_named(TypeKind::Struct, t.text);
    }

    StructDecl parse_struct() {
        expect_kw("struct");
        StructDecl s;
        s.name = expect_ident("struct name").text;
        expect(TokKind::LBrace, "'{'");
        while (!at(TokKind::RBrace)) {
            FieldDecl f;
            f.name = expect_ident("field name").text;
            expect(TokKind::Colon, "':'");
            f.type = parse_type();
            s.fields.push_back(std::move(f));
            match(TokKind::Comma);
            match(TokKind::Semi);
        }
        expect(TokKind::RBrace, "'}'");
        return s;
    }

    UnionDecl parse_union() {
        expect_kw("union");
        UnionDecl u;
        u.name = expect_ident("union name").text;
        expect(TokKind::LBrace, "'{'");
        while (!at(TokKind::RBrace)) {
            UnionVariant v;
            v.name = expect_ident("variant name").text;
            if (match(TokKind::LParen)) {
                v.payload = parse_type();
                expect(TokKind::RParen, "')'");
            }
            u.variants.push_back(std::move(v));
            match(TokKind::Comma);
            match(TokKind::Semi);
        }
        expect(TokKind::RBrace, "'}'");
        return u;
    }

    ClassDecl parse_class() {
        expect_kw("class");
        ClassDecl c;
        c.name = expect_ident("class name").text;
        if (match(TokKind::Colon)) {
            c.base_name = expect_ident("base class name").text;
        }
        expect(TokKind::LBrace, "'{'");
        while (!at(TokKind::RBrace)) {
            if (at_ident("virtual") || at_ident("override")) {
                MethodDecl m;
                m.is_override = at_ident("override");
                advance();
                m.name = expect_ident("method name").text;
                expect(TokKind::LParen, "'('");
                bool first = true;
                while (!at(TokKind::RParen)) {
                    if (first && at_ident("self")) {
                        advance();
                        first = false;
                        if (match(TokKind::Colon)) {
                            parse_type(); // optional self type annotation
                        }
                        if (!match(TokKind::Comma)) break;
                        continue;
                    }
                    first = false;
                    // Support optional param name: `x: i64` or just `i64`
                    if (peek(0).kind == TokKind::Ident && peek(1).kind == TokKind::Colon) {
                        advance();
                        advance();
                    }
                    m.param_types.push_back(parse_type());
                    if (!match(TokKind::Comma)) break;
                }
                expect(TokKind::RParen, "')'");
                m.return_type = Type::make_prim(TypeKind::Void);
                if (match(TokKind::Arrow)) {
                    m.return_type = parse_type();
                }
                if (match(TokKind::Eq)) {
                    std::string fn_ref = expect(TokKind::Global, "@impl_fn").text;
                    m.impl_fn = fn_ref.substr(1);
                } else {
                    m.impl_fn = c.name + "_" + m.name;
                }
                c.methods.push_back(std::move(m));
            } else {
                FieldDecl f;
                f.name = expect_ident("field name").text;
                expect(TokKind::Colon, "':'");
                f.type = parse_type();
                c.fields.push_back(std::move(f));
            }
            match(TokKind::Comma);
            match(TokKind::Semi);
        }
        expect(TokKind::RBrace, "'}'");
        return c;
    }

    ExternFnDecl parse_extern() {
        expect_kw("extern");
        expect_kw("fn");
        ExternFnDecl e;
        if (at(TokKind::Global)) {
            e.name = advance().text.substr(1);
        } else {
            e.name = expect_ident("extern function name").text;
        }
        expect(TokKind::LParen, "'('");
        while (!at(TokKind::RParen)) {
            if (peek(0).kind == TokKind::Ident && peek(1).kind == TokKind::Colon) {
                advance(); advance();
            }
            e.param_types.push_back(parse_type());
            if (!match(TokKind::Comma)) break;
        }
        expect(TokKind::RParen, "')'");
        e.return_type = Type::make_prim(TypeKind::Void);
        if (match(TokKind::Arrow)) e.return_type = parse_type();
        match(TokKind::Semi);
        return e;
    }

    Function parse_function() {
        expect_kw("fn");
        Function fn;
        if (at(TokKind::Global)) {
            fn.name = advance().text.substr(1);
        } else {
            fn.name = expect_ident("function name").text;
        }
        expect(TokKind::LParen, "'('");
        while (!at(TokKind::RParen)) {
            Param p;
            if (at(TokKind::Local)) {
                p.name = advance().text;
            } else {
                p.name = "%" + expect_ident("parameter name").text;
            }
            expect(TokKind::Colon, "':'");
            p.type = parse_type();
            fn.value_types[p.name] = p.type;
            fn.params.push_back(std::move(p));
            if (!match(TokKind::Comma)) break;
        }
        expect(TokKind::RParen, "')'");
        fn.return_type = Type::make_prim(TypeKind::Void);
        if (match(TokKind::Arrow)) {
            fn.return_type = parse_type();
        }
        expect(TokKind::LBrace, "'{'");
        while (!at(TokKind::RBrace)) {
            BasicBlock bb;
            std::string lbl = expect(TokKind::Global, "@block_label").text;
            bb.label = lbl.substr(1);
            expect(TokKind::Colon, "':' after block label");
            while (!at(TokKind::RBrace) && !at(TokKind::Global)) {
                bb.instrs.push_back(parse_instr());
            }
            if (bb.instrs.empty() || !is_terminator(bb.instrs.back().op)) {
                throw ParseError("Basic block @" + bb.label + " in @" + fn.name + " must end with a terminator",
                                 peek().line, peek().col);
            }
            fn.blocks.push_back(std::move(bb));
        }
        expect(TokKind::RBrace, "'}'");
        if (fn.blocks.empty()) {
            throw error_here("Function @" + fn.name + " has no basic blocks");
        }
        return fn;
    }

    std::string parse_local() {
        return expect(TokKind::Local, "%local variable").text;
    }
    std::string parse_block_ref() {
        return expect(TokKind::Global, "@block label").text.substr(1);
    }
    std::string parse_fn_ref() {
        if (at(TokKind::Global)) return advance().text.substr(1);
        return expect_ident("function name").text;
    }

    Instr parse_instr() {
        Instr ins;
        ins.line = peek().line;

        if (at(TokKind::Local)) {
            ins.result = advance().text;
            expect(TokKind::Eq, "'='");
        }

        const Token& op_tok = expect_ident("instruction opcode");
        const std::string& op = op_tok.text;

        if (!ins.result.empty()) {
            if (op == "phi") {
                ins.op = OpCode::Phi;
                ins.type = parse_type();
                expect(TokKind::LBracket, "'['");
                while (!at(TokKind::RBracket)) {
                    PhiIncoming pi;
                    pi.block = parse_block_ref();
                    expect(TokKind::Colon, "':'");
                    pi.value = parse_local();
                    ins.phi_incomings.push_back(std::move(pi));
                    if (!match(TokKind::Comma)) break;
                }
                expect(TokKind::RBracket, "']'");
            } else if (op == "copy") {
                ins.op = OpCode::Copy;
                ins.lhs = parse_local();
            } else if (op == "const") {
                if (at_ident("null")) {
                    advance();
                    ins.op = OpCode::ConstNull;
                    ins.type = parse_type();
                } else {
                    ins.type = parse_type();
                    if (ins.type->kind == TypeKind::I32) {
                        ins.op = OpCode::ConstI32;
                        ins.int_val = std::stoll(expect(TokKind::IntLit, "integer literal").text);
                    } else if (ins.type->kind == TypeKind::I64) {
                        ins.op = OpCode::ConstI64;
                        ins.int_val = std::stoll(expect(TokKind::IntLit, "integer literal").text);
                    } else if (ins.type->kind == TypeKind::F64) {
                        ins.op = OpCode::ConstF64;
                        if (at(TokKind::FloatLit) || at(TokKind::IntLit)) {
                            ins.float_val = std::stod(advance().text);
                        } else {
                            throw error_here("Expected float literal");
                        }
                    } else if (ins.type->kind == TypeKind::Bool) {
                        ins.op = OpCode::ConstBool;
                        if (at_ident("true")) { advance(); ins.bool_val = true; }
                        else if (at_ident("false")) { advance(); ins.bool_val = false; }
                        else throw error_here("Expected 'true' or 'false'");
                    } else if (ins.type->kind == TypeKind::Str) {
                        ins.op = OpCode::ConstStr;
                        ins.str_val = expect(TokKind::StrLit, "string literal").text;
                    } else {
                        throw error_here("Unsupported const type");
                    }
                }
            } else if (op == "add" || op == "sub" || op == "mul" || op == "div" || op == "mod") {
                if (op == "add") ins.op = OpCode::Add;
                else if (op == "sub") ins.op = OpCode::Sub;
                else if (op == "mul") ins.op = OpCode::Mul;
                else if (op == "div") ins.op = OpCode::Div;
                else ins.op = OpCode::Mod;
                if (looks_like_type_start()) ins.type = parse_type();
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.rhs = parse_local();
            } else if (op == "eq" || op == "ne" || op == "lt" || op == "le" || op == "gt" || op == "ge") {
                if (op == "eq") ins.op = OpCode::Eq;
                else if (op == "ne") ins.op = OpCode::Ne;
                else if (op == "lt") ins.op = OpCode::Lt;
                else if (op == "le") ins.op = OpCode::Le;
                else if (op == "gt") ins.op = OpCode::Gt;
                else ins.op = OpCode::Ge;
                if (looks_like_type_start()) parse_type(); // optional operand type annotation
                ins.type = Type::make_prim(TypeKind::Bool);
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.rhs = parse_local();
            } else if (op == "and" || op == "or") {
                ins.op = (op == "and") ? OpCode::And : OpCode::Or;
                ins.type = Type::make_prim(TypeKind::Bool);
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.rhs = parse_local();
            } else if (op == "neg") {
                ins.op = OpCode::Neg;
                if (looks_like_type_start()) ins.type = parse_type();
                ins.lhs = parse_local();
            } else if (op == "not") {
                ins.op = OpCode::Not;
                ins.type = Type::make_prim(TypeKind::Bool);
                ins.lhs = parse_local();
            } else if (op == "struct_init") {
                ins.op = OpCode::StructInit;
                if (at_ident("struct")) advance();
                std::string sname = expect_ident("struct name").text;
                ins.target_name = sname;
                ins.type = Type::make_named(TypeKind::Struct, sname);
                expect(TokKind::LBrace, "'{'");
                while (!at(TokKind::RBrace)) {
                    FieldInitArg fa;
                    fa.field = expect_ident("field name").text;
                    expect(TokKind::Colon, "':'");
                    fa.value = parse_local();
                    ins.field_inits.push_back(std::move(fa));
                    if (!match(TokKind::Comma)) break;
                }
                expect(TokKind::RBrace, "'}'");
            } else if (op == "struct_get") {
                ins.op = OpCode::StructGet;
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.target_name = expect_ident("field name").text;
            } else if (op == "struct_set") {
                ins.op = OpCode::StructSet;
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.target_name = expect_ident("field name").text;
                expect(TokKind::Comma, "','");
                ins.rhs = parse_local();
            } else if (op == "union_init") {
                ins.op = OpCode::UnionInit;
                if (at_ident("union")) advance();
                std::string uname = expect_ident("union name").text;
                expect(TokKind::DoubleColon, "'::'");
                std::string vname = expect_ident("variant name").text;
                ins.type = Type::make_named(TypeKind::Union, uname);
                ins.target_name = vname;
                if (match(TokKind::LParen)) {
                    ins.lhs = parse_local();
                    expect(TokKind::RParen, "')'");
                }
            } else if (op == "union_is") {
                ins.op = OpCode::UnionIs;
                ins.type = Type::make_prim(TypeKind::Bool);
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.target_name = expect_ident("variant name").text;
            } else if (op == "union_get") {
                ins.op = OpCode::UnionGet;
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.target_name = expect_ident("variant name").text;
            } else if (op == "new") {
                ins.op = OpCode::NewObj;
                std::string cname = expect_ident("class name").text;
                ins.target_name = cname;
                ins.type = Type::make_named(TypeKind::Ref, cname);
                expect(TokKind::LBrace, "'{'");
                while (!at(TokKind::RBrace)) {
                    FieldInitArg fa;
                    fa.field = expect_ident("field name").text;
                    expect(TokKind::Colon, "':'");
                    fa.value = parse_local();
                    ins.field_inits.push_back(std::move(fa));
                    if (!match(TokKind::Comma)) break;
                }
                expect(TokKind::RBrace, "'}'");
            } else if (op == "field_get") {
                ins.op = OpCode::FieldGet;
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.target_name = expect_ident("field name").text;
            } else if (op == "cast") {
                ins.op = OpCode::CastRef;
                ins.lhs = parse_local();
                expect_kw("to");
                ins.type = parse_type();
            } else if (op == "make_box") {
                ins.op = OpCode::MakeBox;
                if (looks_like_type_start()) parse_type();
                ins.lhs = parse_local();
            } else if (op == "box_get") {
                ins.op = OpCode::BoxGet;
                ins.lhs = parse_local();
            } else if (op == "alloc") {
                ins.op = OpCode::Alloc;
                TypePtr inner = parse_type();
                ins.type = Type::make_wrapped(TypeKind::Ptr, inner);
            } else if (op == "load") {
                ins.op = OpCode::Load;
                ins.lhs = parse_local();
            } else if (op == "closure") {
                ins.op = OpCode::Closure;
                ins.target_name = parse_fn_ref();
                if (match(TokKind::LBracket)) {
                    while (!at(TokKind::RBracket)) {
                        ins.args.push_back(parse_local());
                        if (!match(TokKind::Comma)) break;
                    }
                    expect(TokKind::RBracket, "']'");
                }
            } else if (op == "call") {
                ins.op = OpCode::Call;
                ins.target_name = parse_fn_ref();
                expect(TokKind::LParen, "'('");
                while (!at(TokKind::RParen)) {
                    ins.args.push_back(parse_local());
                    if (!match(TokKind::Comma)) break;
                }
                expect(TokKind::RParen, "')'");
            } else if (op == "vcall") {
                ins.op = OpCode::VCall;
                ins.lhs = parse_local();
                expect(TokKind::Dot, "'.'");
                ins.target_name = expect_ident("method name").text;
                expect(TokKind::LParen, "'('");
                while (!at(TokKind::RParen)) {
                    ins.args.push_back(parse_local());
                    if (!match(TokKind::Comma)) break;
                }
                expect(TokKind::RParen, "')'");
            } else if (op == "call_closure") {
                ins.op = OpCode::CallClosure;
                ins.lhs = parse_local();
                expect(TokKind::LParen, "'('");
                while (!at(TokKind::RParen)) {
                    ins.args.push_back(parse_local());
                    if (!match(TokKind::Comma)) break;
                }
                expect(TokKind::RParen, "')'");
            } else {
                throw error_here("Unknown value-producing opcode '" + op + "'");
            }
        } else {
            if (op == "field_set") {
                ins.op = OpCode::FieldSet;
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.target_name = expect_ident("field name").text;
                expect(TokKind::Comma, "','");
                ins.rhs = parse_local();
            } else if (op == "box_set") {
                ins.op = OpCode::BoxSet;
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.rhs = parse_local();
            } else if (op == "store") {
                ins.op = OpCode::Store;
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.rhs = parse_local();
            } else if (op == "call") {
                ins.op = OpCode::Call;
                ins.target_name = parse_fn_ref();
                expect(TokKind::LParen, "'('");
                while (!at(TokKind::RParen)) {
                    ins.args.push_back(parse_local());
                    if (!match(TokKind::Comma)) break;
                }
                expect(TokKind::RParen, "')'");
            } else if (op == "vcall") {
                ins.op = OpCode::VCall;
                ins.lhs = parse_local();
                expect(TokKind::Dot, "'.'");
                ins.target_name = expect_ident("method name").text;
                expect(TokKind::LParen, "'('");
                while (!at(TokKind::RParen)) {
                    ins.args.push_back(parse_local());
                    if (!match(TokKind::Comma)) break;
                }
                expect(TokKind::RParen, "')'");
            } else if (op == "call_closure") {
                ins.op = OpCode::CallClosure;
                ins.lhs = parse_local();
                expect(TokKind::LParen, "'('");
                while (!at(TokKind::RParen)) {
                    ins.args.push_back(parse_local());
                    if (!match(TokKind::Comma)) break;
                }
                expect(TokKind::RParen, "')'");
            } else if (op == "br") {
                ins.op = OpCode::Br;
                ins.target_block = parse_block_ref();
            } else if (op == "cond_br") {
                ins.op = OpCode::CondBr;
                ins.lhs = parse_local();
                expect(TokKind::Comma, "','");
                ins.target_block = parse_block_ref();
                expect(TokKind::Comma, "','");
                ins.false_block = parse_block_ref();
            } else if (op == "switch_union") {
                ins.op = OpCode::SwitchUnion;
                ins.lhs = parse_local();
                expect(TokKind::LBrace, "'{'");
                while (!at(TokKind::RBrace)) {
                    if (at_ident("default")) {
                        advance();
                        expect(TokKind::FatArrow, "'=>'");
                        ins.false_block = parse_block_ref();
                    } else {
                        SwitchArm arm;
                        arm.variant = expect_ident("variant name").text;
                        expect(TokKind::FatArrow, "'=>'");
                        arm.target_block = parse_block_ref();
                        ins.switch_arms.push_back(std::move(arm));
                    }
                    match(TokKind::Comma);
                    match(TokKind::Semi);
                }
                expect(TokKind::RBrace, "'}'");
            } else if (op == "ret") {
                ins.op = OpCode::Ret;
                if (at(TokKind::Local)) {
                    ins.lhs = advance().text;
                }
            } else {
                throw error_here("Unknown statement/terminator opcode '" + op + "'");
            }
        }
        match(TokKind::Semi);
        return ins;
    }

    static void fix_type_kind(TypePtr& t, const Module& mod) {
        if (!t) return;
        if (t->kind == TypeKind::Struct && mod.find_union(t->name) != nullptr) {
            t->kind = TypeKind::Union;
        }
        if (t->inner) fix_type_kind(t->inner, mod);
        for (auto& pt : t->param_types) fix_type_kind(pt, mod);
        if (t->return_type) fix_type_kind(t->return_type, mod);
    }

    static void resolve_and_validate(Module& mod) {
        for (auto& s : mod.structs) {
            for (auto& f : s.fields) fix_type_kind(f.type, mod);
        }
        for (auto& u : mod.unions) {
            for (auto& v : u.variants) fix_type_kind(v.payload, mod);
        }
        for (auto& c : mod.classes) {
            for (auto& f : c.fields) fix_type_kind(f.type, mod);
            for (auto& m : c.methods) {
                for (auto& pt : m.param_types) fix_type_kind(pt, mod);
                fix_type_kind(m.return_type, mod);
            }
        }
        for (auto& e : mod.externs) {
            for (auto& pt : e.param_types) fix_type_kind(pt, mod);
            fix_type_kind(e.return_type, mod);
        }

        for (auto& fn : mod.functions) {
            for (auto& p : fn.params) {
                fix_type_kind(p.type, mod);
                fn.value_types[p.name] = p.type;
            }
            fix_type_kind(fn.return_type, mod);
            for (auto& bb : fn.blocks) {
                for (auto& ins : bb.instrs) {
                    fix_type_kind(ins.type, mod);
                    if (!ins.result.empty() && ins.type) {
                        fn.value_types[ins.result] = ins.type;
                    }
                }
            }
        }

        // Fixed-point type inference for instructions whose result type wasn't explicit
        for (auto& fn : mod.functions) {
            for (int iter = 0; iter < 6; ++iter) {
                for (auto& bb : fn.blocks) {
                    for (auto& ins : bb.instrs) {
                        if (ins.result.empty()) continue;
                        if (ins.type) {
                            fn.value_types[ins.result] = ins.type;
                            continue;
                        }
                        auto lookup = [&](const std::string& v) -> TypePtr {
                            auto it = fn.value_types.find(v);
                            return it != fn.value_types.end() ? it->second : nullptr;
                        };
                        TypePtr inferred;
                        switch (ins.op) {
                            case OpCode::Copy:
                            case OpCode::Add:
                            case OpCode::Sub:
                            case OpCode::Mul:
                            case OpCode::Div:
                            case OpCode::Mod:
                            case OpCode::Neg:
                            case OpCode::StructSet:
                                inferred = lookup(ins.lhs);
                                break;
                            case OpCode::StructGet: {
                                TypePtr st = lookup(ins.lhs);
                                if (st && st->kind == TypeKind::Struct) {
                                    if (const auto* sd = mod.find_struct(st->name)) {
                                        for (const auto& f : sd->fields) {
                                            if (f.name == ins.target_name) inferred = f.type;
                                        }
                                    }
                                }
                                break;
                            }
                            case OpCode::UnionGet: {
                                TypePtr ut = lookup(ins.lhs);
                                if (ut && ut->kind == TypeKind::Union) {
                                    if (const auto* ud = mod.find_union(ut->name)) {
                                        for (const auto& v : ud->variants) {
                                            if (v.name == ins.target_name) inferred = v.payload;
                                        }
                                    }
                                }
                                break;
                            }
                            case OpCode::FieldGet: {
                                TypePtr ct = lookup(ins.lhs);
                                if (ct && ct->kind == TypeKind::Ref) {
                                    if (const auto* f = find_class_field(mod.find_class(ct->name), ins.target_name, mod)) {
                                        inferred = f->type;
                                    }
                                }
                                break;
                            }
                            case OpCode::MakeBox: {
                                TypePtr inner = lookup(ins.lhs);
                                if (inner) inferred = Type::make_wrapped(TypeKind::Box, inner);
                                break;
                            }
                            case OpCode::BoxGet: {
                                TypePtr bt = lookup(ins.lhs);
                                if (bt && bt->kind == TypeKind::Box) inferred = bt->inner;
                                break;
                            }
                            case OpCode::Load: {
                                TypePtr pt = lookup(ins.lhs);
                                if (pt && pt->kind == TypeKind::Ptr) inferred = pt->inner;
                                break;
                            }
                            case OpCode::Call: {
                                if (const auto* f = mod.find_function(ins.target_name)) {
                                    inferred = f->return_type;
                                } else if (const auto* e = mod.find_extern(ins.target_name)) {
                                    inferred = e->return_type;
                                }
                                break;
                            }
                            case OpCode::VCall: {
                                TypePtr ct = lookup(ins.lhs);
                                if (ct && ct->kind == TypeKind::Ref) {
                                    const ClassDecl* cls = mod.find_class(ct->name);
                                    while (cls && !inferred) {
                                        for (const auto& m : cls->methods) {
                                            if (m.name == ins.target_name) {
                                                inferred = m.return_type;
                                                break;
                                            }
                                        }
                                        cls = cls->base_name.empty() ? nullptr : mod.find_class(cls->base_name);
                                    }
                                }
                                break;
                            }
                            case OpCode::Closure: {
                                if (const auto* f = mod.find_function(ins.target_name)) {
                                    // Closure captures precede explicit call arguments in @lambda_fn
                                    size_t cap_n = ins.args.size();
                                    std::vector<TypePtr> pts;
                                    for (size_t i = cap_n; i < f->params.size(); ++i) {
                                        pts.push_back(f->params[i].type);
                                    }
                                    inferred = Type::make_fn(std::move(pts), f->return_type);
                                }
                                break;
                            }
                            case OpCode::CallClosure: {
                                TypePtr ft = lookup(ins.lhs);
                                if (ft && ft->kind == TypeKind::Fn) {
                                    inferred = ft->return_type;
                                }
                                break;
                            }
                            default: break;
                        }
                        if (inferred) {
                            ins.type = inferred;
                            fn.value_types[ins.result] = inferred;
                        }
                    }
                }
            }

            // Verify every block label target exists and every %result got a type
            std::unordered_set<std::string> labels;
            for (const auto& bb : fn.blocks) labels.insert(bb.label);
            for (const auto& bb : fn.blocks) {
                for (const auto& ins : bb.instrs) {
                    if (!ins.result.empty() && !ins.type) {
                        throw ParseError("Could not infer type for " + ins.result + " in @" + fn.name, ins.line, 1);
                    }
                    if (!ins.target_block.empty() && !labels.count(ins.target_block)) {
                        throw ParseError("Unknown block @" + ins.target_block + " in @" + fn.name, ins.line, 1);
                    }
                    if (!ins.false_block.empty() && !labels.count(ins.false_block)) {
                        throw ParseError("Unknown block @" + ins.false_block + " in @" + fn.name, ins.line, 1);
                    }
                    for (const auto& arm : ins.switch_arms) {
                        if (!labels.count(arm.target_block)) {
                            throw ParseError("Unknown block @" + arm.target_block + " in @" + fn.name, ins.line, 1);
                        }
                    }
                }
            }
        }
    }
};

} // namespace

Module parse_module(const std::string& source) {
    Lexer lex(source);
    auto toks = lex.tokenize();
    Parser parser(std::move(toks));
    return parser.parse();
}

} // namespace arcir
