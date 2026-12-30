#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <algorithm>
#include <functional>

#if defined(_WIN32)
// Declared by hand: <windows.h> defines macros that collide with the token names below.
extern "C" __declspec(dllimport) unsigned long __stdcall
GetModuleFileNameA(void* module, char* filename, unsigned long size);
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

#ifndef UHC_COMMIT
#define UHC_COMMIT dev
#endif
#define UHC_STR(x) #x
#define UHC_VERSION(x) UHC_STR(x)

#include "lexer.hpp"

// unholyc --lsp: language server, implemented in lsp.cpp
int runLanguageServer(int argc, char* argv[]);

static const std::unordered_set<std::string> CONTROL_FLOW_KW = {
    "if", "for", "while", "do", "switch", "else"
};

// Keywords that suppress implicit semicolon insertion after themselves or their closing paren
static const std::unordered_set<std::string> NO_SEMI_KW = {
    "if","else","while","for","do","switch",
    "namespace","struct","class","enum","union","template"
};

// Keywords/tokens that begin a new statement — used to inject ; between two statements
// on the same line (e.g. `union { U32 i F32 f }`)
static const std::unordered_set<std::string> STMT_START_KW = {
    // UnholyC type keywords
    "U0","U8","U16","U32","U64","I8","I16","I32","I64","F32","F64","F128",
    // C/C++ type and storage keywords that can appear in UnholyC source
    "auto","const","static","volatile","unsigned","signed",
    "int","short","long","char","float","double","void",
    "struct","union","enum","class","typedef",
    // Statement-starting flow keywords
    "return","break","continue","goto",
};

// Identifiers that introduce a declaration or expression rather than end one:
// no ; is injected after them, and a type keyword following them is not a new statement.
static const std::unordered_set<std::string> PREFIX_KW = {
    "inline","extern","constexpr","constinit","consteval","mutable","register",
    "thread_local","virtual","friend","explicit","typename","new","unused",
    "deprecated","operator","sizeof","alignof","case","export",
    "asm","__asm","__asm__",
    "private" // class member prefix: `private U32 x`
};

// Names of functions that take a trailing `lambda` parameter, from every scanned file
// (filled in main()). Used to tell `f(x)` + newline + `{` (trailing lambda) from a
// call followed by a plain scope block.
static std::unordered_set<std::string> g_lambdaCallees;

static std::vector<Token> injectImplicitSemicolons(const std::vector<Token>& tokens) {
    std::vector<Token> out;
    out.reserve(tokens.size() + 64);

    int  lastReal        = -1;
    int  lineFirstReal   = -1; // first real token of the current line
    bool lastRParenWasCF = false;
    int  parenDepth      = 0;
    std::vector<bool> cfParenStack;
    // true = initializer list  {}; false = code block {}
    std::vector<bool> initBraceStack;
    std::vector<int>  savedParenDepth; // per brace: paren depth outside a code block, -1 for an initializer
    // true = this brace is the body of a `do`
    std::vector<bool> doBraceStack;
    // true = this brace level is (inside) a function body
    std::vector<bool> fnBodyStack;

    // Functions in this file that take a trailing lambda: `name(... lambda ...)`
    std::unordered_set<std::string> lambdaCallees = g_lambdaCallees;
    for (size_t i = 0; i < tokens.size(); i++) {
        if (tokens[i].type != TK::IDENT || tokens[i].value != "lambda") continue;
        int depth = 0;
        for (size_t k = i; k-- > 0;) {
            if (tokens[k].type == TK::RPAREN) depth++;
            else if (tokens[k].type == TK::LPAREN) {
                if (depth > 0) { depth--; continue; }
                size_t n = k;
                while (n > 0 && (tokens[n - 1].type == TK::OTHER &&
                                 !tokens[n - 1].value.empty() &&
                                 std::isspace((unsigned char)tokens[n - 1].value[0]))) n--;
                if (n > 0 && tokens[n - 1].type == TK::IDENT) lambdaCallees.insert(tokens[n - 1].value);
                break;
            } else if (tokens[k].type == TK::LBRACE || tokens[k].type == TK::RBRACE ||
                       tokens[k].type == TK::SEMICOLON) break;
        }
    }
    bool afterDoBlock   = false; // the previous real token closed a `do { }` body
    bool doWhilePending = false; // saw the `while` of a do-while; its (...) ends a statement

    // Keywords after which '{' introduces an initializer, not a code block
    static const std::unordered_set<std::string> initBraceKw = { "return", "throw" };

    auto isWS = [](const Token& t) -> bool {
        if (t.type != TK::OTHER || t.value.empty()) return false;
        for (char c : t.value)
            if (!std::isspace((unsigned char)c)) return false;
        return true;
    };

    auto isSkippable = [&](const Token& t) -> bool {
        return isWS(t) || t.type == TK::LINE_COMMENT || t.type == TK::BLOCK_COMMENT;
    };

    // First non-WS, non-comment token at or after index start in the ORIGINAL token array
    auto firstRealIdxAfter = [&](size_t start) -> size_t {
        for (size_t k = start; k < tokens.size(); k++) {
            if (tokens[k].type == TK::END) break;
            if (!isSkippable(tokens[k])) return k;
        }
        return tokens.size();
    };

    // Previous non-WS, non-comment token before idx in the OUTPUT array (-1 if none)
    auto prevRealIdx = [&](int idx) -> int {
        for (int k = idx - 1; k >= 0; k--) {
            if (out[k].type == TK::PREPROCESSOR) return -1;
            if (!isSkippable(out[k])) return k;
        }
        return -1;
    };

    // Place the ; directly after the last real token so it never lands behind a
    // trailing comment (`x = 5 // note` -> `x = 5; // note`).
    auto insertSemi = [&]() {
        Token semi{ TK::SEMICOLON, ";", out[lastReal].line };
        out.insert(out.begin() + lastReal + 1, semi);
    };

    // `]` closing a C++11 attribute `[[...]]` (prefix of the next declaration), as
    // opposed to a subscript like `a[b[1]]`: its matching `[` is directly followed by another `[`.
    auto isAttrClose = [&](int idx) -> bool {
        if (idx < 1 || out[idx].type != TK::OTHER || out[idx].value != "]") return false;
        if (out[idx - 1].type != TK::OTHER || out[idx - 1].value != "]") return false;
        int depth = 0;
        for (int k = idx; k >= 0; k--) {
            if (out[k].type != TK::OTHER) continue;
            if (out[k].value == "]") depth++;
            else if (out[k].value == "[" && --depth == 0)
                return k + 1 < (int)out.size() && out[k + 1].type == TK::OTHER &&
                       out[k + 1].value == "[";
        }
        return false;
    };

    auto qualifies = [&](int idx) -> bool {
        if (idx < 0) return false;
        // Never inject inside parentheses (multi-line function args, casts, etc.)
        if (parenDepth > 0) return false;
        // Never inject inside an initializer-list brace
        if (!initBraceStack.empty() && initBraceStack.back()) return false;
        const Token& t = out[idx];
        switch (t.type) {
            case TK::NUMBER: case TK::STRING: case TK::CHAR_LIT: case TK::RBRACE:
                return true;
            case TK::RPAREN:
                return !lastRParenWasCF;
            case TK::IDENT:
                return !NO_SEMI_KW.count(t.value) && !PREFIX_KW.count(t.value);
            default:
                // Array subscript closer ] and post-increment/decrement end a statement
                return t.type == TK::OTHER &&
                       ((t.value == "]" && !isAttrClose(idx)) ||
                        t.value == "++" || t.value == "--");
        }
    };

    // Does the token starting the next line continue the current statement?
    auto isContinuation = [&](const Token& prev, size_t nextIdx) -> bool {
        if (nextIdx >= tokens.size()) return false;
        const Token& next = tokens[nextIdx];
        if (next.type == TK::DOT) return true; // method chain on the next line
        if (next.type == TK::OTHER) {
            // Binary operators that cannot begin a statement. `*` and `(` are left out
            // on purpose: `*p = x` and `(void)x` are valid statement starts.
            static const std::unordered_set<std::string> CONT = {
                "?", ":", "+", "-", "/", "%", "|", "^", "<", ">", "=", ",", "&"
            };
            if (CONT.count(next.value)) return true;
            if (next.value == "!" && nextIdx + 1 < tokens.size() &&
                tokens[nextIdx + 1].type == TK::OTHER && tokens[nextIdx + 1].value == "=")
                return true;
        }
        // Allman / GNU style: a `{` on its own line belongs to the header or
        // declaration before it (`namespace Bar`, `I32 main()`, `Point p`,
        // `return`, `f(x)` + trailing lambda). After a literal, `]`, `++` or `}`
        // the statement is complete and the `{` opens a plain scope block.
        // Inside a function body, `f(x)` + `{` is a trailing lambda only when f takes a
        // lambda; otherwise the call is complete and the `{` opens a scope block.
        if (next.type == TK::LBRACE && prev.type == TK::RPAREN &&
            !fnBodyStack.empty() && fnBodyStack.back() && lastReal >= 0 && &prev == &out[lastReal]) {
            int depth = 0;
            for (int k = lastReal; k >= 0; k--) {
                if (out[k].type == TK::RPAREN) depth++;
                else if (out[k].type == TK::LPAREN && --depth == 0) {
                    int c = prevRealIdx(k);
                    if (c >= 0 && out[c].type == TK::IDENT && !lambdaCallees.count(out[c].value))
                        return false;
                    break;
                }
            }
        }
        if (next.type == TK::LBRACE &&
            (prev.type == TK::IDENT || prev.type == TK::RPAREN))
            return true;
        // `extern "C"` + `{` on the next line
        if (next.type == TK::LBRACE && prev.type == TK::STRING && lastReal >= 0 &&
            &prev == &out[lastReal]) {
            int pp = prevRealIdx(lastReal);
            if (pp >= 0 && out[pp].type == TK::IDENT && out[pp].value == "extern")
                return true;
        }
        if (prev.type == TK::RBRACE && next.type == TK::IDENT) {
            if (next.value == "else" || next.value == "catch") return true;
            if (next.value == "while" && afterDoBlock) return true;
        }
        return false;
    };

    // `enum Name {`, `enum class Name : U8 {`, `enum {` - enumerator lists take no ;
    auto isEnumHead = [&](int idx) -> bool {
        for (int k = idx; k >= 0; k = prevRealIdx(k)) {
            const Token& t = out[k];
            if (t.type == TK::IDENT) {
                if (t.value == "enum") return true;
                continue;
            }
            if (t.type == TK::SCOPE || (t.type == TK::OTHER && t.value == ":")) continue;
            break;
        }
        return false;
    };

    // `{ (a, b) ->` - the header of a trailing lambda body
    auto looksLikeLambdaHeader = [&](size_t start) -> bool {
        size_t k = firstRealIdxAfter(start);
        if (k >= tokens.size() || tokens[k].type != TK::LPAREN) return false;
        k++;
        while (k < tokens.size() &&
               (isWS(tokens[k]) || tokens[k].type == TK::IDENT ||
                (tokens[k].type == TK::OTHER && tokens[k].value == ",")))
            k++;
        if (k >= tokens.size() || tokens[k].type != TK::RPAREN) return false;
        k = firstRealIdxAfter(k + 1);
        return k + 1 < tokens.size() &&
               tokens[k].type == TK::OTHER && tokens[k].value == "-" &&
               tokens[k + 1].type == TK::OTHER && tokens[k + 1].value == ">";
    };

    // `class Name<T, U> {` - the < > is the template parameter list of a UHC class head
    auto isClassTemplateHead = [&](int idx) -> bool {
        // `class Name<T> : Base<T> {` - base list ending in a template argument list
        for (int k = idx; k >= 0; k--) {
            const Token& t = out[k];
            if (t.type == TK::SEMICOLON || t.type == TK::LBRACE || t.type == TK::RBRACE) break;
            if (t.type != TK::IDENT || t.value != "class") continue;
            int q = prevRealIdx(k);
            if (q >= 0 && (out[q].type == TK::OTHER && (out[q].value == "<" || out[q].value == ",")))
                continue; // template<class T>
            if (q >= 0 && out[q].type == TK::IDENT && out[q].value == "enum") break;
            for (int j = k + 1; j <= idx; j++)
                if (out[j].type == TK::OTHER && out[j].value == ":") return true;
            break;
        }
        int depth = 0;
        for (int k = idx; k >= 0; k--) {
            const Token& t = out[k];
            if (t.type == TK::SEMICOLON || t.type == TK::LBRACE || t.type == TK::RBRACE)
                return false;
            if (t.type != TK::OTHER) continue;
            if (t.value == ">") depth++;
            else if (t.value == "<" && --depth == 0) {
                int q = prevRealIdx(k);
                if (q < 0 || out[q].type != TK::IDENT) return false;
                int r = prevRealIdx(q);
                return r >= 0 && out[r].type == TK::IDENT && out[r].value == "class";
            }
        }
        return false;
    };

    // `= Type{...}`, `, Type{...}`, `return Ns.Type{...}` - a braced temporary, not a block.
    // idx is the identifier right before the '{' at original index braceIdx.
    auto isBracedInitExpr = [&](int idx, size_t braceIdx) -> bool {
        int k = idx;
        while (true) { // walk back over a qualified name: A.B / A::B
            int d = prevRealIdx(k);
            if (d < 0 || (out[d].type != TK::DOT && out[d].type != TK::SCOPE)) break;
            int q = prevRealIdx(d);
            if (q < 0 || out[q].type != TK::IDENT) break;
            k = q;
        }
        int p = prevRealIdx(k);
        if (p < 0) return false;
        const Token& t = out[p];
        bool exprContext =
            (t.type == TK::OTHER && (t.value == "=" || t.value == ",")) ||
            (t.type == TK::IDENT && t.value == "return");
        return exprContext && !looksLikeLambdaHeader(braceIdx + 1);
    };

    // `Point p{1, 2}`, `I32 x {5}`, `new Foo {..}`: a `{` right after `<word> <name>`
    // is a brace initializer. Headers that also end in two words open a body:
    // `namespace Bar {`, `struct Foo {`, `class Foo final {`.
    auto isDeclBraceInit = [&](int idx) -> bool {
        static const std::unordered_set<std::string> HEAD_KW = {
            "namespace", "struct", "class", "union", "enum", "else", "do", "try",
            "typename", "template", "case", "goto", "return", "throw", "using"
        };
        static const std::unordered_set<std::string> TRAIL_KW = {
            "final", "override", "const", "noexcept", "volatile", "self",
            "else", "do", "try"
        };
        if (idx < 0 || out[idx].type != TK::IDENT || TRAIL_KW.count(out[idx].value))
            return false;
        int p = prevRealIdx(idx);
        if (p < 0 || out[p].type != TK::IDENT) return false;
        return !HEAD_KW.count(out[p].value);
    };

    for (size_t ti = 0; ti < tokens.size(); ti++) {
        const Token& tok = tokens[ti];
        const bool ws     = isWS(tok);
        const bool hasNL  = ws && tok.value.find('\n') != std::string::npos;
        const bool isCmt  = tok.type == TK::LINE_COMMENT || tok.type == TK::BLOCK_COMMENT;
        const bool cmtNL  = isCmt && tok.value.find('\n') != std::string::npos;
        const bool isPrep = tok.type == TK::PREPROCESSOR;
        const bool isEnd  = tok.type == TK::END;
        const bool real   = !ws && !isCmt && !isPrep && !isEnd;

        // Inject semicolon at a line break (or a comment spanning lines) if the last
        // real token qualifies and the next line does not continue the statement.
        if ((hasNL || cmtNL) && qualifies(lastReal)) {
            if (!isContinuation(out[lastReal], firstRealIdxAfter(ti + 1)))
                insertSemi();
        }

        // Inject ; before a code-block closing brace for the last in-line statement
        // e.g. `{ ...; va_end(a) }` -> `{ ...; va_end(a); }`
        if (tok.type == TK::RBRACE &&
            !initBraceStack.empty() && !initBraceStack.back() &&
            qualifies(lastReal))
            insertSemi();

        // Inject ; before a TYPE keyword that starts a new statement on the same line
        // e.g. `union { U32 i F32 f }` -> `union { U32 i; F32 f }`
        // Only inject when the previous real token genuinely ends a statement - NOT
        // when it is itself a type/storage qualifier (static, const, typedef, etc.).
        if (real &&
            tok.type == TK::IDENT && STMT_START_KW.count(tok.value) &&
            parenDepth == 0 &&
            (initBraceStack.empty() || !initBraceStack.back()) &&
            lastReal >= 0) {
            const Token& prev = out[lastReal];
            // Don't inject before method CV-qualifiers (const/noexcept/override/final)
            // that follow a closing ')' - they belong to the function signature,
            // not the start of a new statement.
            static const std::unordered_set<std::string> METHOD_QUAL = {
                "const", "noexcept", "override", "final"
            };
            bool isMethodQual = prev.type == TK::RPAREN &&
                                METHOD_QUAL.count(tok.value);
            bool prevEndsStmt = !isMethodQual && (
                prev.type == TK::NUMBER ||
                prev.type == TK::STRING ||
                prev.type == TK::CHAR_LIT ||
                prev.type == TK::RBRACE ||
                (prev.type == TK::OTHER && prev.value == "]" && !isAttrClose(lastReal)) ||
                (prev.type == TK::RPAREN && !lastRParenWasCF) ||
                (prev.type == TK::IDENT &&
                 !STMT_START_KW.count(prev.value) &&
                 !NO_SEMI_KW.count(prev.value) &&
                 !PREFIX_KW.count(prev.value) &&
                 // class member modifiers: `override U0 f()`; contextual, so only on the
                 // same line as the type (a field may be named `open`)
                 prev.value != "override" && prev.value != "open" && prev.value != "abstract"));
            // `extern "C" I32 f()` - the linkage string does not end a statement
            if (prevEndsStmt && prev.type == TK::STRING) {
                int pp = prevRealIdx(lastReal);
                if (pp >= 0 && out[pp].type == TK::IDENT && out[pp].value == "extern")
                    prevEndsStmt = false;
            }
            if (prevEndsStmt)
                insertSemi();
        }

        // do { } while (...) - the while's parens end a statement, unlike a plain while
        if (real) {
            if (tok.type == TK::IDENT && tok.value == "while" && afterDoBlock)
                doWhilePending = true;
            afterDoBlock = false;
        }

        // Track paren depth and control-flow parens
        if (tok.type == TK::LPAREN) {
            parenDepth++;
            // `deprecated("msg")` is an attribute: like control flow, its ) ends nothing
            bool cf = lastReal >= 0 && out[lastReal].type == TK::IDENT &&
                      (CONTROL_FLOW_KW.count(out[lastReal].value) ||
                       out[lastReal].value == "deprecated");
            // `__attribute__((...))` / `__declspec(...)` / `alignas(...)` opening a line
            // prefixes the declaration below it. A trailing one (`U0 f() __attribute__((x))`)
            // still ends its statement.
            static const std::unordered_set<std::string> ATTR_KW = {
                "__attribute__", "__attribute", "__declspec", "alignas", "_Alignas"
            };
            if (!cf && lastReal >= 0 && lastReal == lineFirstReal &&
                out[lastReal].type == TK::IDENT && ATTR_KW.count(out[lastReal].value))
                cf = true;
            if (doWhilePending) { cf = false; doWhilePending = false; }
            cfParenStack.push_back(cf);
        } else if (tok.type == TK::RPAREN) {
            if (parenDepth > 0) parenDepth--;
            if (!cfParenStack.empty()) {
                lastRParenWasCF = cfParenStack.back();
                cfParenStack.pop_back();
            } else {
                lastRParenWasCF = false;
            }
        }

        // Track whether each brace level is an initializer list or a code block.
        // Code block: preceded by an identifier (struct Foo {, else {), ')', '}', ';'
        //             or a label/case ':'.
        // Initializer: preceded by =, ,, [, ( etc., by return/throw, an enum head,
        //              or a braced temporary such as `= Vec3{1, 2, 3}`.
        if (tok.type == TK::LBRACE) {
            bool isInit = false;
            bool isDo   = false;
            // lastReal is reset at every line break; a `{` opening a line still
            // belongs to whatever precedes it (`Foo f =` + newline + `{`).
            int pr = lastReal >= 0 ? lastReal : prevRealIdx((int)out.size());
            if (pr >= 0) {
                const Token& prev = out[pr];
                if (prev.type == TK::IDENT) {
                    isDo   = prev.value == "do";
                    isInit = initBraceKw.count(prev.value) > 0 ||
                             isEnumHead(pr) ||
                             isBracedInitExpr(pr, ti) ||
                             isDeclBraceInit(pr);
                } else if (prev.type == TK::RPAREN || prev.type == TK::RBRACE ||
                           prev.type == TK::SEMICOLON ||
                           (prev.type == TK::OTHER && prev.value == ":")) {
                    isInit = false;
                } else if (prev.type == TK::OTHER && prev.value == ">" &&
                           isClassTemplateHead(pr)) {
                    isInit = false;
                } else if (prev.type == TK::LBRACE && !fnBodyStack.empty() && fnBodyStack.back() &&
                           !initBraceStack.empty() && !initBraceStack.back()) {
                    isInit = false; // `{` opening a code block in a function body: scope block
                } else if (prev.type == TK::STRING) {
                    // `extern "C" {` is a linkage block of declarations, not an initializer
                    int pp = prevRealIdx(pr);
                    isInit = !(pp >= 0 && out[pp].type == TK::IDENT && out[pp].value == "extern");
                } else {
                    isInit = true; // OTHER (=, ,, [, etc.), LBRACE, LPAREN, ...
                }
            }
            initBraceStack.push_back(isInit);
            // A code block inside parentheses (trailing lambda passed as an argument)
            // has statements of its own: count its parens from 0.
            savedParenDepth.push_back(isInit ? -1 : parenDepth);
            if (!isInit) parenDepth = 0;
            {
                // A code block after `)` outside any function body opens one
                bool parentFn = !fnBodyStack.empty() && fnBodyStack.back();
                int pr2 = lastReal >= 0 ? lastReal : prevRealIdx((int)out.size());
                bool afterParen = pr2 >= 0 && (out[pr2].type == TK::RPAREN ||
                    (out[pr2].type == TK::IDENT && (out[pr2].value == "const" ||
                     out[pr2].value == "noexcept" || out[pr2].value == "override")));
                fnBodyStack.push_back(parentFn || (!isInit && afterParen));
            }
            doBraceStack.push_back(isDo);
        } else if (tok.type == TK::RBRACE) {
            if (!savedParenDepth.empty()) {
                if (savedParenDepth.back() >= 0) parenDepth = savedParenDepth.back();
                savedParenDepth.pop_back();
            }
            if (!initBraceStack.empty()) initBraceStack.pop_back();
            if (!fnBodyStack.empty()) fnBodyStack.pop_back();
            if (!doBraceStack.empty()) {
                afterDoBlock = doBraceStack.back();
                doBraceStack.pop_back();
            }
        }

        out.push_back(tok);

        // Update lastReal for meaningful tokens
        if (real) {
            if (lastReal < 0) lineFirstReal = (int)out.size() - 1;
            lastReal = (int)out.size() - 1;
            if (tok.type != TK::RPAREN)
                lastRParenWasCF = false;
        }

        // Reset line context after a line boundary
        if (hasNL || isPrep || cmtNL) {
            lastReal        = -1;
            lastRParenWasCF = false;
        }
    }

    return out;
}

std::unordered_set<std::string> collectNamespaces(const std::vector<Token>& tokens) {
    static const std::unordered_set<std::string> CPP_NS = {
        "std", "boost", "detail", "internal", "impl"
    };
    std::unordered_set<std::string> ns;

    for (size_t i = 0; i + 1 < tokens.size(); i++) {
        if (tokens[i].type == TK::IDENT && tokens[i].value == "namespace") {
            size_t j = i + 1;

            while (j < tokens.size() && tokens[j].type == TK::OTHER) j++;

            if (j < tokens.size() && tokens[j].type == TK::IDENT &&
                !CPP_NS.count(tokens[j].value))
                ns.insert(tokens[j].value);
        }
    }
    return ns;
}

struct FieldInfo {
    std::string name;
    std::string fmtSpec; // empty = skip this field
};

struct NSInfo {
    bool hasSelf         = false;
    bool hasUserToString = false;
    bool memberToString  = false; // `tostring` in the self block: It::toString() member
    bool isTemplate      = false;
    std::vector<FieldInfo> selfFields;
};

static bool isWSTok(const Token& t) {
    if (t.type != TK::OTHER || t.value.empty()) return false;
    for (char c : t.value) if (!std::isspace((unsigned char)c)) return false;
    return true;
}

static size_t skipWSIdx(const std::vector<Token>& toks, size_t i) {
    while (i < toks.size() && isWSTok(toks[i])) i++;
    return i;
}

static std::string uhcTypeToFmt(const std::string& t, bool ptr) {
    if (ptr) return (t == "U8" || t == "I8") ? "%s" : "";
    if (t == "F32" || t == "F64") return "%f";
    if (t == "F128") return "%Lf";
    if (t == "I8"  || t == "I16" || t == "I32")  return "%d";
    if (t == "I64") return "%lld";
    if (t == "U8"  || t == "U16" || t == "U32")  return "%u";
    if (t == "U64") return "%llu";
    return "";
}

// Per-file: which namespaces have `self`, a user-defined toString, or are templates.
// Also extracts primitive fields from self blocks for auto-generated toString formatting.
static std::unordered_map<std::string, NSInfo> collectNSInfo(const std::vector<Token>& tokens) {
    std::unordered_map<std::string, NSInfo> result;
    int         depth          = 0;
    std::string curNS;
    bool        seenTemplate   = false; // persists through <typename T>; consumed by namespace/self/struct/{
    bool        pendingSelf    = false; // seen `self`, waiting for its opening {
    bool        inSelfBlock    = false;
    int         selfParenDepth = 0;    // paren depth inside self block; skip field parsing when > 0

    for (size_t i = 0; i < tokens.size(); i++) {
        const Token& tok = tokens[i];

        if (tok.type == TK::LBRACE) {
            seenTemplate = false;
            depth++;
            if (pendingSelf && depth == 2) { inSelfBlock = true; selfParenDepth = 0; }
            pendingSelf = false;
            continue;
        }
        if (tok.type == TK::RBRACE) {
            if (inSelfBlock && depth == 2) inSelfBlock = false;
            depth--;
            if (depth == 0) curNS.clear();
            continue;
        }
        // Track paren depth inside self block to avoid treating function params as fields
        if (inSelfBlock) {
            if (tok.type == TK::LPAREN) { selfParenDepth++; continue; }
            if (tok.type == TK::RPAREN) { selfParenDepth--; continue; }
        }
        if (tok.type != TK::IDENT) continue;

        // `tostring "fmt", args` in the self block becomes a toString() member of It
        // (seen before class lowering as `tostring "`, after it as `toString(`)
        if (inSelfBlock && selfParenDepth == 0 && depth == 2 && !curNS.empty() &&
            (tok.value == "tostring" || tok.value == "toString")) {
            size_t n = skipWSIdx(tokens, i + 1);
            if (n < tokens.size() && tokens[n].type ==
                                         (tok.value == "tostring" ? TK::STRING : TK::LPAREN)) {
                result[curNS].hasUserToString = true;
                result[curNS].memberToString  = true;
                continue;
            }
        }

        if (tok.value == "template") { seenTemplate = true; continue; }

        if (tok.value == "namespace" && depth == 0) {
            size_t j = i + 1;
            while (j < tokens.size() && tokens[j].type == TK::OTHER) j++;
            // Only a namespace definition (`namespace X {`) opens a scope here;
            // `using namespace X` does not.
            size_t jb = (j < tokens.size()) ? skipWSIdx(tokens, j + 1) : j;
            if (j < tokens.size() && tokens[j].type == TK::IDENT &&
                jb < tokens.size() && tokens[jb].type == TK::LBRACE) {
                curNS = tokens[j].value;
                result[curNS].isTemplate |= seenTemplate;
                i = j;
            }
            seenTemplate = false;
            continue;
        }

        if (tok.value == "self" && depth == 1 && !curNS.empty()) {
            result[curNS].hasSelf = true;
            if (seenTemplate) result[curNS].isTemplate = true;
            seenTemplate = false;
            if (!result[curNS].isTemplate) pendingSelf = true;
            continue;
        }

        if (tok.value == "struct" || tok.value == "class" || tok.value == "union") {
            seenTemplate = false; continue;
        }

        // Parse primitive fields inside the self block
        if (inSelfBlock && selfParenDepth == 0 && !curNS.empty() && !result[curNS].isTemplate) {
            // Skip 'const' prefix
            if (tok.value == "const") continue;

            if (TYPE_MAP.count(tok.value)) {
                std::string typeName = tok.value;
                size_t j = skipWSIdx(tokens, i + 1);
                bool isPointer = false;
                if (j < tokens.size() && tokens[j].type == TK::OTHER && tokens[j].value == "*") {
                    isPointer = true;
                    j = skipWSIdx(tokens, j + 1);
                }
                if (j < tokens.size() && tokens[j].type == TK::IDENT) {
                    std::string fieldName = tokens[j].value;
                    // Skip operator overloads (e.g. `U8 operator==(...)`)
                    if (fieldName == "operator") continue;
                    size_t k = skipWSIdx(tokens, j + 1);
                    bool isArray = (k < tokens.size() &&
                                   tokens[k].type == TK::OTHER && tokens[k].value == "[");
                    bool isFunc  = (k < tokens.size() && tokens[k].type == TK::LPAREN);
                    if (!isArray && !isFunc) {
                        std::string fmt = uhcTypeToFmt(typeName, isPointer);
                        if (!fmt.empty())
                            result[curNS].selfFields.push_back({fieldName, fmt});
                    }
                }
            }
            continue;
        }

        if (curNS.empty()) continue;
        // A user toString is a function declared directly in the namespace:
        // `toString(` not reached through `Other.toString(` / `Other::toString(`.
        if (tok.value == "toString" && depth == 1) {
            size_t n = skipWSIdx(tokens, i + 1);
            size_t p = i;
            while (p > 0 && isWSTok(tokens[p - 1])) p--;
            bool qualified = p > 0 && (tokens[p - 1].type == TK::DOT ||
                                       tokens[p - 1].type == TK::SCOPE);
            if (!qualified && n < tokens.size() && tokens[n].type == TK::LPAREN)
                result[curNS].hasUserToString = true;
        }
    }
    return result;
}

struct LambdaReg {
    std::string              lambdaParamName;
    std::string              calleeName;
    std::vector<std::string> argCTypes;
    std::string              retCType;
};

struct CallFrame {
    std::string calleeName;
    int         parenDepthAtOpen;
    size_t      outLenAtArgStart;
    bool        hasLambdaParam = false;
};

// Scan tokens for lambda parameter declarations and return a registry usable as
// seed data for files that include this one (cross-file trailing-lambda support).
static std::unordered_map<std::string, LambdaReg>
collectLambdaDecls(const std::vector<Token>& tokens) {
    std::unordered_map<std::string, LambdaReg> result;

    auto skipWS = [&](size_t i) {
        while (i < tokens.size() && tokens[i].type == TK::OTHER &&
               !tokens[i].value.empty() && std::isspace((unsigned char)tokens[i].value[0]))
            i++;
        return i;
    };

    // Resolve UHC type names to C++ equivalents.
    auto resolveT = [&](const std::string& v) -> std::string {
        auto it = TYPE_MAP.find(v);
        return (it != TYPE_MAP.end()) ? it->second : v;
    };

    // Parse a C type (including template args) starting at i; advance i past it.
    std::function<std::string(size_t&)> parseCT = [&](size_t& i) -> std::string {
        i = skipWS(i);
        if (i >= tokens.size()) return "";
        std::string result;
        if (tokens[i].type == TK::IDENT) {
            std::string base = tokens[i].value;
            size_t j = skipWS(i + 1);
            if (j < tokens.size() && tokens[j].type == TK::DOT) {
                size_t k = skipWS(j + 1);
                if (k < tokens.size() && tokens[k].type == TK::IDENT) {
                    result = base + "::" + tokens[k].value;
                    i = k + 1;
                } else { result = resolveT(base); i++; }
            } else { result = resolveT(base); i++; }
        } else { result = tokens[i].value; i++; }
        // template args
        size_t j = skipWS(i);
        if (j < tokens.size() && tokens[j].type == TK::OTHER && tokens[j].value == "<") {
            result += "<"; i = j + 1; int depth = 1;
            while (i < tokens.size() && depth > 0) {
                const std::string& v = tokens[i].value;
                if (tokens[i].type == TK::OTHER && v == "<")  { depth++; result += v; i++; }
                else if (tokens[i].type == TK::OTHER && v == ">") { depth--; result += ">"; i++; }
                else if (tokens[i].type == TK::IDENT) { result += resolveT(v); i++; }
                else { result += v; i++; }
            }
        }
        // pointer/ref suffixes
        while (true) {
            size_t k = skipWS(i);
            if (k < tokens.size() && tokens[k].type == TK::OTHER &&
                (tokens[k].value == "*" || tokens[k].value == "&")) {
                result += tokens[k].value; i = k + 1;
            } else break;
        }
        return result;
    };

    // Track current namespace to avoid bare-name collisions between
    // top-level and namespace-scoped lambda-accepting functions.
    std::string curNS;
    int braceDepth = 0;
    std::string pendingNS; // namespace name waiting for its opening {

    for (size_t i = 0; i < tokens.size(); i++) {
        if (tokens[i].type == TK::LBRACE) {
            braceDepth++;
            if (!pendingNS.empty() && braceDepth == 1) {
                curNS = pendingNS;
            }
            pendingNS.clear();
            continue;
        }
        if (tokens[i].type == TK::RBRACE) {
            if (braceDepth == 1) curNS.clear();
            if (braceDepth > 0) braceDepth--;
            continue;
        }
        if (tokens[i].type == TK::IDENT && tokens[i].value == "namespace") {
            size_t j = skipWS(i + 1);
            if (j < tokens.size() && tokens[j].type == TK::IDENT) {
                size_t jb = skipWS(j + 1);
                if (jb < tokens.size() && tokens[jb].type == TK::LBRACE)
                    pendingNS = tokens[j].value;
            }
            continue;
        }

        // Look for IDENT followed by LPAREN — a function declaration.
        if (tokens[i].type != TK::IDENT) continue;
        std::string funcName = tokens[i].value;
        size_t j = skipWS(i + 1);
        if (j >= tokens.size() || tokens[j].type != TK::LPAREN) continue;
        j++; // past (

        // Scan inside the param list for a 'lambda' keyword at depth 1.
        int depth = 1;
        while (j < tokens.size() && depth > 0) {
            if (tokens[j].type == TK::LPAREN)  { depth++; j++; continue; }
            if (tokens[j].type == TK::RPAREN)  { depth--; j++; continue; }
            if (depth == 1 && tokens[j].type == TK::IDENT && tokens[j].value == "lambda") {
                j++;
                j = skipWS(j);
                if (j >= tokens.size() || tokens[j].type != TK::IDENT) { j++; continue; }
                std::string paramName = tokens[j].value;
                j++;
                j = skipWS(j);
                if (j >= tokens.size() || tokens[j].type != TK::LPAREN) continue;
                j++; // past (

                std::vector<std::string> argCTypes;
                while (true) {
                    j = skipWS(j);
                    if (j >= tokens.size()) break;
                    if (tokens[j].type == TK::RPAREN) { j++; break; }
                    if (tokens[j].type == TK::OTHER && tokens[j].value == ",") { j++; continue; }
                    std::string ct = parseCT(j);
                    if (!ct.empty()) argCTypes.push_back(ct);
                    // skip optional variable name
                    size_t k = skipWS(j);
                    if (k < tokens.size() && tokens[k].type == TK::IDENT &&
                        tokens[k].value != "," ) {
                        // only skip if next after that is , or )
                        size_t k2 = skipWS(k + 1);
                        if (k2 < tokens.size() &&
                            (tokens[k2].value == "," || tokens[k2].type == TK::RPAREN))
                            j = k + 1;
                    }
                }

                std::string retCType = "void";
                j = skipWS(j);
                if (j < tokens.size() && tokens[j].value == "-") {
                    j++;
                    j = skipWS(j);
                    if (j < tokens.size() && tokens[j].value == ">") {
                        j++;
                        retCType = parseCT(j);
                    }
                }

                // For namespace-scoped functions, qualify the callee name so
                // identically-named top-level functions aren't shadowed in the registry.
                std::string qualName = curNS.empty() ? funcName : (curNS + "::" + funcName);
                LambdaReg reg;
                reg.lambdaParamName = paramName;
                reg.calleeName      = qualName;
                reg.argCTypes       = argCTypes;
                reg.retCType        = retCType;
                result[qualName + "::" + paramName] = reg;
                if (curNS.empty()) {
                    // Top-level: register by param name and bare callee name.
                    result[paramName] = reg;
                    result[funcName]  = reg;
                } else {
                    // Namespace-scoped: only register by qualified key.
                    result[qualName] = reg;
                }
            } else {
                j++;
            }
        }
    }
    return result;
}

// Scan a compiled .hh file for __Block_<name> parameters — these signal that the
// function accepts a trailing lambda.  argCTypes is left empty (call site uses auto).
static std::unordered_map<std::string, LambdaReg>
collectLambdaDeclsFromHH(const std::vector<Token>& tokens) {
    std::unordered_map<std::string, LambdaReg> result;

    auto skipWS = [&](size_t i) {
        while (i < tokens.size() && tokens[i].type == TK::OTHER &&
               !tokens[i].value.empty() && std::isspace((unsigned char)tokens[i].value[0]))
            i++;
        return i;
    };

    // Same namespace tracking as collectLambdaDecls, so a namespace-scoped function is
    // registered as `Ns::name` whether it was found in a .uhh or a compiled .hh.
    std::string curNS;
    int braceDepth = 0;
    std::string pendingNS;

    for (size_t i = 0; i < tokens.size(); i++) {
        if (tokens[i].type == TK::LBRACE) {
            braceDepth++;
            if (!pendingNS.empty() && braceDepth == 1) curNS = pendingNS;
            pendingNS.clear();
            continue;
        }
        if (tokens[i].type == TK::RBRACE) {
            if (braceDepth == 1) curNS.clear();
            if (braceDepth > 0) braceDepth--;
            continue;
        }
        if (tokens[i].type == TK::IDENT && tokens[i].value == "namespace") {
            size_t j = skipWS(i + 1);
            if (j < tokens.size() && tokens[j].type == TK::IDENT) {
                size_t jb = skipWS(j + 1);
                if (jb < tokens.size() && tokens[jb].type == TK::LBRACE)
                    pendingNS = tokens[j].value;
            }
            continue;
        }

        // Look for IDENT followed by LPAREN
        if (tokens[i].type != TK::IDENT) continue;
        std::string funcName = tokens[i].value;
        size_t j = skipWS(i + 1);
        if (j >= tokens.size() || tokens[j].type != TK::LPAREN) continue;
        j++;

        // Scan params for __Block_<name>
        int depth = 1;
        while (j < tokens.size() && depth > 0) {
            if (tokens[j].type == TK::LPAREN)  { depth++; j++; continue; }
            if (tokens[j].type == TK::RPAREN)  { depth--; j++; continue; }
            if (depth == 1 && tokens[j].type == TK::IDENT) {
                const std::string& v = tokens[j].value;
                if (v.size() > 8 && v.substr(0, 8) == "__Block_") {
                    std::string paramName = v.substr(8); // strip __Block_ prefix
                    std::string qualName =
                        curNS.empty() ? funcName : (curNS + "::" + funcName);
                    LambdaReg reg;
                    reg.lambdaParamName = paramName;
                    reg.calleeName      = qualName;
                    reg.retCType        = "void";
                    result[qualName + "::" + paramName] = reg;
                    if (curNS.empty()) {
                        result[paramName] = reg;
                        result[funcName]  = reg;
                    } else {
                        result[qualName] = reg;
                    }
                }
            }
            j++;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Classes
//
// `class Name { ... }` / `class Name<T> { ... }` is lowered at token level, after
// semicolon injection and before the main emitter, into an ordinary C++ class that
// the emitter then translates like any other code:
//   - members are public unless prefixed with `private`
//   - `constructor(...)` / `destructor()` become `Name(...)` / `~Name()`
//   - `constructor(this.x, this.y)` takes parameters of the fields' types and assigns them
//   - `init { }` blocks become a private `__uhc_init()` called first in every constructor
//   - a class whose constructors all take arguments still gets a default constructor
//     (`constructor() = delete` opts out)
//   - `object { }` members become static members (`Name.f()` → `Name::f()`)
//   - a class with a destructor and no copy constructor cannot be copied; it gets a
//     generated move constructor/assignment (the source of a move is zeroed, so the
//     destructor must accept an all-zero object)
//   - `toString()` feeds %T through a uhc_tostring overload
// Anywhere in a file, a parameter of class type `Name n` becomes `const Name& __uhc_p_n`
// and the body starts with `Name& n = const_cast<Name&>(__uhc_p_n)`: passed by
// reference like a self struct, and temporaries / literals still bind to it.
// ---------------------------------------------------------------------------

// Class names from every scanned .uhc / .uhh / .hh file (filled in main()).
static std::unordered_set<std::string> g_classes;
// Base classes of every class (real tokens of each base, access keywords dropped), from
// every scanned file: `super` in an out-of-line member needs the class's first base.
static std::unordered_map<std::string, std::vector<std::vector<Token>>> g_classBases;

namespace cls {

static bool isTrivia(const Token& t) {
    return isWSTok(t) || t.type == TK::LINE_COMMENT || t.type == TK::BLOCK_COMMENT;
}
static size_t nextReal(const std::vector<Token>& t, size_t i) {
    while (i < t.size() && isTrivia(t[i])) i++;
    return i;
}
static size_t prevReal(const std::vector<Token>& t, size_t i) {
    while (i-- > 0) if (!isTrivia(t[i])) return i;
    return SIZE_MAX;
}
static bool isOp(const Token& t, const char* v) { return t.type == TK::OTHER && t.value == v; }
static bool isIdent(const Token& t, const char* v) { return t.type == TK::IDENT && t.value == v; }

// Index of the token closing the bracket opened at `open` (`{`, `(` or `<`); t.size() if none.
static size_t matchClose(const std::vector<Token>& t, size_t open) {
    int depth = 0;
    bool angle = t[open].type == TK::OTHER;
    TK o = t[open].type, c = o == TK::LBRACE ? TK::RBRACE : TK::RPAREN;
    for (size_t k = open; k < t.size(); k++) {
        if (t[k].type == TK::END) break;
        if (angle) {
            if (isOp(t[k], "<")) depth++;
            else if (isOp(t[k], ">")) { if (--depth == 0) return k; }
            else if (t[k].type == TK::SEMICOLON || t[k].type == TK::LBRACE ||
                     t[k].type == TK::RBRACE) break;
        } else if (t[k].type == o) depth++;
        else if (t[k].type == c && --depth == 0) return k;
    }
    return t.size();
}

struct Head {
    std::string name;
    size_t nameIdx  = 0;
    size_t tplOpen  = SIZE_MAX, tplClose = SIZE_MAX;
    size_t bodyOpen = 0;
    size_t basesColon = SIZE_MAX;                  // `:` of `class Name : Base, Other<T>`
    std::vector<std::pair<size_t, size_t>> bases;  // token range of each base
};

// `class Name {` or `class Name<...> {`; not `enum class`, `template<class T>`, `friend class`.
static bool parseHead(const std::vector<Token>& t, size_t i, Head& h) {
    if (!isIdent(t[i], "class")) return false;
    size_t p = prevReal(t, i);
    if (p != SIZE_MAX && (isIdent(t[p], "enum") || isIdent(t[p], "friend") ||
                          isOp(t[p], "<") || isOp(t[p], ","))) return false;
    size_t n = nextReal(t, i + 1);
    if (n >= t.size() || t[n].type != TK::IDENT) return false;
    h.name = t[n].value;
    h.nameIdx = n;
    size_t k = nextReal(t, n + 1);
    if (k < t.size() && isOp(t[k], "<")) {
        size_t c = matchClose(t, k);
        if (c >= t.size()) return false;
        h.tplOpen = k; h.tplClose = c;
        k = nextReal(t, c + 1);
    }
    if (k < t.size() && isOp(t[k], ":")) {
        // Base list up to the body's `{`, split at top-level commas
        size_t b = k + 1, j = b;
        int ang = 0;
        for (; j < t.size(); j++) {
            if (t[j].type == TK::END || t[j].type == TK::SEMICOLON || t[j].type == TK::RBRACE ||
                t[j].type == TK::LPAREN) return false;
            if (isOp(t[j], "<")) ang++;
            else if (isOp(t[j], ">")) ang--;
            else if (isOp(t[j], ">>")) ang -= 2;
            else if (ang == 0 && t[j].type == TK::LBRACE) break;
            else if (ang == 0 && isOp(t[j], ",")) { h.bases.push_back({b, j}); b = j + 1; }
        }
        if (j >= t.size()) return false;
        h.bases.push_back({b, j});
        h.basesColon = k;
        k = j;
    }
    if (k >= t.size() || t[k].type != TK::LBRACE) return false;
    h.bodyOpen = k;
    return true;
}

static const std::unordered_set<std::string> ACCESS_KW = {"public", "private", "protected", "virtual"};

// Real tokens of each base of h, without access keywords.
static std::vector<std::vector<Token>> baseTokens(const std::vector<Token>& t, const Head& h) {
    std::vector<std::vector<Token>> out;
    for (auto& [b, e] : h.bases) {
        std::vector<Token> v;
        for (size_t k = b; k < e; k++)
            if (!isTrivia(t[k]) && !(t[k].type == TK::IDENT && ACCESS_KW.count(t[k].value) && v.empty()))
                v.push_back(t[k]);
        if (!v.empty()) out.push_back(v);
    }
    return out;
}

// Pass 0: `super` inside a class with bases (its body, or an out-of-line `Name.member`
// definition) → its first base: `super.f(x)` → `Base::f(x)`, `: super(x)` → `: Base(x)`.
static std::vector<Token> lowerSuper(const std::vector<Token>& t) {
    bool any = false;
    for (auto& x : t) if (x.type == TK::IDENT && x.value == "super") { any = true; break; }
    if (!any) return t;
    std::unordered_map<std::string, std::vector<std::vector<Token>>> bases = g_classBases;
    for (size_t i = 0; i < t.size(); i++) {
        Head h;
        if (parseHead(t, i, h) && !h.bases.empty()) bases[h.name] = baseTokens(t, h);
    }
    // Ranges [b, e) where `super` means a class's base
    std::vector<std::tuple<size_t, size_t, std::string>> ranges;
    for (size_t i = 0; i < t.size(); i++) {
        Head h;
        if (parseHead(t, i, h)) {
            if (!h.bases.empty()) ranges.push_back({h.bodyOpen, matchClose(t, h.bodyOpen), h.name});
            continue;
        }
        // `Name . member (...) [: init] {` outside a class body
        if (t[i].type != TK::IDENT || !bases.count(t[i].value)) continue;
        size_t d = nextReal(t, i + 1);
        if (d >= t.size() || t[d].type != TK::DOT) continue;
        size_t m = nextReal(t, d + 1);
        size_t lp = m < t.size() ? nextReal(t, m + 1) : t.size();
        if (lp >= t.size() || t[lp].type != TK::LPAREN) continue;
        size_t rp = matchClose(t, lp);
        for (size_t j = rp + 1; j < t.size(); j++) {
            if (t[j].type == TK::SEMICOLON || t[j].type == TK::RBRACE) break;
            if (t[j].type == TK::LBRACE) {
                ranges.push_back({rp + 1, matchClose(t, j), t[i].value});
                break;
            }
        }
    }
    std::vector<Token> o;
    o.reserve(t.size());
    for (size_t i = 0; i < t.size(); i++) {
        const Token& x = t[i];
        if (x.type == TK::IDENT && x.value == "super") {
            const std::string* cls = nullptr;
            for (auto& [b, e, n] : ranges) if (i > b && i < e) cls = &n; // innermost wins
            size_t n = nextReal(t, i + 1);
            if (cls && n < t.size() && (t[n].type == TK::DOT || t[n].type == TK::LPAREN)) {
                for (auto bt : bases[*cls].front()) { bt.line = x.line; o.push_back(bt); }
                if (t[n].type == TK::DOT) { o.push_back({TK::SCOPE, "::", x.line}); i = n; }
                continue;
            }
        }
        o.push_back(x);
    }
    return o;
}

static bool isClassName(const std::string& n, const std::unordered_set<std::string>& local) {
    return g_classes.count(n) || local.count(n);
}

// Split [b, e) at commas that are not nested in () <> {} [].
static std::vector<std::pair<size_t, size_t>> splitTop(const std::vector<Token>& t, size_t b, size_t e) {
    std::vector<std::pair<size_t, size_t>> parts;
    int depth = 0;
    size_t s = b;
    for (size_t k = b; k < e; k++) {
        const Token& x = t[k];
        if (x.type == TK::LPAREN || x.type == TK::LBRACE || isOp(x, "<") || isOp(x, "[")) depth++;
        else if (x.type == TK::RPAREN || x.type == TK::RBRACE || isOp(x, ">") || isOp(x, "]")) depth--;
        else if (depth == 0 && isOp(x, ",")) { parts.push_back({s, k}); s = k + 1; }
    }
    if (s < e || !parts.empty()) parts.push_back({s, e});
    return parts;
}

static std::vector<size_t> realIn(const std::vector<Token>& t, size_t b, size_t e) {
    std::vector<size_t> r;
    for (size_t k = b; k < e; k++) if (!isTrivia(t[k])) r.push_back(k);
    return r;
}

struct Emitter {
    std::vector<Token>& o;
    int line = 1;
    void tok(TK type, const std::string& v) { o.push_back({type, v, line}); }
    void id(const std::string& v)  { tok(TK::IDENT, v); }
    void op(const std::string& v)  { tok(TK::OTHER, v); }
    void sp()                      { tok(TK::OTHER, " "); }
    // Verbatim C++ text; must not start with whitespace (the emitter would treat it as such).
    void raw(const std::string& v) { tok(TK::OTHER, v); }
    void copy(const std::vector<Token>& t, size_t b, size_t e) {
        for (size_t k = b; k < e; k++) o.push_back(t[k]);
    }
    // Drop [b, e) but keep its line breaks so the following lines keep their numbers.
    void keepLines(const std::vector<Token>& t, size_t b, size_t e) {
        std::string nl;
        for (size_t k = b; k < e; k++)
            for (char ch : t[k].value)
                if (ch == '\n' && t[k].type != TK::STRING && t[k].type != TK::CHAR_LIT) nl += '\n';
        if (!nl.empty()) o.push_back({TK::OTHER, nl, line});
    }
    void initCall() { id("__uhc_init"); tok(TK::LPAREN, "("); tok(TK::RPAREN, ")"); tok(TK::SEMICOLON, ";"); }
};

struct Field {
    std::string name;
    bool isArray     = false;
    bool isClassType = false;
    std::vector<Token> type;
    std::vector<std::vector<std::string>> conds; // enclosing #if chains in the class body
};

enum class MK { Field, Method, Ctor, Dtor, Init, Object, Directive };

struct Member {
    MK     kind;
    bool   priv;
    size_t b, f, e; // f = first real token after `private` / `override` / `open` / `abstract`
    bool   over = false, open = false, abstr = false;
};

// Members of a class body / object block in [b, e): each ends at a `;` or at the `}`
// closing its body (plus a following `;`).
static std::vector<Member> splitMembers(const std::vector<Token>& t, size_t b, size_t e) {
    std::vector<Member> ms;
    size_t k = b;
    while (k < e) {
        if (isTrivia(t[k])) { k++; continue; }
        if (t[k].type == TK::PREPROCESSOR) { // #if / #else / #endif / ... between members
            ms.push_back({MK::Directive, false, k, k, k + 1});
            k++;
            continue;
        }
        size_t start = k, end = e;
        int depth = 0;
        for (size_t j = k; j < e; j++) {
            TK ty = t[j].type;
            if (ty == TK::LPAREN || ty == TK::LBRACE) depth++;
            else if (ty == TK::RPAREN) depth--;
            else if (ty == TK::RBRACE) {
                if (--depth == 0) {
                    size_t n = nextReal(t, j + 1);
                    end = (n < e && t[n].type == TK::SEMICOLON) ? n + 1 : j + 1;
                    break;
                }
            } else if (ty == TK::SEMICOLON && depth == 0) { end = j + 1; break; }
        }
        Member m;
        m.b = start; m.e = end; m.priv = false; m.f = start;
        // Prefixes, in any order. `open` / `override` / `abstract` are modifiers only when an
        // identifier follows (a field may be called `open`).
        while (m.f < end) {
            size_t nx = nextReal(t, m.f + 1);
            bool identNext = nx < end && t[nx].type == TK::IDENT;
            if (isIdent(t[m.f], "private")) m.priv = true;
            else if (isIdent(t[m.f], "override") && identNext) m.over = true;
            else if (isIdent(t[m.f], "open") && identNext) m.open = true;
            else if (isIdent(t[m.f], "virtual") && identNext) m.open = true;
            else if (isIdent(t[m.f], "abstract") && identNext) m.abstr = true;
            else break;
            m.f = nx;
        }
        size_t n = nextReal(t, m.f + 1);
        bool nParen = n < e && t[n].type == TK::LPAREN;
        bool nBrace = n < e && t[n].type == TK::LBRACE;
        if (isIdent(t[m.f], "constructor") && nParen)      m.kind = MK::Ctor;
        else if (isIdent(t[m.f], "destructor") && nParen)  m.kind = MK::Dtor;
        else if (isIdent(t[m.f], "init") && nBrace)        m.kind = MK::Init;
        else if (isIdent(t[m.f], "object") && nBrace)      m.kind = MK::Object;
        else {
            m.kind = MK::Field;
            int ang = 0; // `template<U64 N = 16>`: an `=` inside <...> is not an initializer
            for (size_t j = m.f; j < end; j++) {
                // `operator==(` / `operator+=(`: the `=` is part of the name
                if (isIdent(t[j], "operator")) { m.kind = MK::Method; break; }
                if (isOp(t[j], "<")) { ang++; continue; }
                if (isOp(t[j], ">")) { if (ang) ang--; continue; }
                if (ang == 0 && (isOp(t[j], "=") || t[j].type == TK::LBRACE ||
                                 t[j].type == TK::SEMICOLON)) break;
                if (t[j].type == TK::LPAREN) { m.kind = MK::Method; break; }
            }
        }
        ms.push_back(m);
        k = end;
    }
    return ms;
}

static bool parseField(const std::vector<Token>& t, const Member& m, Field& f,
                       const std::unordered_set<std::string>& local) {
    if (isIdent(t[m.f], "static") || isIdent(t[m.f], "typedef") || isIdent(t[m.f], "using"))
        return false;
    size_t term = m.e;
    int depth = 0;
    for (size_t j = m.f; j < m.e; j++) {
        if (isOp(t[j], "<")) depth++;
        else if (isOp(t[j], ">")) depth--;
        else if (depth == 0 && (isOp(t[j], "=") || isOp(t[j], "[") || isOp(t[j], ",") ||
                                isOp(t[j], ":") || t[j].type == TK::LBRACE ||
                                t[j].type == TK::SEMICOLON)) { term = j; break; }
    }
    size_t n = prevReal(t, term);
    if (n == SIZE_MAX || n <= m.f || t[n].type != TK::IDENT) return false;
    f.name    = t[n].value;
    f.isArray = term < m.e && isOp(t[term], "[");
    f.type.assign(t.begin() + m.f, t.begin() + n);
    while (!f.type.empty() && isTrivia(f.type.back())) f.type.pop_back();
    for (auto& x : f.type)
        if (x.type == TK::IDENT && x.value != "const" && x.value != "volatile") {
            f.isClassType = isClassName(x.value, local);
            break;
        }
    // `Node<T>* head` / `List<T>& ref`: a pointer or reference, not a class object, so
    // the generated move zeroes it in the source.
    if (f.isClassType) {
        int ang = 0;
        for (auto& x : f.type) {
            if (isOp(x, "<")) ang++;
            else if (isOp(x, ">")) { if (ang) ang--; }
            else if (isOp(x, ">>")) ang = ang > 2 ? ang - 2 : 0;
            else if (ang == 0 && x.type == TK::OTHER &&
                     x.value.find_first_of("*&") != std::string::npos) {
                f.isClassType = false;
                break;
            }
        }
    }
    return true;
}

// Name of a method: the identifier before its first `(`.
static std::string methodName(const std::vector<Token>& t, const Member& m) {
    for (size_t j = m.f; j < m.e; j++)
        if (t[j].type == TK::LPAREN) {
            size_t p = prevReal(t, j);
            return (p != SIZE_MAX && t[p].type == TK::IDENT) ? t[p].value : "";
        }
    return "";
}

static std::string cppType(const std::string& v) {
    auto it = TYPE_MAP.find(v);
    return it != TYPE_MAP.end() ? it->second : v;
}

// `#if` chains around a field, as text: opening lines and the matching #endifs.
static std::string condOpen(const Field& f) {
    std::string s;
    for (auto& chain : f.conds) for (auto& line : chain) s += "\n" + line;
    return s.empty() ? s : s + "\n";
}
static std::string condClose(const Field& f) {
    std::string s;
    for (size_t c = 0; c < f.conds.size(); c++) s += "\n#endif";
    return s.empty() ? s : s + "\n";
}

// Copy, move and assignment members for a class with a destructor. A field under #if
// (platform handle) is moved in the body, wrapped in the same conditions.
static std::string specialMembers(const std::string& N, const std::vector<Field>& fields,
                                  bool userCopy) {
    std::string s;
    if (!userCopy)
        s += N + "(const " + N + "&) = delete; " + N + "& operator=(const " + N + "&) = delete; ";
    else
        s += N + "& operator=(const " + N + "& __o) { if (this != &__o) { " + N +
             " __t(__o); *this = static_cast<" + N + "&&>(__t); } return *this; } ";
    s += N + "(" + N + "&& __o) noexcept";
    const char* sep = " : ";
    for (auto& f : fields) {
        if (f.isArray || !f.conds.empty()) continue;
        s += sep + f.name + "(static_cast<decltype(" + f.name + ")&&>(__o." + f.name + "))";
        sep = ", ";
    }
    s += " {";
    for (auto& f : fields) {
        std::string body;
        if (f.isArray)
            body += " __builtin_memcpy(" + f.name + ", __o." + f.name + ", sizeof(" + f.name + "));";
        else if (!f.conds.empty())
            body += " " + f.name + " = static_cast<decltype(" + f.name + ")&&>(__o." + f.name + ");";
        if (!f.isArray && !f.isClassType)
            body += " __o." + f.name + " = decltype(" + f.name + "){};";
        if (!body.empty()) s += condOpen(f) + body + condClose(f);
    }
    s += " } ";
    s += N + "& operator=(" + N + "&& __o) noexcept { if (this != &__o) {";
    for (auto& f : fields) {
        const std::string& n = f.name;
        s += condOpen(f);
        if (f.isArray)
            s += " { unsigned char __t[sizeof(" + n + ")]; __builtin_memcpy(__t, " + n + ", sizeof(" + n +
                 ")); __builtin_memcpy(" + n + ", __o." + n + ", sizeof(" + n + ")); __builtin_memcpy(__o." +
                 n + ", __t, sizeof(" + n + ")); }";
        else
            s += " { auto __t = static_cast<decltype(" + n + ")&&>(" + n + "); " + n +
                 " = static_cast<decltype(" + n + ")&&>(__o." + n + "); __o." + n +
                 " = static_cast<decltype(" + n + ")&&>(__t); }";
        s += condClose(f);
    }
    s += " } return *this; }";
    return s;
}

// Body has C++ access labels (`public:`): a hand-written C++ class, left alone.
static bool hasAccessLabels(const std::vector<Token>& t, size_t b, size_t e) {
    int depth = 0;
    for (size_t k = b; k < e; k++) {
        if (t[k].type == TK::LBRACE) depth++;
        else if (t[k].type == TK::RBRACE) depth--;
        else if (depth == 0 && t[k].type == TK::IDENT &&
                 (t[k].value == "public" || t[k].value == "private" || t[k].value == "protected")) {
            size_t n = nextReal(t, k + 1);
            if (n < e && isOp(t[n], ":")) return true;
        }
    }
    return false;
}

// Pass 1: class bodies.
static std::vector<Token> lowerBodies(const std::vector<Token>& t, std::unordered_set<std::string>& local) {
    std::vector<Token> o;
    o.reserve(t.size() + 64);
    Emitter em{o};
    for (size_t i = 0; i < t.size();) {
        Head h;
        size_t close = 0;
        if (!parseHead(t, i, h) || (close = matchClose(t, h.bodyOpen)) >= t.size() ||
            hasAccessLabels(t, h.bodyOpen + 1, close)) {
            o.push_back(t[i]); i++;
            continue;
        }
        local.insert(h.name);
        const std::string& N = h.name;
        em.line = t[i].line;

        // template<typename T, U64 N> header from `class Name<T, U64 N>`
        std::string tplDecl, tplArgs;
        bool isTemplate = h.tplOpen != SIZE_MAX;
        if (isTemplate) {
            em.id("template"); em.op("<");
            auto parts = splitTop(t, h.tplOpen + 1, h.tplClose);
            for (size_t pi = 0; pi < parts.size(); pi++) {
                auto r = realIn(t, parts[pi].first, parts[pi].second);
                if (r.empty()) continue;
                if (pi > 0) { em.op(","); em.sp(); tplDecl += ", "; tplArgs += ", "; }
                if (r.size() == 1 && t[r[0]].type == TK::IDENT) {
                    em.id("typename"); em.sp(); em.id(t[r[0]].value);
                    tplDecl += "typename " + t[r[0]].value;
                } else {
                    for (size_t k = 0; k < r.size(); k++) {
                        if (k > 0) em.sp();
                        o.push_back(t[r[k]]);
                        tplDecl += (k > 0 ? " " : "") + cppType(t[r[k]].value);
                    }
                }
                tplArgs += t[r.back()].value;
            }
            em.op(">"); em.sp();
        } else if (size_t p = prevReal(t, i); p != SIZE_MAX && isOp(t[p], ">")) {
            // C++ form `template<typename T, U64 N = 16> class Name`: the header is already
            // copied; read it back for the uhc_tostring overload (defaults dropped).
            size_t open = SIZE_MAX;
            int depth = 0;
            for (size_t k = p + 1; k-- > 0;) {
                if (isOp(t[k], ">")) depth++;
                else if (isOp(t[k], ">>")) depth += 2;
                else if (isOp(t[k], "<") && --depth == 0) { open = k; break; }
            }
            size_t kw = open == SIZE_MAX ? SIZE_MAX : prevReal(t, open);
            if (kw != SIZE_MAX && isIdent(t[kw], "template")) {
                auto parts = splitTop(t, open + 1, p);
                for (size_t pi = 0; pi < parts.size(); pi++) {
                    auto r = realIn(t, parts[pi].first, parts[pi].second);
                    size_t end = 0;
                    while (end < r.size() && !isOp(t[r[end]], "=")) end++;
                    if (end == 0) continue;
                    if (!tplDecl.empty()) { tplDecl += ", "; tplArgs += ", "; }
                    for (size_t k = 0; k < end; k++)
                        tplDecl += (k > 0 ? " " : "") + cppType(t[r[k]].value);
                    tplArgs += t[r[end - 1]].value;
                    if (end >= 2 && isOp(t[r[end - 2]], "...")) tplArgs += "...";
                }
                isTemplate = true;
            }
        }
        em.copy(t, i, h.nameIdx + 1);              // `class Name`
        em.keepLines(t, h.nameIdx + 1, h.bodyOpen);
        auto bases = baseTokens(t, h);
        if (!bases.empty()) g_classBases[N] = bases;
        for (size_t bi = 0; bi < h.bases.size(); bi++) {
            // `: Base, Other<T>` → `: public Base, public Other<T>` (an explicit access kept)
            em.sp(); em.op(bi == 0 ? ":" : ",");
            auto r = realIn(t, h.bases[bi].first, h.bases[bi].second);
            if (r.empty() || !(t[r[0]].type == TK::IDENT && ACCESS_KW.count(t[r[0]].value))) {
                em.sp(); em.id("public");
            }
            for (size_t x : r) { em.sp(); o.push_back(t[x]); }
        }
        em.sp();
        o.push_back(t[h.bodyOpen]);
        em.id("public"); em.op(":");

        auto members = splitMembers(t, h.bodyOpen + 1, close);

        std::vector<Field> fields;
        bool hasDtor = false, hasToString = false, userCopy = false, hasDefaultCtor = false;
        int  ctorCount = 0;
        bool polymorphic = false; // has open / abstract members: its destructor is virtual
        for (auto& m : members) if (m.open || m.abstr) polymorphic = true;
        std::vector<std::pair<size_t, size_t>> inits; // body ranges of init blocks
        std::vector<std::vector<std::string>> conds;   // #if chains open at this member
        for (auto& m : members) {
            if (m.kind == MK::Directive) {
                const std::string& v = t[m.f].value;
                size_t a = v.find_first_not_of("# \t");
                std::string w = a == std::string::npos ? "" : v.substr(a, v.find_first_of(" \t(", a) - a);
                if (w == "if" || w == "ifdef" || w == "ifndef") conds.push_back({v});
                else if ((w == "elif" || w == "else") && !conds.empty()) conds.back().push_back(v);
                else if (w == "endif" && !conds.empty()) conds.pop_back();
            } else if (m.kind == MK::Field) {
                Field f;
                if (parseField(t, m, f, local)) { f.conds = conds; fields.push_back(f); }
            } else if (m.kind == MK::Dtor) hasDtor = true;
            else if (m.kind == MK::Ctor) {
                ctorCount++;
                // zero-argument: no parameters, or every parameter has a default value
                size_t lp = nextReal(t, m.f + 1);
                size_t rp = matchClose(t, lp);
                bool zeroArg = true;
                for (auto& [pb, pe] : splitTop(t, lp + 1, rp)) {
                    bool hasValue = false;
                    for (size_t x = pb; x < pe; x++) if (isOp(t[x], "=")) { hasValue = true; break; }
                    if (!hasValue && !realIn(t, pb, pe).empty()) { zeroArg = false; break; }
                }
                if (zeroArg) hasDefaultCtor = true;
            }
            else if (m.kind == MK::Method && methodName(t, m) == "toString") hasToString = true;
        }
        auto findField = [&](const std::string& n) -> const Field* {
            for (auto& f : fields) if (f.name == n) return &f;
            return nullptr;
        };

        int curPriv = 0; // 0 public, 1 private, -1 unknown (after a directive)
        auto access = [&](bool priv) {
            if ((int)priv == curPriv) return;
            em.id(priv ? "private" : "public"); em.op(":"); em.sp();
            curPriv = priv;
        };

        size_t k = h.bodyOpen + 1;
        for (auto& m : members) {
            em.copy(t, k, m.b);                       // trivia between members
            k = m.e;
            em.line = t[m.f].line;
            switch (m.kind) {
            case MK::Directive:
                em.copy(t, m.b, m.e);
                curPriv = -1; // each #if branch states its own access
                break;
            case MK::Field:
                access(m.priv);
                em.copy(t, m.f, m.e);
                break;
            case MK::Method: {
                access(m.priv);
                if (!m.over && !m.open && !m.abstr) { em.copy(t, m.f, m.e); break; }
                // open → virtual; override → `) override`; abstract → virtual ... = 0;
                if (m.open || m.abstr) { em.id("virtual"); em.sp(); }
                size_t lp = SIZE_MAX;
                for (size_t j = m.f; j < m.e; j++) {
                    if (isIdent(t[j], "operator")) { // `operator()(...)`: skip the name's ()
                        size_t a = nextReal(t, j + 1);
                        if (a < m.e && t[a].type == TK::LPAREN) j = matchClose(t, a);
                        continue;
                    }
                    if (t[j].type == TK::LPAREN) { lp = j; break; }
                }
                size_t rp = lp == SIZE_MAX ? SIZE_MAX : matchClose(t, lp);
                if (rp >= m.e) { em.copy(t, m.f, m.e); break; }
                size_t after = rp + 1; // past trailing `const` / `noexcept`
                for (size_t j = nextReal(t, rp + 1); j < m.e && (isIdent(t[j], "const") ||
                         isIdent(t[j], "noexcept")); j = nextReal(t, j + 1))
                    after = j + 1;
                em.copy(t, m.f, after);
                if (m.over) { em.sp(); em.id("override"); }
                if (m.abstr) {
                    em.sp(); em.op("="); em.sp(); em.tok(TK::NUMBER, "0"); em.tok(TK::SEMICOLON, ";");
                    em.keepLines(t, after, m.e);
                } else {
                    em.copy(t, after, m.e);
                }
                break;
            }
            case MK::Dtor:
                access(m.priv);
                if (m.open || polymorphic) { em.id("virtual"); em.sp(); }
                em.op("~"); em.id(N);
                em.copy(t, nextReal(t, m.f + 1), m.e);
                break;
            case MK::Init: {
                size_t lb = nextReal(t, m.f + 1);
                size_t rb = matchClose(t, lb);
                inits.push_back({lb + 1, rb});
                em.keepLines(t, m.b, m.e);
                break;
            }
            case MK::Object: {
                size_t lb = nextReal(t, m.f + 1);
                size_t rb = matchClose(t, lb);
                em.keepLines(t, m.b, lb + 1);
                size_t kk = lb + 1;
                for (auto& sm : splitMembers(t, lb + 1, rb)) {
                    em.copy(t, kk, sm.b);
                    kk = sm.e;
                    em.line = t[sm.f].line;
                    if (sm.kind == MK::Directive) { em.copy(t, sm.b, sm.e); curPriv = -1; continue; }
                    access(sm.priv);
                    em.id("static"); em.sp();
                    if (sm.kind == MK::Field) { em.id("inline"); em.sp(); }
                    em.copy(t, sm.f, sm.e);
                }
                em.copy(t, kk, rb);
                em.keepLines(t, rb, m.e);
                break;
            }
            case MK::Ctor: {
                access(m.priv);
                size_t lp = nextReal(t, m.f + 1);
                size_t rp = matchClose(t, lp);
                em.id(N);
                o.push_back(t[lp]);
                std::vector<std::string> shorthand;
                auto parts = splitTop(t, lp + 1, rp);
                for (size_t pi = 0; pi < parts.size(); pi++) {
                    if (pi > 0) em.op(",");
                    auto r = realIn(t, parts[pi].first, parts[pi].second);
                    const Field* f = nullptr;
                    if (r.size() == 3 && isIdent(t[r[0]], "this") && t[r[1]].type == TK::DOT &&
                        t[r[2]].type == TK::IDENT && (f = findField(t[r[2]].value))) {
                        if (pi > 0) em.sp();
                        for (auto& x : f->type) { Token c = x; c.line = em.line; o.push_back(c); }
                        em.sp(); em.id(f->name);
                        shorthand.push_back(f->name);
                    } else {
                        em.copy(t, parts[pi].first, parts[pi].second);
                    }
                    if (parts.size() == 1 && r.size() >= 2) {
                        size_t ti = isIdent(t[r[0]], "const") ? 1 : 0;
                        if (ti < r.size() && isIdent(t[r[ti]], N.c_str())) userCopy = true;
                        for (size_t x : r) if (isOp(t[x], "*") || isOp(t[x], "&")) userCopy = false;
                    }
                }
                o.push_back(t[rp]);
                // Body: first `{` after the parameter list; none → declaration only.
                size_t body = SIZE_MAX;
                for (size_t j = rp + 1; j < m.e; j++) {
                    if (t[j].type == TK::LBRACE) { body = j; break; }
                    if (t[j].type == TK::SEMICOLON) break;
                }
                // `constructor(...) : Base(x), y(1)`: the user's initializer list
                // (super already lowered to the base) comes first, then the shorthand.
                size_t initColon = SIZE_MAX;
                {
                    size_t c = nextReal(t, rp + 1);
                    if (c < m.e && isOp(t[c], ":")) initColon = c;
                }
                size_t initEnd = body != SIZE_MAX ? body : m.e;
                if (initColon != SIZE_MAX && body == SIZE_MAX) {
                    while (initEnd > initColon && (isTrivia(t[initEnd - 1]) ||
                           t[initEnd - 1].type == TK::SEMICOLON)) initEnd--;
                }
                auto memInit = [&]() {
                    bool first = true;
                    if (initColon != SIZE_MAX) {
                        em.sp(); em.op(":");
                        em.copy(t, initColon + 1, initEnd);
                        first = false;
                    }
                    for (size_t si = 0; si < shorthand.size(); si++) {
                        em.sp(); em.op(first ? ":" : ",");
                        first = false;
                        em.sp(); em.id(shorthand[si]);
                        em.tok(TK::LPAREN, "("); em.id(shorthand[si]); em.tok(TK::RPAREN, ")");
                    }
                };
                if (initColon != SIZE_MAX && body == SIZE_MAX) {
                    // Initializer list without a body: give it one
                    memInit();
                    em.sp(); em.tok(TK::LBRACE, "{"); em.sp(); em.initCall(); em.sp();
                    em.tok(TK::RBRACE, "}");
                    em.keepLines(t, initEnd, m.e);
                } else if (body != SIZE_MAX) {
                    memInit();
                    em.copy(t, initColon != SIZE_MAX ? body : rp + 1, body + 1);
                    em.initCall();
                    em.copy(t, body + 1, m.e);
                } else if (!shorthand.empty()) {
                    memInit();
                    em.sp(); em.tok(TK::LBRACE, "{"); em.sp(); em.initCall(); em.sp();
                    em.tok(TK::RBRACE, "}");
                    em.keepLines(t, rp + 1, m.e);
                } else {
                    em.copy(t, rp + 1, m.e);
                }
                break;
            }
            }
        }
        em.copy(t, k, close);
        em.line = t[close].line;

        // init blocks → private __uhc_init(), called first by every constructor
        em.sp(); access(true);
        em.id("void"); em.sp(); em.id("__uhc_init");
        em.tok(TK::LPAREN, "("); em.tok(TK::RPAREN, ")"); em.sp(); em.tok(TK::LBRACE, "{");
        for (auto& [b, e] : inits) em.copy(t, b, e);
        em.tok(TK::RBRACE, "}"); em.sp();
        access(false);
        if (!bases.empty()) {
            // Derived class: no generated default constructor (the base may have none);
            // write `constructor()` to get one.
        } else if (ctorCount == 0 && (!inits.empty() || hasDtor)) {
            em.raw(N + "() { __uhc_init(); }"); em.sp();
        } else if (ctorCount > 0 && !hasDefaultCtor) {
            // Declaring any constructor drops C++'s implicit default one: put it back.
            // `= default` turns into a deleted constructor when a member cannot be
            // default-constructed, so it only fails where `Name x` is actually written.
            em.raw(inits.empty() ? N + "() = default;" : N + "() { __uhc_init(); }"); em.sp();
        }
        if (polymorphic && !hasDtor && bases.empty()) {
            em.raw("virtual ~" + N + "() = default;"); em.sp();
        }
        if (hasDtor && !bases.empty()) {
            // Derived class: moving is the base's business; just make copying explicit
            if (!userCopy) {
                em.raw(N + "(const " + N + "&) = delete; " + N + "& operator=(const " + N + "&) = delete;");
                em.sp();
            }
        } else if (hasDtor) { em.raw(specialMembers(N, fields, userCopy)); em.sp(); }
        o.push_back(t[close]);

        i = close + 1;
        size_t n = nextReal(t, i);
        if (n < t.size() && t[n].type == TK::SEMICOLON) { em.copy(t, i, n + 1); i = n + 1; }
        else em.tok(TK::SEMICOLON, ";");

        if (hasToString) {
            em.sp();
            if (!isTemplate)
                em.raw("inline const char* uhc_tostring(const " + N + "& __v) { return const_cast<" +
                       N + "&>(__v).toString(); }");
            else
                em.raw("template<" + tplDecl + "> inline const char* uhc_tostring(const " + N + "<" +
                       tplArgs + ">& __v) { return const_cast<" + N + "<" + tplArgs +
                       ">&>(__v).toString(); }");
        }
    }
    return o;
}

// Pass 2: `this.x` → `this->x`; `Name.x` / `Name<T>.x` → `Name::x`;
// out-of-line `Name.constructor(...) {` / `Name.destructor()` → `Name::Name(...) { __uhc_init();`
// / `Name::~Name()`.
static std::vector<Token> lowerRefs(const std::vector<Token>& t, const std::unordered_set<std::string>& local) {
    std::vector<Token> o;
    o.reserve(t.size() + 16);
    Emitter em{o};
    size_t initAfter = SIZE_MAX; // index of the `{` of an out-of-line constructor
    for (size_t i = 0; i < t.size();) {
        const Token& x = t[i];
        em.line = x.line;
        if (i == initAfter) { o.push_back(x); em.initCall(); i++; continue; }
        if (isIdent(x, "this")) {
            size_t n = nextReal(t, i + 1);
            if (n < t.size() && t[n].type == TK::DOT) {
                o.push_back(x); em.op("-"); em.op(">");
                i = n + 1;
                continue;
            }
        }
        if (x.type == TK::IDENT && isClassName(x.value, local)) {
            size_t p = prevReal(t, i);
            bool member = p != SIZE_MAX && (t[p].type == TK::DOT || t[p].type == TK::SCOPE ||
                                            isIdent(t[p], "class") ||
                                            (isOp(t[p], ">") && p > 0 && isOp(t[p - 1], "-")));
            size_t dot = SIZE_MAX;
            if (!member) {
                size_t n = nextReal(t, i + 1);
                if (n < t.size() && t[n].type == TK::DOT) dot = n;
                else if (n < t.size() && isOp(t[n], "<")) {
                    size_t c = matchClose(t, n);
                    size_t a = c < t.size() ? nextReal(t, c + 1) : t.size();
                    if (a < t.size() && t[a].type == TK::DOT) dot = a;
                }
            }
            size_t m = dot != SIZE_MAX ? nextReal(t, dot + 1) : t.size();
            if (m < t.size() && t[m].type == TK::IDENT) {
                em.copy(t, i, dot);
                em.tok(TK::SCOPE, "::");
                if (t[m].value == "constructor" || t[m].value == "destructor") {
                    if (t[m].value == "destructor") em.op("~");
                    else {
                        size_t lp = nextReal(t, m + 1);
                        size_t rp = (lp < t.size() && t[lp].type == TK::LPAREN) ? matchClose(t, lp) : t.size();
                        for (size_t j = rp + 1; j < t.size(); j++) {
                            if (t[j].type == TK::LBRACE) { initAfter = j; break; }
                            if (t[j].type == TK::SEMICOLON) break;
                        }
                    }
                    em.id(x.value);
                    i = m + 1;
                } else {
                    i = dot + 1;
                }
                continue;
            }
        }
        o.push_back(x);
        i++;
    }
    return o;
}

// Pass 3: class-typed parameters `Name n` → `const Name& __uhc_p_n` + reference prelude.
static std::vector<Token> lowerParams(const std::vector<Token>& t, const std::unordered_set<std::string>& local) {
    std::vector<Token> o;
    o.reserve(t.size() + 16);
    Emitter em{o};
    for (size_t i = 0; i < t.size();) {
        if (t[i].type != TK::LPAREN) { o.push_back(t[i]); i++; continue; }
        size_t p = prevReal(t, i);
        size_t close = matchClose(t, i);
        if (close >= t.size() ||
            (p != SIZE_MAX && t[p].type == TK::IDENT &&
             (CONTROL_FLOW_KW.count(t[p].value) || t[p].value == "catch"))) {
            o.push_back(t[i]); i++; continue;
        }
        struct P { size_t b, e, typeB, typeE, name; bool isConst; };
        std::vector<P> ps;
        auto parts = splitTop(t, i + 1, close);
        bool any = false;
        for (auto& [b, e] : parts) {
            auto r = realIn(t, b, e);
            P pp{b, e, 0, 0, SIZE_MAX, false};
            size_t ri = 0;
            if (ri < r.size() && isIdent(t[r[ri]], "const")) { pp.isConst = true; ri++; }
            if (ri < r.size() && t[r[ri]].type == TK::IDENT && isClassName(t[r[ri]].value, local)) {
                pp.typeB = r[ri];
                pp.typeE = r[ri] + 1;
                ri++;
                if (ri < r.size() && isOp(t[r[ri]], "<")) {
                    size_t c = matchClose(t, r[ri]);
                    if (c >= e) { ps.push_back(pp); continue; }
                    pp.typeE = c + 1;
                    while (ri < r.size() && r[ri] <= c) ri++;
                }
                if (ri < r.size() && t[r[ri]].type == TK::IDENT &&
                    (ri + 1 == r.size() || isOp(t[r[ri + 1]], "="))) {
                    pp.name = r[ri];
                    any = true;
                }
            }
            ps.push_back(pp);
        }
        if (!any) { o.push_back(t[i]); i++; continue; }

        // Definition (body follows, maybe after qualifiers / a member-initializer list)?
        size_t body = SIZE_MAX;
        for (size_t j = nextReal(t, close + 1); j < t.size(); j = nextReal(t, j + 1)) {
            if (t[j].type == TK::LBRACE) { body = j; break; }
            if (t[j].type == TK::IDENT && (t[j].value == "const" || t[j].value == "noexcept" ||
                                           t[j].value == "override" || t[j].value == "final")) continue;
            if (isOp(t[j], ":")) {
                int d = 0;
                for (size_t q = j + 1; q < t.size(); q++) {
                    if (t[q].type == TK::LPAREN) d++;
                    else if (t[q].type == TK::RPAREN) d--;
                    else if (t[q].type == TK::LBRACE && d == 0) { body = q; break; }
                    else if (t[q].type == TK::SEMICOLON) break;
                }
            }
            break;
        }
        bool def = body != SIZE_MAX;
        std::unordered_set<std::string> renamed;

        em.line = t[i].line;
        o.push_back(t[i]);
        for (size_t pi = 0; pi < ps.size(); pi++) {
            const P& pp = ps[pi];
            if (pi > 0) em.op(",");
            if (pp.name == SIZE_MAX) { em.copy(t, pp.b, pp.e); continue; }
            size_t lead = pp.b;
            while (lead < pp.e && isTrivia(t[lead])) o.push_back(t[lead++]);
            em.id("const"); em.sp();
            em.copy(t, pp.typeB, pp.typeE);
            em.op("&"); em.sp();
            const std::string& n = t[pp.name].value;
            em.id(def ? "__uhc_p_" + n : n);
            if (def) renamed.insert(n);
            em.copy(t, pp.name + 1, pp.e);
        }
        o.push_back(t[close]);
        if (!def) { i = close + 1; continue; }

        // Member-initializer list: arguments refer to the renamed parameters.
        int d = 0;
        for (size_t j = close + 1; j < body; j++) {
            if (t[j].type == TK::LPAREN) d++;
            else if (t[j].type == TK::RPAREN) d--;
            if (d > 0 && t[j].type == TK::IDENT && renamed.count(t[j].value)) {
                Token c = t[j]; c.value = "__uhc_p_" + c.value; o.push_back(c);
            } else o.push_back(t[j]);
        }
        o.push_back(t[body]);
        em.line = t[body].line;
        for (const P& pp : ps) {
            if (pp.name == SIZE_MAX) continue;
            const std::string& n = t[pp.name].value;
            em.sp(); em.raw("[[maybe_unused]]"); em.sp();
            em.copy(t, pp.typeB, pp.typeE); em.op("&"); em.sp(); em.id(n);
            em.sp(); em.op("="); em.sp(); em.id("const_cast"); em.op("<");
            em.copy(t, pp.typeB, pp.typeE); em.op("&"); em.op(">");
            em.tok(TK::LPAREN, "("); em.id("__uhc_p_" + n); em.tok(TK::RPAREN, ")");
            em.tok(TK::SEMICOLON, ";");
        }
        i = body + 1;
    }
    return o;
}

} // namespace cls

// Class names declared in a token stream (used to seed g_classes across files).
// %T → %s in a format string; an escaped %% stays as is (so "%%T" prints "%T").
static std::string rewriteFmtT(const std::string& f) {
    std::string o;
    for (size_t i = 0; i < f.size(); i++) {
        if (f[i] == '%' && i + 1 < f.size()) {
            if (f[i + 1] == '%') { o += "%%"; i++; continue; }
            if (f[i + 1] == 'T') { o += "%s"; i++; continue; }
        }
        o += f[i];
    }
    return o;
}

static std::unordered_set<std::string> collectClassNames(const std::vector<Token>& tokens) {
    std::unordered_set<std::string> out;
    for (size_t i = 0; i < tokens.size(); i++) {
        cls::Head h;
        if (!cls::parseHead(tokens, i, h)) continue;
        out.insert(h.name);
        if (!h.bases.empty()) g_classBases[h.name] = cls::baseTokens(tokens, h);
    }
    return out;
}

namespace cls {

// `tostring "fmt", args` as a member of a class body or a self block →
// `const char* toString() { return "fmt", args; }` (the emitter turns that return into
// snprintf). Contextual: only at the start of a member and followed by a string literal,
// so `tostring` stays usable as an ordinary name.
static std::vector<Token> lowerToStringKw(const std::vector<Token>& t) {
    std::unordered_set<size_t> memberBraces;
    for (size_t i = 0; i < t.size(); i++) {
        Head h;
        if (parseHead(t, i, h)) memberBraces.insert(h.bodyOpen);
        else if (isIdent(t[i], "self")) {
            size_t n = nextReal(t, i + 1);
            if (n < t.size() && t[n].type == TK::LBRACE) memberBraces.insert(n);
        }
    }
    if (memberBraces.empty()) return t;

    std::vector<Token> o;
    o.reserve(t.size());
    std::vector<bool> scope; // per open brace: is it a member list?
    for (size_t i = 0; i < t.size(); i++) {
        const Token& k = t[i];
        if (k.type == TK::LBRACE) { scope.push_back(memberBraces.count(i) > 0); o.push_back(k); continue; }
        if (k.type == TK::RBRACE) { if (!scope.empty()) scope.pop_back(); o.push_back(k); continue; }
        if (scope.empty() || !scope.back() || !isIdent(k, "tostring")) { o.push_back(k); continue; }
        size_t n = nextReal(t, i + 1);
        size_t p = prevReal(t, i);
        bool memberStart = p == SIZE_MAX || t[p].type == TK::LBRACE || t[p].type == TK::RBRACE ||
                           t[p].type == TK::SEMICOLON;
        if (n >= t.size() || t[n].type != TK::STRING || !memberStart) { o.push_back(k); continue; }

        int line = k.line;
        auto add = [&](TK ty, const char* v) { o.push_back(Token{ty, v, line}); };
        add(TK::IDENT, "const"); add(TK::OTHER, " "); add(TK::IDENT, "char"); add(TK::OTHER, "*");
        add(TK::OTHER, " "); add(TK::IDENT, "toString"); add(TK::LPAREN, "("); add(TK::RPAREN, ")");
        add(TK::OTHER, " "); add(TK::LBRACE, "{"); add(TK::OTHER, " "); add(TK::IDENT, "return");
        add(TK::OTHER, " ");
        // Copy `"fmt", args` up to the member's `;` (or the closing `}` of the scope).
        int depth = 0;
        size_t j = n;
        for (; j < t.size(); j++) {
            TK ty = t[j].type;
            if (ty == TK::LPAREN || ty == TK::LBRACE) depth++;
            else if (ty == TK::RPAREN) depth--;
            else if (ty == TK::RBRACE) { if (depth == 0) break; depth--; }
            else if (ty == TK::SEMICOLON && depth == 0) break;
            o.push_back(t[j]);
        }
        add(TK::SEMICOLON, ";"); add(TK::OTHER, " "); add(TK::RBRACE, "}");
        if (j < t.size() && t[j].type == TK::SEMICOLON) o.push_back(t[j]);
        else add(TK::SEMICOLON, ";");
        i = (j < t.size() && t[j].type == TK::SEMICOLON) ? j : j - 1;
    }
    return o;
}

} // namespace cls

// Namespaces that define a self struct (UHC `self { }`, or `struct It` in a generated
// .hh), at any nesting depth. Only these expand a bare `Name` to `Name::It`; any other
// namespace (e.g. `namespace __begin` in a C++ library header) only gets `Ns.x` → `Ns::x`.
static std::unordered_set<std::string> g_selfNamespaces;

namespace cls {

// `for (Name n : range)` with a class or self struct type → `n` is a reference to the
// element, like a parameter of that type. Bound through a const& like in lowerParams, so
// ranges yielding temporaries still bind. `const Name n` stays a read-only reference.
// Without braces the reference is declared by an `if (...; false) {} else` in front of the
// statement, which keeps break / continue and an outer `else` working.
static std::vector<Token> lowerRangeFor(const std::vector<Token>& t, const std::unordered_set<std::string>& local) {
    std::vector<Token> o;
    o.reserve(t.size() + 16);
    Emitter em{o};
    for (size_t i = 0; i < t.size();) {
        auto plain = [&] { o.push_back(t[i]); i++; };
        if (!isIdent(t[i], "for")) { plain(); continue; }
        size_t open = nextReal(t, i + 1);
        if (open >= t.size() || t[open].type != TK::LPAREN) { plain(); continue; }
        size_t close = matchClose(t, open);
        size_t typeB = nextReal(t, open + 1);
        bool isConst = typeB < t.size() && isIdent(t[typeB], "const");
        if (isConst) typeB = nextReal(t, typeB + 1);
        if (close >= t.size() || typeB >= close || t[typeB].type != TK::IDENT ||
            !(isClassName(t[typeB].value, local) || g_selfNamespaces.count(t[typeB].value))) {
            plain(); continue;
        }
        size_t typeE = typeB + 1;
        size_t name = nextReal(t, typeE);
        if (name < close && isOp(t[name], "<")) {
            size_t c = matchClose(t, name);
            if (c >= close) { plain(); continue; }
            typeE = c + 1;
            name = nextReal(t, typeE);
        }
        size_t colon = name < close ? nextReal(t, name + 1) : close;
        if (colon >= close || t[name].type != TK::IDENT || !isOp(t[colon], ":")) { plain(); continue; }

        const std::string& n = t[name].value;
        em.copy(t, i, open + 1);
        em.line = t[typeB].line;
        em.id("const"); em.sp();
        em.copy(t, typeB, typeE); em.op("&"); em.sp();
        em.id(isConst ? n : "__uhc_p_" + n);
        em.copy(t, name + 1, close + 1);
        i = close + 1;
        if (isConst) continue;

        size_t body = nextReal(t, close + 1);
        bool braces = body < t.size() && t[body].type == TK::LBRACE;
        if (braces) { em.copy(t, close + 1, body + 1); i = body + 1; em.line = t[body].line; }
        else        { em.line = t[close].line; em.sp(); em.id("if"); em.sp(); em.tok(TK::LPAREN, "("); }
        em.sp(); em.raw("[[maybe_unused]]"); em.sp();
        em.copy(t, typeB, typeE); em.op("&"); em.sp(); em.id(n);
        em.sp(); em.op("="); em.sp(); em.tok(TK::LPAREN, "(");
        em.copy(t, typeB, typeE); em.op("&"); em.tok(TK::RPAREN, ")"); em.id("__uhc_p_" + n);
        em.tok(TK::SEMICOLON, ";");
        if (!braces) {
            em.sp(); em.id("false"); em.tok(TK::RPAREN, ")"); em.sp();
            em.tok(TK::LBRACE, "{"); em.tok(TK::RBRACE, "}"); em.sp(); em.id("else");
        }
    }
    return o;
}

} // namespace cls

static std::vector<Token> lowerClasses(const std::vector<Token>& tokens,
                                       std::unordered_set<std::string>& local) {
    auto a = cls::lowerBodies(cls::lowerSuper(cls::lowerToStringKw(tokens)), local);
    a = cls::lowerRangeFor(a, local);
    if (local.empty() && g_classes.empty()) return a;
    auto b = cls::lowerRefs(a, local);
    return cls::lowerParams(b, local);
}

// Set by -ffreestanding: generated code must not need libc or the C++ standard library
// (no <stdio.h>, no auto-generated toString), and the driver does not link libuhc.
static bool g_freestanding = false;

static std::unordered_set<std::string> collectSelfNamespaces(const std::vector<Token>& t) {
    std::unordered_set<std::string> out;
    std::vector<std::pair<std::string, int>> stack; // namespace name, brace depth inside it
    std::string pending;
    int depth = 0;
    auto next = [&](size_t k) {
        k++;
        while (k < t.size() && (isWSTok(t[k]) || t[k].type == TK::LINE_COMMENT ||
                                t[k].type == TK::BLOCK_COMMENT)) k++;
        return k;
    };
    for (size_t i = 0; i < t.size(); i++) {
        const Token& x = t[i];
        if (x.type == TK::LBRACE) {
            depth++;
            if (!pending.empty()) { stack.push_back({pending, depth}); pending.clear(); }
            continue;
        }
        if (x.type == TK::RBRACE) {
            if (!stack.empty() && stack.back().second == depth) stack.pop_back();
            depth--;
            continue;
        }
        if (x.type != TK::IDENT) continue;
        if (x.value == "namespace") {
            size_t n = next(i);
            size_t b = n < t.size() ? next(n) : t.size();
            if (n < t.size() && t[n].type == TK::IDENT && b < t.size() && t[b].type == TK::LBRACE)
                pending = t[n].value;
            continue;
        }
        if (stack.empty() || stack.back().second != depth) continue;
        size_t n = next(i);
        if (n >= t.size()) continue;
        if ((x.value == "self" && t[n].type == TK::LBRACE) ||
            (x.value == "struct" && t[n].type == TK::IDENT && t[n].value == "It"))
            out.insert(stack.back().first);
    }
    return out;
}

class Transpiler {
    const std::vector<Token>&              tokens;
    const std::unordered_set<std::string>& namespaces;
    const std::unordered_map<std::string, NSInfo>& fileNSInfo;
    const std::unordered_set<std::string>& globalUserToStringNS;

    std::ostringstream out;
    std::ostringstream preamble;
    // Set when generated code calls snprintf (toString bodies); only then is <stdio.h> emitted.
    bool needsStdio = false;

    // Source file named in #line directives so C++ compiler errors point at the .uhc/.uhh
    // line. Empty → no directives.
    std::string sourceName;

    // While emitting, every source line break gets a marker `\x01<line>\x02` placed at the
    // start of the next output line. resolveLineMarkers() turns a marker into a #line
    // directive only where the generated line no longer matches the source line.
    static constexpr char LINE_MARK_BEGIN = '\x01';
    static constexpr char LINE_MARK_END   = '\x02';

    void emitWhitespace(const Token& ws, int nextLine) {
        size_t nl = ws.value.rfind('\n');
        if (sourceName.empty() || nl == std::string::npos) { out << ws.value; return; }
        out << ws.value.substr(0, nl + 1)
            << LINE_MARK_BEGIN << nextLine << LINE_MARK_END
            << ws.value.substr(nl + 1);
    }

    static std::string lineDirective(int line, const std::string& file) {
        std::string esc;
        for (char c : file) {
            if (c == '\\' || c == '"') esc += '\\';
            esc += c;
        }
        return "#line " + std::to_string(line) + " \"" + esc + "\"\n";
    }

    std::string resolveLineMarkers(const std::string& in) const {
        std::string res;
        res.reserve(in.size() + in.size() / 8);
        int  cur       = 1;    // presumed source line of the output line being written
        bool lineStart = true;
        for (size_t k = 0; k < in.size(); k++) {
            char c = in[k];
            if (c == LINE_MARK_BEGIN) {
                size_t e = in.find(LINE_MARK_END, k + 1);
                if (e == std::string::npos) continue; // stray byte; drop it
                int want = std::atoi(in.substr(k + 1, e - k - 1).c_str());
                k = e;
                if (want == cur) continue;
                if (!lineStart) res += '\n';
                res += lineDirective(want, sourceName);
                cur       = want;
                lineStart = true;
                continue;
            }
            res += c;
            if (c == '\n') { cur++; lineStart = true; }
            else lineStart = false;
        }
        return res;
    }

    std::unordered_map<std::string, LambdaReg> lambdaRegistry;

    // Template typename patches: insert ", typename Block" at template > offset.
    struct TemplatePatch { size_t offset; std::string insertion; };
    std::vector<TemplatePatch> templatePatches;
    // A lambda parameter on a function that has no template<...> of its own:
    // a `template<typename __Block_x>` header is inserted before the declaration.
    struct HeaderPatch { size_t offset; std::string text; };
    std::vector<HeaderPatch> headerPatches;
    // Output offset just past the last ; { } comment or directive at paren depth 0,
    // i.e. where the declaration currently being emitted begins.
    size_t stmtStartOffset = 0;

    // Nesting of template argument lists inside a declaration's parameter list
    // (`std::vector<Vec3> v`): types in there are not parameters and get no auto-&.
    int declAngleDepth = 0;

    // Swizzle names used in this file, in first-use order; each gets a helper pair.
    std::vector<std::string>        swizzleOrder;
    std::unordered_set<std::string> swizzleSeen;

    static bool isSwizzleIdent(const std::string& s) {
        if (s.size() < 2 || s.size() > 4) return false;
        for (char c : s)
            if (c != 'x' && c != 'y' && c != 'z' && c != 'w' &&
                c != 'r' && c != 'g' && c != 'b' && c != 'a')
                return false;
        return true;
    }
    static char swizzleComp(char c) {
        if (c == 'r') return 'x';
        if (c == 'g') return 'y';
        if (c == 'b') return 'z';
        if (c == 'a') return 'w';
        return c;
    }
    // `recv.xy` becomes `__uhc_sw_xy(recv, 0)`. The helper returns the real member when
    // the type has one called `xy` (so ordinary fields such as `.ray` or `.bar` keep
    // working) and otherwise builds the 4-component swizzle value.
    void emitSwizzle(std::ostringstream& dst, const std::string& recv, const std::string& sw) {
        if (swizzleSeen.insert(sw).second) swizzleOrder.push_back(sw);
        dst << "__uhc_sw_" << sw << "(" << recv << ", 0)";
    }

    void emitSwizzleHelpers(std::ostringstream& dst) {
        if (swizzleOrder.empty()) return;
        // Own remove_reference instead of <type_traits>: works without a C++ standard library.
        dst << "#ifndef UHC_NOREF_DEFINED\n"
            << "#define UHC_NOREF_DEFINED\n"
            << "template<typename T> struct __uhc_noref { typedef T type; };\n"
            << "template<typename T> struct __uhc_noref<T&> { typedef T type; };\n"
            << "template<typename T> struct __uhc_noref<T&&> { typedef T type; };\n"
            << "#endif\n";
        for (auto& sw : swizzleOrder) {
            dst << "#ifndef UHC_SWIZZLE_" << sw << "\n"
                << "#define UHC_SWIZZLE_" << sw << "\n"
                << "template<typename T> inline auto __uhc_sw_" << sw
                << "(T&& v, int) -> decltype((v." << sw << ")) { return v." << sw << "; }\n"
                << "template<typename T> inline auto __uhc_sw_" << sw
                << "(T&& v, long) { return typename __uhc_noref<T>::type{";
            for (int ci = 0; ci < 4; ci++) {
                if (ci > 0) dst << ", ";
                if ((size_t)ci < sw.size()) dst << "v." << swizzleComp(sw[ci]);
                else                        dst << "0";
            }
            dst << "}; }\n#endif\n";
        }
    }

    // Swizzle on a plain identifier chain: a.xyzw / a.b.rgba (2-4 chars from
    // {x,y,z,w,r,g,b,a}). toks[i] is the first identifier of the chain. Returns true
    // and moves i past the swizzle if one was emitted.
    bool trySwizzle(const std::vector<Token>& toks, size_t& i, std::ostringstream& dst) {
        auto nextNW = [&](size_t k) {
            while (k < toks.size() && isWSTok(toks[k])) k++;
            return k;
        };
        // The receiver must start here: in `arr[i].pos.xy` or `f().xy` the receiver
        // expression is not known, so those stay plain member accesses.
        for (size_t p = i; p-- > 0; ) {
            if (isWSTok(toks[p])) continue;
            if (toks[p].type == TK::DOT || toks[p].type == TK::SCOPE) return false;
            if (toks[p].type == TK::OTHER && toks[p].value == ">" && p > 0 &&
                toks[p - 1].type == TK::OTHER && toks[p - 1].value == "-") return false;
            break;
        }
        std::string recv = toks[i].value;
        size_t cur = i;
        while (true) {
            size_t j = nextNW(cur + 1);
            if (j >= toks.size() || toks[j].type != TK::DOT) return false;
            size_t k = nextNW(j + 1);
            if (k >= toks.size() || toks[k].type != TK::IDENT) return false;
            if (isSwizzleIdent(toks[k].value)) {
                size_t after = nextNW(k + 1);
                if (after < toks.size() && toks[after].type == TK::LPAREN)
                    return false; // a method call, not a swizzle
                emitSwizzle(dst, recv, toks[k].value);
                i = k + 1;
                return true;
            }
            recv += "." + toks[k].value;
            cur = k;
        }
    }

    // strftime-style calls use %T for the time of day; their format strings are not ours.
    static bool isTimeFormatCall(const std::vector<Token>& toks, size_t strIdx) {
        static const std::unordered_set<std::string> TIME_FMT = {
            "strftime", "wcsftime", "strptime", "put_time", "get_time"
        };
        int depth = 0;
        for (size_t k = strIdx; k-- > 0; ) {
            if (toks[k].type == TK::RPAREN) { depth++; continue; }
            if (toks[k].type == TK::LPAREN) {
                if (depth > 0) { depth--; continue; }
                while (k > 0 && isWSTok(toks[k - 1])) k--;
                return k > 0 && toks[k - 1].type == TK::IDENT &&
                       TIME_FMT.count(toks[k - 1].value) > 0;
            }
            if (toks[k].type == TK::SEMICOLON || toks[k].type == TK::LBRACE ||
                toks[k].type == TK::RBRACE) return false;
        }
        return false;
    }

    // Record that the declaration/statement being emitted ended at the current output
    // position. `endsDecl` is false for comments and directives, which may sit between
    // a template<...> header and its function.
    void markStmtStart(bool endsDecl) {
        if (parenDepth != 0) return;
        stmtStartOffset = (size_t)out.tellp();
        if (endsDecl) lastTemplateCloseOffset = SIZE_MAX;
    }

    // Find the registry entry for a callee: a bare name, or an already qualified
    // `Ns::name`. A bare name used inside a namespace resolves to that namespace first.
    LambdaReg* findLambdaReg(const std::string& callee, bool untypedOnly = false) {
        auto scan = [&](const std::string& name) -> LambdaReg* {
            for (auto& [key, lr] : lambdaRegistry)
                if (lr.calleeName == name && (!untypedOnly || lr.argCTypes.empty()))
                    return &lr;
            return nullptr;
        };
        if (callee.find("::") == std::string::npos && !currentNamespace.empty())
            if (LambdaReg* r = scan(currentNamespace + "::" + callee)) return r;
        return scan(callee);
    }

    // Track position of the closing > of the most recent template<...> so we can
    // inject extra typename Block params when a lambda parameter is encountered.
    size_t lastTemplateCloseOffset = SIZE_MAX;

    bool inFunctionBody       = false;
    int  braceDepth           = 0;
    int  globalBraceDepth     = 0;
    int  funcBodyStartDepth   = -1; // globalBraceDepth when function body opens

    std::vector<CallFrame> callStack;

    std::string currentNamespace;
    std::string pendingNamespaceName;
    std::unordered_set<std::string> emittedUhcToString;

    int parenDepth = 0;

    std::string pendingFuncForBrace;

    // True when token i sits inside `__attribute__((...))` / `__declspec(...)`, where
    // `unused` / `deprecated` are plain GNU attribute names, not UHC keywords.
    bool insideGnuAttribute(size_t i) const {
        int depth = 0;
        for (size_t k = i; k-- > 0;) {
            const Token& t = tokens[k];
            if (t.type == TK::RPAREN) depth++;
            else if (t.type == TK::LPAREN) {
                if (depth > 0) { depth--; continue; }
                size_t p = k;
                while (p-- > 0 && isWSTok(tokens[p])) {}
                if (p < k && tokens[p].type == TK::IDENT &&
                    (tokens[p].value == "__attribute__" || tokens[p].value == "__attribute" ||
                     tokens[p].value == "__declspec"))
                    return true;
                if (p < k && tokens[p].type == TK::LPAREN) continue; // `((`
                return false;
            } else if (t.type == TK::SEMICOLON || t.type == TK::LBRACE ||
                       t.type == TK::RBRACE) {
                return false;
            }
        }
        return false;
    }
    size_t nextNonWS(size_t i) const {
        while (i < tokens.size() && tokens[i].type == TK::OTHER &&
               !tokens[i].value.empty() && std::isspace((unsigned char)tokens[i].value[0]))
            i++;
        return i;
    }

    std::string resolveType(const std::string& v) const {
        auto it = TYPE_MAP.find(v);
        return (it != TYPE_MAP.end()) ? it->second : v;
    }

    std::string parseCType(size_t& i) {
        i = nextNonWS(i);
        if (i >= tokens.size() || tokens[i].type == TK::END) return "";

        std::string result;

        if (tokens[i].type == TK::IDENT) {
            std::string base = tokens[i].value;
            size_t j = nextNonWS(i + 1);
            if (j < tokens.size() && tokens[j].type == TK::DOT) {
                size_t k = nextNonWS(j + 1);
                if (k < tokens.size() && tokens[k].type == TK::IDENT) {
                    result = base + "::" + tokens[k].value;
                    i = k + 1;
                } else {
                    result = resolveType(base);
                    i++;
                }
            } else {
                result = resolveType(base);
                i++;
            }
        } else {
            result = tokens[i].value;
            i++;
        }

        // Consume template argument list: Foo<Bar, Baz<T>>
        {
            size_t j = nextNonWS(i);
            if (j < tokens.size() && tokens[j].type == TK::OTHER && tokens[j].value == "<") {
                result += "<";
                i = j + 1;
                int depth = 1;
                while (i < tokens.size() && depth > 0) {
                    const std::string& v = tokens[i].value;
                    if (tokens[i].type == TK::OTHER && v == "<") { depth++; result += v; i++; }
                    else if (tokens[i].type == TK::OTHER && v == ">") {
                        depth--;
                        result += ">";
                        i++;
                    } else if (tokens[i].type == TK::IDENT) {
                        result += resolveType(v);
                        i++;
                    } else {
                        result += v;
                        i++;
                    }
                }
            }
        }

        while (true) {
            size_t j = nextNonWS(i);
            if (j < tokens.size() && tokens[j].type == TK::OTHER &&
                (tokens[j].value == "*" || tokens[j].value == "&")) {
                result += tokens[j].value;
                i = j + 1;
            } else {
                break;
            }
        }

        return result;
    }

    void parseLambdaDecl(size_t& i, const std::string& calleeName) {
        i = nextNonWS(i);

        std::string lambdaParamName;
        if (i < tokens.size() && tokens[i].type == TK::IDENT) {
            lambdaParamName = tokens[i].value;
            i++;
        } else {
            std::cerr << "Error: expected lambda parameter name after 'lambda'\n";
            return;
        }

        i = nextNonWS(i);

        if (i >= tokens.size() || tokens[i].type != TK::LPAREN) {
            std::cerr << "Error: expected '(' after lambda name '" << lambdaParamName << "'\n";
            return;
        }
        i++;

        std::vector<std::string> argCTypes;
        while (true) {
            i = nextNonWS(i);
            if (i >= tokens.size()) break;
            if (tokens[i].type == TK::RPAREN) { i++; break; }
            if (tokens[i].type == TK::OTHER && tokens[i].value == ",") { i++; continue; }

            std::string ctype = parseCType(i);
            if (!ctype.empty()) argCTypes.push_back(ctype);
        }

        i = nextNonWS(i);

        std::string retCType = "void";
        if (i < tokens.size() && tokens[i].type == TK::OTHER && tokens[i].value == "-") {
            i++;
            i = nextNonWS(i);
            if (i < tokens.size() && tokens[i].type == TK::OTHER && tokens[i].value == ">") {
                i++;
                retCType = parseCType(i);
            }
        }

        if (!callStack.empty()) callStack.back().hasLambdaParam = true;

        std::string regKey = calleeName + "::" + lambdaParamName;
        LambdaReg reg;
        reg.lambdaParamName = lambdaParamName;
        reg.calleeName      = calleeName;
        reg.argCTypes       = argCTypes;
        reg.retCType        = retCType;
        lambdaRegistry[regKey] = reg;
        lambdaRegistry[lambdaParamName] = reg;

        // Emit as a deduced template Block type so any callable (including
        // capturing lambdas) can be passed. A function that already has template<...>
        // gets the extra typename appended to it; any other function gets a
        // template<...> header of its own in front of its declaration.
        std::string blockTypeName = "__Block_" + lambdaParamName;
        if (lastTemplateCloseOffset != SIZE_MAX) {
            templatePatches.push_back({lastTemplateCloseOffset,
                                       ", typename " + blockTypeName});
        } else if (!headerPatches.empty() && headerPatches.back().offset == stmtStartOffset) {
            headerPatches.back().text += ", typename " + blockTypeName;
        } else {
            headerPatches.push_back({stmtStartOffset, "template<typename " + blockTypeName});
        }
        out << blockTypeName << " " << lambdaParamName;
    }

    struct ExtractedBody {
        std::vector<std::string> headerParams;
        std::vector<Token>       bodyTokens;
    };

    ExtractedBody extractBody(size_t& i) { return extractBodyFrom(tokens, i); }

    // `{ (a, b) -> body }` starting at the `{` at T[i]; i ends past the closing `}`.
    ExtractedBody extractBodyFrom(const std::vector<Token>& T, size_t& i) {
        auto nextNonWS = [&](size_t k) {
            while (k < T.size() && isWSTok(T[k])) k++;
            return k;
        };
        ExtractedBody result;

        i++;

        size_t j = nextNonWS(i);

        if (j < T.size() && T[j].type == TK::LPAREN) {
            size_t save_j = j;
            j++;
            std::vector<std::string> params;
            bool valid = true;
            while (true) {
                j = nextNonWS(j);
                if (j >= T.size() || T[j].type == TK::END) { valid = false; break; }
                if (T[j].type == TK::RPAREN) { j++; break; }
                if (T[j].type == TK::OTHER && T[j].value == ",") { j++; continue; }
                if (T[j].type == TK::IDENT) {
                    params.push_back(T[j].value);
                    j++;
                } else {
                    valid = false; break;
                }
            }
            if (valid) {
                size_t j2 = nextNonWS(j);
                if (j2 < T.size() && T[j2].type == TK::OTHER && T[j2].value == "-") {
                    size_t j3 = nextNonWS(j2 + 1);
                    if (j3 < T.size() && T[j3].type == TK::OTHER && T[j3].value == ">") {
                        result.headerParams = params;
                        i = j3 + 1;
                    } else {
                        i = save_j + 1;
                        i = nextNonWS(i);
                        i = save_j;
                    }
                } else {
                    i = save_j;
                }
            } else {
                i = save_j;
            }
        }

        int depth = 1;
        while (i < T.size()) {
            const Token& t = T[i];
            if (t.type == TK::END) break;
            if (t.type == TK::LBRACE) { depth++; result.bodyTokens.push_back(t); i++; continue; }
            if (t.type == TK::RBRACE) {
                depth--;
                if (depth == 0) { i++; break; }
                result.bodyTokens.push_back(t); i++; continue;
            }
            result.bodyTokens.push_back(t);
            i++;
        }

        return result;
    }

    // Emit a trailing lambda as an inline C++ lambda. The callee only ever invokes it
    // synchronously (stored lambdas are not supported), so capturing by reference is
    // safe and lets the body read and modify any local, whatever its type. Emitting it
    // in place also means it sees every declaration visible at the call site.
    void emitInlineLambda(const LambdaReg& reg, const ExtractedBody& eb) {
        out << inlineLambdaText(reg, eb);
    }

    std::string inlineLambdaText(const LambdaReg& reg, const ExtractedBody& eb) {
        std::ostringstream out;
        out << "[&](";
        // argCTypes may be empty when the registry came from a compiled .hh;
        // fall back to the header's parameter count so params are still emitted.
        size_t paramCount = reg.argCTypes.empty()
            ? eb.headerParams.size()
            : reg.argCTypes.size();
        for (size_t k = 0; k < paramCount; k++) {
            if (k > 0) out << ", ";
            out << "auto&&";
            if (k < eb.headerParams.size()) out << " __uhc_l_" << eb.headerParams[k];
        }
        out << ") {";
        // Class / self struct arguments are references like any other parameter of such a
        // type; everything else is a copy the body can change freely (uhc_loop_arg).
        for (size_t k = 0; k < paramCount && k < eb.headerParams.size(); k++) {
            const std::string& n = eb.headerParams[k];
            out << " [[maybe_unused]] decltype(auto) " << n << " = uhc_loop_arg(__uhc_l_" << n << ");";
        }
        out << transpileTokensToString(eb.bodyTokens) << "}";
        return out.str();
    }

    // Type built from a literal in `"lit" + expr`: the stdlib's self struct, or a
    // `class String` (which shadows the namespace).
    std::string stringCtor() const {
        return namespaces.count("String") ? "String::It" : "String";
    }

    std::string transpileTokensToString(const std::vector<Token>& toks) {
        std::ostringstream buf;
        //int pd = 0;

        auto nextNonWSLocal = [&](size_t i) -> size_t {
            while (i < toks.size() && toks[i].type == TK::OTHER &&
                   !toks[i].value.empty() && std::isspace((unsigned char)toks[i].value[0]))
                i++;
            return i;
        };

        size_t i = 0;
        while (i < toks.size()) {
            const Token& tok = toks[i];
            if (tok.type == TK::END) break;

            //if (tok.type == TK::LPAREN)  { pd++; buf << tok.value; i++; continue; }
            //if (tok.type == TK::RPAREN)  { pd--; buf << tok.value; i++; continue; }

            // %T rewriting inside lambda bodies
            if (tok.type == TK::STRING && tok.value.find("%T") != std::string::npos) {
                auto tPositions = findTArgPositions(tok.value);
                if (!tPositions.empty() && !isTimeFormatCall(toks, i)) {
                    // Collect comma-separated arg token ranges until matching RPAREN
                    auto collectArgsLocal = [&](size_t start, size_t& endOut)
                        -> std::vector<std::pair<size_t,size_t>>
                    {
                        std::vector<std::pair<size_t,size_t>> ranges;
                        size_t j = start;
                        while (j < toks.size() && toks[j].type != TK::END) {
                            if (toks[j].type == TK::RPAREN) { endOut = j; return ranges; }
                            if (toks[j].type == TK::OTHER && toks[j].value == ",") {
                                j++;
                                while (j < toks.size() && toks[j].type == TK::OTHER &&
                                       !toks[j].value.empty() &&
                                       std::isspace((unsigned char)toks[j].value[0])) j++;
                                size_t argStart = j;
                                int depth = 0;
                                while (j < toks.size() && toks[j].type != TK::END) {
                                    if (toks[j].type == TK::LPAREN) depth++;
                                    else if (toks[j].type == TK::RPAREN) {
                                        if (depth == 0) break;
                                        depth--;
                                    } else if (toks[j].type == TK::OTHER &&
                                               toks[j].value == "," && depth == 0) break;
                                    j++;
                                }
                                size_t argEnd = j;
                                while (argEnd > argStart && toks[argEnd-1].type == TK::OTHER &&
                                       !toks[argEnd-1].value.empty() &&
                                       std::isspace((unsigned char)toks[argEnd-1].value[0])) argEnd--;
                                ranges.push_back({argStart, argEnd});
                            } else { j++; }
                        }
                        endOut = j;
                        return ranges;
                    };

                    size_t endIdx = i + 1;
                    auto argRanges = collectArgsLocal(i + 1, endIdx);
                    // Every %T needs an argument to wrap; otherwise this is not a
                    // printf-style call and the string is left alone.
                    if (tPositions.back() >= argRanges.size()) {
                        buf << tok.value; i++; continue;
                    }
                    std::string newFmt = rewriteFmtT(tok.value);
                    buf << newFmt;
                    std::unordered_set<size_t> tSet(tPositions.begin(), tPositions.end());
                    for (size_t ai = 0; ai < argRanges.size(); ai++) {
                        auto [argStart, argEnd] = argRanges[ai];
                        std::vector<Token> argToks(toks.begin() + argStart, toks.begin() + argEnd);
                        std::string argStr;
                        for (auto& at : argToks) {
                            if (namespaces.count(at.value) && at.type == TK::IDENT) {
                                argStr += at.value + "::It"; // basic namespace→It expansion
                            } else if (at.type == TK::DOT) {
                                argStr += "::";
                            } else {
                                auto tm = TYPE_MAP.find(at.value);
                                argStr += (tm != TYPE_MAP.end()) ? tm->second : at.value;
                            }
                        }
                        if (tSet.count(ai)) buf << ", uhc_tostring(" << argStr << ")";
                        else               buf << ", " << argStr;
                    }
                    i = endIdx; // stop before the RPAREN — caller emits it
                    continue;
                }
                buf << tok.value; i++; continue;
            }

            // "lit" + expr → String::It("lit") + expr for string concatenation
            if (tok.type == TK::STRING) {
                size_t n = nextNonWSLocal(i + 1);
                if (n < toks.size() && toks[n].type == TK::OTHER && toks[n].value == "+") {
                    buf << stringCtor() << "(" << tok.value << ")";
                    i++;
                    continue;
                }
            }

            if (tok.type == TK::OTHER        ||
                tok.type == TK::LINE_COMMENT ||
                tok.type == TK::BLOCK_COMMENT||
                tok.type == TK::NUMBER       ||
                tok.type == TK::STRING       ||
                tok.type == TK::CHAR_LIT     ||
                tok.type == TK::LBRACE       ||
                tok.type == TK::RBRACE       ||
                tok.type == TK::SEMICOLON)
            {
                buf << tok.value; i++; continue;
            }

            if (tok.type == TK::PREPROCESSOR) {
                std::string val = tok.value;
                if (val.find("#include") != std::string::npos) {
                    auto replaceAll = [](std::string& s, const std::string& from, const std::string& to) {
                        size_t p = 0;
                        while ((p = s.find(from, p)) != std::string::npos) {
                            s.replace(p, from.size(), to);
                            p += to.size();
                        }
                    };
                    replaceAll(val, ".uhh\"", ".hh\"");
                    replaceAll(val, ".uhh>",  ".hh>");
                    replaceAll(val, ".uhc\"", ".hh\""); // a .uhc's generated header
                    replaceAll(val, ".uhc>",  ".hh>");
                }
                buf << val; i++; continue;
            }

            if (tok.type == TK::SCOPE) { buf << "::"; i++; continue; }
            if (tok.type == TK::DOT)   { buf << tok.value; i++; continue; }

            if (tok.type == TK::IDENT) {
                const std::string& v = tok.value;

                // `f(args) { (x) -> ... }` inside a lambda body: a nested trailing lambda
                if (LambdaReg* reg = findLambdaReg(v)) {
                    size_t lp = nextNonWSLocal(i + 1), rp = SIZE_MAX;
                    if (lp < toks.size() && toks[lp].type == TK::LPAREN) {
                        int d = 0;
                        for (size_t k = lp; k < toks.size() && toks[k].type != TK::END; k++) {
                            if (toks[k].type == TK::LPAREN) d++;
                            else if (toks[k].type == TK::RPAREN && --d == 0) { rp = k; break; }
                        }
                    }
                    size_t lb = rp == SIZE_MAX ? SIZE_MAX : nextNonWSLocal(rp + 1);
                    if (lb < toks.size() && toks[lb].type == TK::LBRACE) {
                        std::vector<Token> args(toks.begin() + lp + 1, toks.begin() + rp);
                        bool hasArgs = false;
                        for (auto& a : args) if (!isWSTok(a)) { hasArgs = true; break; }
                        args.push_back({TK::END, "", tok.line});
                        size_t bi = lb;
                        ExtractedBody eb = extractBodyFrom(toks, bi);
                        buf << v << "(" << transpileTokensToString(args) << (hasArgs ? ", " : "")
                            << inlineLambdaText(*reg, eb) << ")";
                        i = bi;
                        continue;
                    }
                    // `f { (x) -> ... }`: same without parentheses, as in top-level bodies
                    if (lp < toks.size() && toks[lp].type == TK::LBRACE &&
                        !CONTROL_FLOW_KW.count(v)) {
                        if (LambdaReg* bare = findLambdaReg(v, true)) {
                            ExtractedBody eb = extractBodyFrom(toks, lp);
                            buf << v << "(" << inlineLambdaText(*bare, eb) << ")";
                            i = lp;
                            continue;
                        }
                    }
                }

                if (v == "self") {
                    buf << "struct It"; i++; continue;
                }

                auto typeIt = TYPE_MAP.find(v);
                if (typeIt != TYPE_MAP.end()) {
                    buf << typeIt->second; i++; continue;
                }

                if (namespaces.count(v)) {
                    // Helper: was the previous meaningful token the given keyword?
                    auto prevMeaningfulIs = [&](size_t idx, const std::string& kw) -> bool {
                        size_t j = idx;
                        while (j > 0) {
                            j--;
                            const Token& t = toks[j];
                            if (t.type == TK::OTHER || t.type == TK::LINE_COMMENT ||
                                t.type == TK::BLOCK_COMMENT) continue;
                            return t.type == TK::IDENT && t.value == kw;
                        }
                        return false;
                    };

                    size_t j = nextNonWSLocal(i + 1);
                    if (j < toks.size() && toks[j].type == TK::DOT) {
                        size_t k = nextNonWSLocal(j + 1);
                        if (k < toks.size() && toks[k].type == TK::IDENT) {
                            for (size_t w = i + 1; w < j; w++) buf << toks[w].value;
                            buf << v << "::";
                            for (size_t w = j + 1; w < k; w++) buf << toks[w].value;
                            i = k;

                            while (true) {
                                const std::string& ci = toks[i].value;
                                size_t j2 = nextNonWSLocal(i + 1);
                                // Only a nested namespace continues the :: chain;
                                // `Ns.global.field` is a member access after Ns::global.
                                if (namespaces.count(ci) &&
                                    j2 < toks.size() && toks[j2].type == TK::DOT) {
                                    size_t k2 = nextNonWSLocal(j2 + 1);
                                    if (k2 < toks.size() && toks[k2].type == TK::IDENT) {
                                        buf << ci << "::";
                                        for (size_t w = j2 + 1; w < k2; w++) buf << toks[w].value;
                                        i = k2;
                                        continue;
                                    }
                                }
                                auto typeIt2 = TYPE_MAP.find(ci);
                                buf << (typeIt2 != TYPE_MAP.end() ? typeIt2->second : ci);
                                i++;
                                break;
                            }
                            continue;
                        }
                    } else if (!prevMeaningfulIs(i, "namespace") && g_selfNamespaces.count(v)) {
                        // If followed by ::, user wrote explicit scope — pass through as-is
                        size_t nextCheck = nextNonWSLocal(i + 1);
                        if (nextCheck < toks.size() && toks[nextCheck].type == TK::SCOPE) {
                            buf << v; i++; continue;
                        }
                        // Standalone namespace name → expand to Namespace::It
                        buf << v << "::It"; i++; continue;
                    }
                }

                if (trySwizzle(toks, i, buf)) continue;

                buf << v; i++; continue;
            }

            buf << tok.value; i++;
        }

        return buf.str();
    }

    std::string applyPatches(std::string outStr) {
        struct Patch { size_t offset; std::string text; };
        std::vector<Patch> patches;

        // Extra `typename __Block_x` params for functions that already have template<...>.
        for (auto& p : templatePatches) patches.push_back({p.offset, p.insertion});

        // template<...> headers for the others, placed at the first token of the declaration.
        for (auto& h : headerPatches) {
            size_t at = h.offset;
            while (at < outStr.size()) {
                if (std::isspace((unsigned char)outStr[at])) { at++; continue; }
                if (outStr[at] == LINE_MARK_BEGIN) {
                    size_t e = outStr.find(LINE_MARK_END, at);
                    if (e != std::string::npos) { at = e + 1; continue; }
                }
                break;
            }
            patches.push_back({at, h.text + "> "});
        }

        // Apply back to front so earlier offsets stay valid. Patches sharing an offset
        // are applied in reverse so they end up in declaration order.
        std::reverse(patches.begin(), patches.end());
        std::stable_sort(patches.begin(), patches.end(),
                         [](const Patch& a, const Patch& b) { return a.offset > b.offset; });
        for (auto& p : patches)
            if (p.offset <= outStr.size()) outStr.insert(p.offset, p.text);

        return outStr;
    }

    // --- toString helpers ---

    static std::vector<size_t> findTArgPositions(const std::string& fmt) {
        std::vector<size_t> positions;
        size_t argIdx = 0;
        for (size_t k = 1; k + 1 < fmt.size(); k++) {
            if (fmt[k] != '%') continue;
            k++;
            if (k + 1 >= fmt.size()) break;
            if (fmt[k] == '%') continue;
            while (k < fmt.size()-1 && (fmt[k]=='-'||fmt[k]=='+'||fmt[k]==' '||fmt[k]=='#'||fmt[k]=='0')) k++;
            if (k < fmt.size()-1 && fmt[k]=='*') k++;
            else while (k < fmt.size()-1 && std::isdigit((unsigned char)fmt[k])) k++;
            if (k < fmt.size()-1 && fmt[k]=='.') {
                k++;
                if (k < fmt.size()-1 && fmt[k]=='*') k++;
                else while (k < fmt.size()-1 && std::isdigit((unsigned char)fmt[k])) k++;
            }
            while (k < fmt.size()-1 && (fmt[k]=='h'||fmt[k]=='l'||fmt[k]=='L'||fmt[k]=='z'||fmt[k]=='j'||fmt[k]=='t')) k++;
            if (k < fmt.size()-1 && fmt[k]=='T') positions.push_back(argIdx);
            argIdx++;
        }
        return positions;
    }

    // Collect per-arg token ranges [start,end) after a format string token.
    // Stops at the RPAREN that closes the current call level (depth 0 relative to start).
    // Sets endIdx to that RPAREN's position.
    std::vector<std::pair<size_t,size_t>> collectFormatArgs(size_t start, size_t& endIdx) const {
        std::vector<std::pair<size_t,size_t>> ranges;
        size_t j = start;
        while (j < tokens.size() && tokens[j].type != TK::END) {
            if (tokens[j].type == TK::RPAREN) { endIdx = j; return ranges; }
            if (tokens[j].type == TK::OTHER && tokens[j].value == ",") {
                j++;
                while (j < tokens.size() && tokens[j].type == TK::OTHER &&
                       !tokens[j].value.empty() && std::isspace((unsigned char)tokens[j].value[0])) j++;
                size_t argStart = j;
                int depth = 0;
                while (j < tokens.size() && tokens[j].type != TK::END) {
                    if (tokens[j].type == TK::LPAREN) depth++;
                    else if (tokens[j].type == TK::RPAREN) { if (depth==0) break; depth--; }
                    else if (depth==0 && tokens[j].type==TK::OTHER && tokens[j].value==",") break;
                    j++;
                }
                size_t argEnd = j;
                while (argEnd > argStart && tokens[argEnd-1].type == TK::OTHER &&
                       !tokens[argEnd-1].value.empty() &&
                       std::isspace((unsigned char)tokens[argEnd-1].value[0])) argEnd--;
                ranges.push_back({argStart, argEnd});
            } else {
                j++;
            }
        }
        endIdx = j;
        return ranges;
    }

public:
    Transpiler(const std::vector<Token>& toks,
               const std::unordered_set<std::string>& ns,
               const std::unordered_map<std::string, NSInfo>& fileInfo,
               const std::unordered_set<std::string>& globalUserToString,
               const std::unordered_map<std::string, LambdaReg>& externalLambdas = {},
               const std::string& srcName = "")
        : tokens(toks), namespaces(ns), fileNSInfo(fileInfo), globalUserToStringNS(globalUserToString),
          sourceName(srcName) {
        lambdaRegistry = externalLambdas;
    }

    std::string run() {
        std::string currentFuncName;
        std::string lastIdentAtDepth0;

        std::string paramListCallee;

        // Emit uhc_tostring template base (guarded so multiple includes don't redefine it).
        // Specializations are emitted after each self-namespace's closing brace.
        preamble << "#ifndef UHC_TOSTRING_DEFINED\n"
                 << "#define UHC_TOSTRING_DEFINED\n"
                 << "template<typename T> inline const char* uhc_tostring(const T&) { return \"[object]\"; }\n"
                 << "#endif\n";
        // Trailing lambda arguments: class types by reference, the rest by value.
        // Compiler builtin only, so it works without any standard library header.
        preamble << "#ifndef UHC_LOOP_ARG_DEFINED\n"
                 << "#define UHC_LOOP_ARG_DEFINED\n"
                 << "template<bool> struct uhc_when {};\n"
                 << "template<> struct uhc_when<true> { using type = int; };\n"
                 << "template<typename T, typename uhc_when<__is_class(T)>::type = 0> "
                    "inline T& uhc_loop_arg(const T& v) { return const_cast<T&>(v); }\n"
                 << "template<typename T, typename uhc_when<!__is_class(T)>::type = 0> "
                    "inline T uhc_loop_arg(T v) { return v; }\n"
                 << "#endif\n";

        size_t i = 0;
        while (i < tokens.size()) {
            const Token& tok = tokens[i];

            if (tok.type == TK::END) break;

            if (tok.type == TK::LBRACE) {
                globalBraceDepth++;
                if (inFunctionBody) braceDepth++;

                // Only enter function body if this { is not a namespace/struct {
                if (!inFunctionBody && !pendingFuncForBrace.empty() &&
                    pendingNamespaceName.empty()) {
                    currentFuncName    = pendingFuncForBrace;
                    inFunctionBody     = true;
                    braceDepth         = 1;
                    funcBodyStartDepth = globalBraceDepth;
                    pendingFuncForBrace.clear();
                } else if (!pendingFuncForBrace.empty() && !pendingNamespaceName.empty()) {
                    pendingFuncForBrace.clear(); // namespace { consumed the brace, not a function
                }
                // Track namespace name when entering a namespace block
                if (globalBraceDepth == 1 && !pendingNamespaceName.empty()) {
                    currentNamespace = pendingNamespaceName;
                    pendingNamespaceName.clear();
                }

                out << tok.value;
                markStmtStart(true);
                i++; continue;
            }

            if (tok.type == TK::RBRACE) {
                if (inFunctionBody) {
                    braceDepth--;
                    if (braceDepth == 0) {
                        inFunctionBody = false;
                    }
                }
                // Before closing a namespace block, inject auto-generated toString if needed,
                // then emit a uhc_tostring specialization after the closing brace.
                std::string closingNS;
                if (globalBraceDepth == 1 && !currentNamespace.empty()) {
                    closingNS = currentNamespace;
                    auto it = fileNSInfo.find(closingNS);
                    // Freestanding: no snprintf, so no auto toString (uhc_tostring
                    // falls back to "[object]" for this namespace).
                    if (it != fileNSInfo.end() && it->second.hasSelf &&
                        !it->second.isTemplate && !g_freestanding &&
                        !globalUserToStringNS.count(closingNS)) {
                        const auto& fields = it->second.selfFields;
                        if (fields.empty()) {
                            out << "    static const char* toString(const It& __self) {"
                                << " (void)__self; return \"" << closingNS << "{}\"; }\n";
                        } else {
                            std::string fmt = closingNS + "{";
                            std::string args;
                            for (size_t fi = 0; fi < fields.size(); fi++) {
                                if (fi > 0) { fmt += ", "; args += ", "; }
                                fmt += fields[fi].name + ": " + fields[fi].fmtSpec;
                                args += "__self." + fields[fi].name;
                            }
                            fmt += "}";
                            // Rotating pool of 4 buffers so multiple %T in one printf call
                            // don't clobber each other (each uhc_tostring() call gets its own slot).
                            needsStdio = true;
                            out << "    static const char* toString(const It& __self) {"
                                << " static char __pool[4][512]; static int __pi = 0;"
                                << " __pi = (__pi + 1) & 3; char* __buf = __pool[__pi];"
                                << " snprintf(__buf, 512, \"" << fmt << "\", " << args << ");"
                                << " return __buf; }\n";
                        }
                    }
                    currentNamespace.clear();
                }
                globalBraceDepth--;
                out << tok.value;
                if (!closingNS.empty()) {
                    auto it = fileNSInfo.find(closingNS);
                    if (it != fileNSInfo.end() && it->second.hasSelf && !it->second.isTemplate &&
                        (!g_freestanding || globalUserToStringNS.count(closingNS)) &&
                        !emittedUhcToString.count(closingNS)) {
                        emittedUhcToString.insert(closingNS);
                        if (it->second.memberToString)
                            out << "\ninline const char* uhc_tostring(" << closingNS
                                << "::It v) { return v.toString(); }";
                        else
                            out << "\ninline const char* uhc_tostring(" << closingNS
                                << "::It v) { return " << closingNS << "::toString(v); }";
                    }
                }
                markStmtStart(true);
                i++; continue;
            }

            if (tok.type == TK::LPAREN) {
                parenDepth++;
                if (parenDepth == 1 && !lastIdentAtDepth0.empty() &&
                    !CONTROL_FLOW_KW.count(lastIdentAtDepth0)) {
                    paramListCallee   = lastIdentAtDepth0;
                    CallFrame cf;
                    cf.calleeName       = lastIdentAtDepth0;
                    cf.parenDepthAtOpen = parenDepth;
                    cf.outLenAtArgStart = (size_t)out.tellp();
                    callStack.push_back(cf);
                } else if (parenDepth > 1 && inFunctionBody) {
                    // Call nested in another call's arguments: `f(x, l.any() { ... })`
                    size_t p = i;
                    while (p > 0 && isWSTok(tokens[p - 1])) p--;
                    if (p > 0 && tokens[p - 1].type == TK::IDENT &&
                        !CONTROL_FLOW_KW.count(tokens[p - 1].value)) {
                        std::string name = tokens[p - 1].value;
                        size_t q = p - 1;
                        while (q > 0 && isWSTok(tokens[q - 1])) q--;
                        if (q > 1 && (tokens[q - 1].type == TK::DOT || tokens[q - 1].type == TK::SCOPE)) {
                            size_t r = q - 1;
                            while (r > 0 && isWSTok(tokens[r - 1])) r--;
                            if (r > 0 && tokens[r - 1].type == TK::IDENT && namespaces.count(tokens[r - 1].value))
                                name = tokens[r - 1].value + "::" + name;
                        }
                        CallFrame cf;
                        cf.calleeName       = name;
                        cf.parenDepthAtOpen = parenDepth;
                        cf.outLenAtArgStart = (size_t)out.tellp();
                        callStack.push_back(cf);
                    }
                }
                lastIdentAtDepth0.clear();
                out << tok.value; i++; continue;
            }

            if (tok.type == TK::RPAREN) {
                parenDepth--;

                if (parenDepth == 0) {
                    declAngleDepth = 0;
                    if (!inFunctionBody) {
                        pendingFuncForBrace = paramListCallee;
                    }
                    paramListCallee.clear();
                }

                if (!callStack.empty()) {
                    CallFrame& frame = callStack.back();
                    if (parenDepth == frame.parenDepthAtOpen - 1) {
                        size_t peek = nextNonWS(i + 1);
                        // `name(...) { ... }` is a trailing-lambda call only inside a
                        // function body; anywhere else it is a function definition.
                        if (peek < tokens.size() && tokens[peek].type == TK::LBRACE &&
                            !frame.hasLambdaParam && inFunctionBody) {
                            std::string calleeName      = frame.calleeName;
                            size_t      outLenAtArgStart = frame.outLenAtArgStart;
                            callStack.pop_back();

                            LambdaReg* reg = findLambdaReg(calleeName);
                            if (!reg) {
                                out << tok.value; i++;
                                continue;
                            }

                            size_t bodyStart = peek;
                            ExtractedBody eb = extractBody(bodyStart);
                            i = bodyStart;

                            {
                                std::string argsSoFar = out.str().substr(outLenAtArgStart + 1);
                                bool hasArgs = false;
                                for (size_t a = 0; a < argsSoFar.size(); a++) {
                                    char ac = argsSoFar[a];
                                    if (ac == LINE_MARK_BEGIN) {
                                        size_t e = argsSoFar.find(LINE_MARK_END, a);
                                        if (e != std::string::npos) { a = e; continue; }
                                    }
                                    if (!std::isspace((unsigned char)ac)) { hasArgs = true; break; }
                                }
                                if (hasArgs) out << ", ";
                            }

                            emitInlineLambda(*reg, eb);
                            out << tok.value;
                            continue;
                        } else {
                            callStack.pop_back();
                        }
                    }
                }

                out << tok.value; i++; continue;
            }

            // Handle %T format specifier: rewrite to %s and wrap args with uhc_tostring()
            if (tok.type == TK::STRING && parenDepth > 0 &&
                tok.value.find("%T") != std::string::npos) {
                auto tPositions = findTArgPositions(tok.value);
                if (!tPositions.empty() && !isTimeFormatCall(tokens, i)) {
                    size_t endIdx = i + 1;
                    auto argRanges = collectFormatArgs(i + 1, endIdx);
                    // Every %T needs an argument to wrap; otherwise this is not a
                    // printf-style call and the string is left alone.
                    if (tPositions.back() < argRanges.size()) {
                        // Rewrite %T → %s in format string
                        std::string newFmt = rewriteFmtT(tok.value);
                        out << newFmt;
                        std::unordered_set<size_t> tSet(tPositions.begin(), tPositions.end());
                        for (size_t ai = 0; ai < argRanges.size(); ai++) {
                            auto [argStart, argEnd] = argRanges[ai];
                            std::vector<Token> argToks(tokens.begin() + argStart,
                                                        tokens.begin() + argEnd);
                            out << ", ";
                            if (tSet.count(ai)) out << "uhc_tostring(";
                            out << transpileTokensToString(argToks);
                            if (tSet.count(ai)) out << ")";
                        }
                        i = endIdx; // let normal loop handle the closing RPAREN
                        continue;
                    }
                }
            }

            // "lit" + expr → String::It("lit") + expr for string concatenation
            if (tok.type == TK::STRING) {
                size_t n = nextNonWS(i + 1);
                if (n < tokens.size() && tokens[n].type == TK::OTHER && tokens[n].value == "+") {
                    out << stringCtor() << "(" << tok.value << ")";
                    i++;
                    lastIdentAtDepth0.clear();
                    continue;
                }
            }

            if (tok.type == TK::OTHER        ||
                tok.type == TK::LINE_COMMENT ||
                tok.type == TK::BLOCK_COMMENT||
                tok.type == TK::NUMBER       ||
                tok.type == TK::STRING       ||
                tok.type == TK::CHAR_LIT     ||
                tok.type == TK::SEMICOLON)
            {
                // Preserve lastIdentAtDepth0 through explicit template args like foo<int>(...)
                // so that trailing-lambda detection still works for calls like foo<T>(...) { ... }
                // Requires lookahead to distinguish from comparison operators (e.g. `diff < 0`).
                if (parenDepth == 0 && tok.type == TK::OTHER && tok.value == "<" &&
                    !lastIdentAtDepth0.empty()) {
                    // Lookahead: find matching '>' then check next token is '('
                    size_t la = i + 1;
                    int laDepth = 1;
                    bool isTmplCall = false;
                    while (la < tokens.size() && laDepth > 0) {
                        if (tokens[la].type == TK::OTHER && tokens[la].value == "<") laDepth++;
                        else if (tokens[la].type == TK::OTHER && tokens[la].value == ">") {
                            laDepth--;
                            if (laDepth == 0) {
                                size_t after = nextNonWS(la + 1);
                                isTmplCall = (after < tokens.size() &&
                                              tokens[after].type == TK::LPAREN);
                            }
                        } else if (tokens[la].type == TK::SEMICOLON ||
                                   tokens[la].type == TK::LBRACE  ||
                                   tokens[la].type == TK::RBRACE) {
                            break; // definitely not template args
                        }
                        la++;
                    }
                    if (isTmplCall) {
                        // Emit <...> with type translation, preserving lastIdentAtDepth0
                        out << tok.value; i++;
                        int tmplDepth = 1;
                        while (i < tokens.size() && tmplDepth > 0) {
                            if (tokens[i].type == TK::OTHER && tokens[i].value == "<")
                                { tmplDepth++; out << "<"; i++; }
                            else if (tokens[i].type == TK::OTHER && tokens[i].value == ">") {
                                tmplDepth--;
                                out << ">"; i++;
                            } else if (tokens[i].type == TK::IDENT) {
                                auto tm = TYPE_MAP.find(tokens[i].value);
                                out << (tm != TYPE_MAP.end() ? tm->second : tokens[i].value);
                                i++;
                            } else {
                                out << tokens[i].value; i++;
                            }
                        }
                        continue; // lastIdentAtDepth0 preserved
                    }
                }
                // `operator==(` keeps "operator" as the pending function name so the
                // body that follows is still recognised as a function body.
                if (parenDepth == 0 && lastIdentAtDepth0 != "operator" &&
                    !tok.value.empty() && !std::isspace((unsigned char)tok.value[0])) {
                    lastIdentAtDepth0.clear();
                }
                // Template argument nesting inside a declaration's parameter list.
                if (parenDepth > 0 && !inFunctionBody && tok.type == TK::OTHER) {
                    if (tok.value == "<" && i > 0 && tokens[i - 1].type == TK::IDENT)
                        declAngleDepth++;
                    else if (tok.value == ">" && declAngleDepth > 0)
                        declAngleDepth--;
                }
                if (tok.type == TK::OTHER && !tok.value.empty() &&
                    std::isspace((unsigned char)tok.value[0]))
                    emitWhitespace(tok, i + 1 < tokens.size() ? tokens[i + 1].line : tok.line + 1);
                else
                    out << tok.value;
                if (tok.type == TK::SEMICOLON) {
                    // `U0 f(I32 a);` is a prototype: the next { is not its body.
                    if (parenDepth == 0 && !inFunctionBody) pendingFuncForBrace.clear();
                    markStmtStart(true);
                } else if (tok.type == TK::LINE_COMMENT || tok.type == TK::BLOCK_COMMENT) {
                    markStmtStart(false);
                }
                i++; continue;
            }

            if (tok.type == TK::PREPROCESSOR) {
                std::string val = tok.value;
                if (val.find("#include") != std::string::npos) {
                    auto replaceAll = [](std::string& s, const std::string& from, const std::string& to) {
                        size_t p = 0;
                        while ((p = s.find(from, p)) != std::string::npos) {
                            s.replace(p, from.size(), to);
                            p += to.size();
                        }
                    };
                    replaceAll(val, ".uhh\"", ".hh\"");
                    replaceAll(val, ".uhh>",  ".hh>");
                    replaceAll(val, ".uhc\"", ".hh\""); // a .uhc's generated header
                    replaceAll(val, ".uhc>",  ".hh>");
                }
                lastIdentAtDepth0.clear();
                out << val;
                markStmtStart(false);
                i++; continue;
            }

            if (tok.type == TK::SCOPE) {
                lastIdentAtDepth0.clear();
                out << "::"; i++; continue;
            }

            if (tok.type == TK::DOT) {
                lastIdentAtDepth0.clear();
                out << tok.value; i++; continue;
            }

            if (tok.type == TK::IDENT) {
                const std::string& v = tok.value;

                if (parenDepth == 0) {
                    if (!CONTROL_FLOW_KW.count(v) && v != "lambda") {
                        lastIdentAtDepth0 = v;
                    } else {
                        lastIdentAtDepth0.clear();
                    }
                }

                // C++ access label (emitted by the class lowering): a new declaration
                // starts after it, which is where a lambda template header goes.
                if (v == "public" || v == "private" || v == "protected") {
                    size_t j = nextNonWS(i + 1);
                    if (j < tokens.size() && tokens[j].type == TK::OTHER && tokens[j].value == ":") {
                        out << v << ":";
                        i = j + 1;
                        lastIdentAtDepth0.clear();
                        markStmtStart(true);
                        continue;
                    }
                }

                if (v == "template") {
                    out << v; i++;
                    // Emit the <typename ...> block and record where the closing > is.
                    size_t j = nextNonWS(i);
                    if (j < tokens.size() && tokens[j].type == TK::OTHER && tokens[j].value == "<") {
                        out << tokens[j].value; i = j + 1;
                        int depth = 1;
                        while (i < tokens.size() && depth > 0) {
                            const std::string& cv = tokens[i].value;
                            if (tokens[i].type == TK::OTHER && cv == "<") { depth++; out << cv; i++; }
                            else if (tokens[i].type == TK::OTHER && cv == ">") {
                                depth--;
                                if (depth == 0) {
                                    lastTemplateCloseOffset = out.str().size(); // before >
                                    out << cv; i++;
                                } else { out << cv; i++; }
                            } else if (tokens[i].type == TK::IDENT) {
                                // Non-type parameters and defaults: template<I32 N, typename T = F32>
                                out << resolveType(cv); i++;
                            } else { out << cv; i++; }
                        }
                    }
                    continue;
                }

                if (v == "namespace" && globalBraceDepth == 0) {
                    // Only `namespace X {` opens a namespace; `using namespace X` does not.
                    size_t j = nextNonWS(i + 1);
                    if (j < tokens.size() && tokens[j].type == TK::IDENT) {
                        size_t jb = nextNonWS(j + 1);
                        if (jb < tokens.size() && tokens[jb].type == TK::LBRACE)
                            pendingNamespaceName = tokens[j].value;
                    }
                }

                // `return "fmt", args` sugar: rewrite to snprintf + return inside toString
                if (v == "return" && globalBraceDepth > 0) {
                    size_t n = nextNonWS(i + 1);
                    if (n < tokens.size() && tokens[n].type == TK::STRING) {
                        size_t m = nextNonWS(n + 1);
                        if (m < tokens.size() && tokens[m].type == TK::OTHER &&
                            tokens[m].value == ",") {
                            std::string fmtStr = tokens[n].value;
                            std::vector<Token> argToks;
                            size_t j = m + 1;
                            while (j < tokens.size()) {
                                if (tokens[j].type == TK::END ||
                                    tokens[j].type == TK::SEMICOLON) { j++; break; }
                                argToks.push_back(tokens[j]);
                                j++;
                            }
                            while (!argToks.empty() && argToks.front().type == TK::OTHER &&
                                   !argToks.front().value.empty() &&
                                   std::isspace((unsigned char)argToks.front().value[0]))
                                argToks.erase(argToks.begin());
                            while (!argToks.empty() && argToks.back().type == TK::OTHER &&
                                   !argToks.back().value.empty() &&
                                   std::isspace((unsigned char)argToks.back().value[0]))
                                argToks.pop_back();
                            needsStdio = true;
                            out << "{ static char __pool[4][512]; static int __pi = 0;"
                                << " __pi = (__pi + 1) & 3; char* __buf = __pool[__pi];"
                                << " snprintf(__buf, 512, " << fmtStr;
                            if (!argToks.empty())
                                out << ", " << transpileTokensToString(argToks);
                            out << "); return __buf; }";
                            i = j;
                            continue;
                        }
                    }
                }

                if (v == "self") {
                    out << "struct It"; i++; continue;
                }

                if (v == "lambda" && parenDepth > 0) {
                    std::string callee = paramListCallee;
                    if (callee.empty() && !callStack.empty()) {
                        callee = callStack[0].calleeName;
                    }
                    // Qualify with namespace so namespace-scoped lambda-accepting
                    // functions don't collide with identically-named top-level ones.
                    if (!currentNamespace.empty() && !callee.empty())
                        callee = currentNamespace + "::" + callee;
                    i++;
                    parseLambdaDecl(i, callee);
                    continue;
                }

                if (v == "deprecated" && !insideGnuAttribute(i)) {
                    i++;
                    size_t n = nextNonWS(i);
                    if (n < tokens.size() && tokens[n].type == TK::LPAREN) {
                        size_t m = nextNonWS(n + 1);
                        if (m < tokens.size() && tokens[m].type == TK::STRING) {
                            size_t r = nextNonWS(m + 1);
                            if (r < tokens.size() && tokens[r].type == TK::RPAREN) {
                                out << "[[deprecated(" << tokens[m].value << ")]]";
                                i = r + 1;
                                continue;
                            }
                        }
                    }
                    out << "[[deprecated]]";
                    continue;
                }

                if (v == "unused" && !insideGnuAttribute(i)) {
                    i++;
                    // `unused name;` on an existing variable → (void)name;
                    if (parenDepth == 0) {
                        size_t n1 = nextNonWS(i);
                        if (n1 < tokens.size() && tokens[n1].type == TK::IDENT) {
                            size_t n2 = nextNonWS(n1 + 1);
                            if (n2 < tokens.size() && tokens[n2].type == TK::SEMICOLON) {
                                out << "(void)" << tokens[n1].value << ";";
                                i = n2 + 1;
                                continue;
                            }
                        }
                    }
                    // `unused Type name` (parameter or local declaration): mark it with
                    // the standard attribute and let the normal rules translate the type.
                    out << "[[maybe_unused]]";
                    continue;
                }

                auto typeIt = TYPE_MAP.find(v);
                if (typeIt != TYPE_MAP.end()) {
                    out << typeIt->second; i++; continue;
                }

                if (namespaces.count(v)) {
                    auto prevMeaningfulIs = [&](size_t idx, const std::string& kw) -> bool {
                        size_t j = idx;
                        while (j > 0) {
                            j--;
                            const Token& t = tokens[j];
                            if (t.type == TK::OTHER || t.type == TK::LINE_COMMENT ||
                                t.type == TK::BLOCK_COMMENT) continue;
                            return t.type == TK::IDENT && t.value == kw;
                        }
                        return false;
                    };

                    size_t j = nextNonWS(i + 1);
                    if (j < tokens.size() && tokens[j].type == TK::DOT) {
                        size_t k = nextNonWS(j + 1);
                        if (k < tokens.size() && tokens[k].type == TK::IDENT) {
                            for (size_t w = i + 1; w < j; w++) out << tokens[w].value;
                            out << v << "::";
                            for (size_t w = j + 1; w < k; w++) out << tokens[w].value;
                            i = k;

                            std::string qualified = v;
                            while (true) {
                                const std::string& ci = tokens[i].value;
                                size_t j2 = nextNonWS(i + 1);
                                // Only a nested namespace continues the :: chain;
                                // `Ns.global.field` is a member access after Ns::global.
                                if (namespaces.count(ci) &&
                                    j2 < tokens.size() && tokens[j2].type == TK::DOT) {
                                    size_t k2 = nextNonWS(j2 + 1);
                                    if (k2 < tokens.size() && tokens[k2].type == TK::IDENT) {
                                        out << ci << "::";
                                        qualified += "::" + ci;
                                        for (size_t w = j2 + 1; w < k2; w++) out << tokens[w].value;
                                        i = k2;
                                        continue;
                                    }
                                }
                                auto typeIt2 = TYPE_MAP.find(ci);
                                out << (typeIt2 != TYPE_MAP.end() ? typeIt2->second : ci);
                                qualified += "::" + ci;
                                i++;
                                break;
                            }
                            // Remember `Ns::func` as the callee so `Ns.func(args) { ... }`
                            // is recognised as a trailing-lambda call.
                            if (parenDepth == 0) lastIdentAtDepth0 = qualified;
                            continue;
                        }
                    } else if (!prevMeaningfulIs(i, "namespace") && g_selfNamespaces.count(v)) {
                        // If followed by ::, user wrote explicit scope (e.g. Namespace::It).
                        // In a function param list, still add & so it's passed by reference.
                        {
                            size_t nextCheck = nextNonWS(i + 1);
                            if (nextCheck < tokens.size() && tokens[nextCheck].type == TK::SCOPE) {
                                if (parenDepth > 0 && !inFunctionBody && declAngleDepth == 0) {
                                    // Lookahead: Namespace :: It  → emit Namespace::It&
                                    size_t afterScope = nextNonWS(nextCheck + 1);
                                    if (afterScope < tokens.size() &&
                                        tokens[afterScope].type == TK::IDENT &&
                                        tokens[afterScope].value == "It") {
                                        // Emit Namespace::It (all tokens including whitespace)
                                        for (size_t w = i; w <= afterScope; w++)
                                            out << tokens[w].value;
                                        i = afterScope + 1;
                                        // Add & unless user already wrote * or &
                                        size_t ni = nextNonWS(i);
                                        if (ni >= tokens.size() ||
                                            (tokens[ni].value != "*" && tokens[ni].value != "&"))
                                            out << "&";
                                        lastIdentAtDepth0.clear();
                                        continue;
                                    }
                                }
                                out << v; i++; continue;
                            }
                        }
                        // Standalone namespace name → expand to Namespace::It
                        out << v << "::It";
                        i++; // consume namespace name token

                        // In a function definition's parameter list, automatically add &
                        // unless the user explicitly wrote * (pointer) or & (reference).
                        // Template args like List<T> must be emitted before the &.
                        if (parenDepth > 0 && !inFunctionBody && declAngleDepth == 0) {
                            size_t ni = nextNonWS(i);
                            if (ni < tokens.size() && tokens[ni].value == "<") {
                                // Emit whitespace up to and including '<'
                                for (size_t w = i; w <= ni; w++) out << tokens[w].value;
                                i = ni + 1;
                                // Emit the full template argument list, tracking < > depth.
                                // Expand namespace names inside <...> to Namespace::It.
                                int depth = 1;
                                while (i < tokens.size() && depth > 0) {
                                    const std::string& cv = tokens[i].value;
                                    if (cv == "<") { depth++; out << cv; i++; }
                                    else if (cv == ">") { depth--; out << cv; i++; }
                                    else if (tokens[i].type == TK::IDENT && namespaces.count(cv)) {
                                        out << cv << "::It"; i++;
                                    } else if (tokens[i].type == TK::IDENT) {
                                        out << resolveType(cv); i++; // List<I32> → List::It<int>
                                    } else {
                                        out << cv; i++;
                                    }
                                }
                                // After <T...>, check for explicit * or &
                                size_t ni2 = nextNonWS(i);
                                if (ni2 >= tokens.size() ||
                                    (tokens[ni2].value != "*" && tokens[ni2].value != "&"))
                                    out << "&";
                            } else if (ni < tokens.size() &&
                                       tokens[ni].value != "*" && tokens[ni].value != "&") {
                                out << "&";
                            }
                        }

                        lastIdentAtDepth0.clear();
                        continue; // i already advanced above
                    }
                }

                {
                    size_t peek = nextNonWS(i + 1);
                    if (inFunctionBody &&
                        peek < tokens.size() && tokens[peek].type == TK::LBRACE &&
                        !CONTROL_FLOW_KW.count(v)) {
                        LambdaReg* reg = findLambdaReg(v, true);
                        if (reg) {
                            size_t bodyStart = peek;
                            ExtractedBody eb = extractBody(bodyStart);
                            i = bodyStart;

                            out << v << "(";
                            emitInlineLambda(*reg, eb);
                            out << ")";
                            lastIdentAtDepth0.clear();
                            continue;
                        }
                    }
                }

                if (trySwizzle(tokens, i, out)) {
                    lastIdentAtDepth0.clear();
                    continue;
                }

                // `It` used as a type inside a namespace function param list
                // → add & so the struct is passed by reference, consistent with
                //   using the namespace name directly (e.g. `Box f` → `Box::It& f`).
                if (v == "It" && parenDepth > 0 && !inFunctionBody && declAngleDepth == 0) {
                    out << v; i++;
                    size_t ni = nextNonWS(i);
                    if (ni >= tokens.size() ||
                        (tokens[ni].value != "*" && tokens[ni].value != "&"))
                        out << "&";
                    continue;
                }

                out << v; i++; continue;
            }

            out << tok.value; i++;
        }

        std::string outStr = applyPatches(out.str());
        if (!sourceName.empty())
            outStr = lineDirective(1, sourceName) + resolveLineMarkers(outStr);

        emitSwizzleHelpers(preamble);

        // The preamble is self-contained (own #include, guarded definitions), so it goes
        // at the very top. Placing it after the leading directives could put it inside
        // an #if block that is only active on one platform.
        // Freestanding has no <stdio.h>: declare snprintf and let the program provide it
        // (only a user toString that returns a format string needs it).
        std::string stdio;
        if (needsStdio)
            stdio = g_freestanding
                ? "extern \"C\" int snprintf(char*, __SIZE_TYPE__, const char*, ...);\n"
                : "#include <stdio.h>\n";
        return stdio + preamble.str() + outStr;
    }
};

std::string transpile(const std::vector<Token>& tokens,
                      const std::unordered_set<std::string>& namespaces,
                      const std::unordered_map<std::string, NSInfo>& fileNSInfo,
                      const std::unordered_set<std::string>& globalUserToStringNS,
                      const std::unordered_map<std::string, LambdaReg>& externalLambdas = {},
                      const std::string& sourceName = "") {
    std::unordered_set<std::string> localClasses;
    auto processed = lowerClasses(injectImplicitSemicolons(tokens), localClasses);
    // A class declared here shadows a same-named namespace from elsewhere (e.g. the stdlib's).
    std::unordered_set<std::string> nsMinusClasses;
    const std::unordered_set<std::string>* nsUsed = &namespaces;
    for (auto& c : localClasses)
        if (namespaces.count(c)) {
            nsMinusClasses = namespaces;
            for (auto& c2 : localClasses) nsMinusClasses.erase(c2);
            nsUsed = &nsMinusClasses;
            break;
        }
    return Transpiler(processed, *nsUsed, fileNSInfo, globalUserToStringNS, externalLambdas,
                      sourceName).run();
}

// --overlay <file> <buffer>: read <buffer> wherever <file> is read (the language
// server checks an unsaved editor buffer in its project).
static std::string g_overlayPath, g_overlaySource;

static std::string readFile(const std::string& path) {
    if (!g_overlayPath.empty()) {
        std::error_code ec;
        if (fs::weakly_canonical(path, ec).string() == g_overlayPath) {
            std::ifstream f(g_overlaySource, std::ios::binary);
            if (!f) { std::cerr << "Error: cannot open " << g_overlaySource << "\n"; std::exit(1); }
            return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
        }
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::cerr << "Error: cannot open " << path << "\n"; std::exit(1); }
    return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
}

static void writeFile(const std::string& path, const std::string& content) {
    std::ofstream f(path, std::ios::binary);
    if (!f) { std::cerr << "Error: cannot write " << path << "\n"; std::exit(1); }
    f << content;
}

// Path written into #line directives: relative to the working directory when possible,
// so compiler errors are clickable from the terminal that ran unholyc.
static std::string lineDirectiveName(const fs::path& p) {
    std::error_code ec;
    fs::path rel = fs::proximate(p, ec);
    if (ec || rel.empty() || *rel.begin() == "..")
        return fs::absolute(p, ec).generic_string(); // outside the working directory
    return rel.generic_string();
}

static fs::path relativeOutputPath(const fs::path& file, const fs::path& inRoot, const fs::path& outRoot) {
    auto rel = fs::relative(file, inRoot);
    auto out = outRoot / rel;
    if (out.extension() == ".uhc") out.replace_extension(".cc");
    else if (out.extension() == ".uhh") out.replace_extension(".hh");
    return out;
}

// Path of the running transpiler binary. argv[0] alone is just "unholyc" when the
// binary was found through PATH, which cannot be resolved to a location.
fs::path selfExePath(const char* argv0) {
    try {
#if defined(_WIN32)
        char buf[4096];
        unsigned long n = GetModuleFileNameA(nullptr, buf, sizeof(buf));
        if (n > 0 && n < sizeof(buf)) return fs::canonical(fs::path(std::string(buf, n)));
#elif defined(__APPLE__)
        char buf[4096];
        uint32_t size = sizeof(buf);
        if (_NSGetExecutablePath(buf, &size) == 0) return fs::canonical(fs::path(buf));
#else
        std::error_code ec;
        fs::path p = fs::read_symlink("/proc/self/exe", ec);
        if (!ec && !p.empty()) return fs::canonical(p);
#endif
        return fs::canonical(argv0);
    } catch (...) {
        return {};
    }
}

// Auto-detect the UHC stdlib prefix (the directory holding lib/libuhc.a):
// UHC_HOME env > binary sibling > $HOME/.local > /usr/local. Empty when not found.
// Also used by the language server (lsp.cpp).
fs::path findStdlibPrefix(const char* argv0) {
    auto probePrefix = [](const fs::path& p) {
        return fs::exists(p / "lib" / "libuhc.a");
    };
    fs::path prefix;
    const char* uhcHomeEnv = std::getenv("UHC_HOME");
    if (uhcHomeEnv && *uhcHomeEnv) {
        fs::path p = uhcHomeEnv;
        if (probePrefix(p)) prefix = p;
    }
    if (prefix.empty()) {
        fs::path bin = selfExePath(argv0);
        if (!bin.empty()) {
            fs::path candidate = bin.parent_path().parent_path();
            if (probePrefix(candidate)) prefix = candidate;
        }
    }
    if (prefix.empty()) {
        const char* home = std::getenv("HOME");
#if defined(_WIN32)
        if (!home) home = std::getenv("USERPROFILE");
#endif
        if (home && *home) {
            fs::path p = fs::path(home) / ".local";
            if (probePrefix(p)) prefix = p;
        }
    }
    if (prefix.empty() && probePrefix("/usr/local")) prefix = "/usr/local";
    return prefix;
}

// Quote a compiler argument for the shell when it contains whitespace.
static std::string shellQuote(const std::string& arg) {
    if (arg.find_first_of(" \t") == std::string::npos) return arg;
    if (arg.find('"') != std::string::npos) return arg; // already quoted by the caller
    return "\"" + arg + "\"";
}

// Visit every regular file under dir, without descending into `skipDir`
// (the output directory, when it lives inside the input tree).
template<typename Fn>
static void forEachFile(const fs::path& dir, const fs::path& skipDir, Fn fn) {
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir); it != fs::recursive_directory_iterator(); ++it) {
        if (it->is_directory()) {
            if (!skipDir.empty() && fs::equivalent(it->path(), skipDir, ec))
                it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file()) fn(it->path());
    }
}

// ===========================================================================
// Headerless projects
//
// A project with no .uhh files gets its headers generated. Every .uhc is split into
// layers, and the include graph between the generated files has no cycles:
//
//   __uhc/fwd.hh       top-of-file directives of every file, forward declarations of
//                      all types, enums, typedefs / usings
//   __uhc/X.decl.hh    X's prototypes, extern globals, mid-file directives (needs fwd only)
//   __uhc/types.hh     fwd + every decl header + all type definitions (self structs,
//                      classes, structs), sorted so by-value fields come first
//   X.hh               types + X's template / inline / lambda-taking function bodies and
//                      const globals, then the .hh of every file X refers to
//   X.cc               X.hh + X's ordinary definitions
//
// Every top-level declaration is exported except `static` ones. C++ code can include
// X.hh for any X.uhc.
// ===========================================================================
namespace hl {

using cls::isTrivia; using cls::nextReal; using cls::prevReal;
using cls::isOp; using cls::isIdent; using cls::matchClose;

struct Piece {
    std::vector<Token>                    toks;
    std::vector<std::string>              wrap;  // "namespace X" / "extern \"C\"", outermost first
    std::vector<std::vector<std::string>> conds; // active #if chains (each: #if ... current #elif/#else)
};

struct TypeItem {
    std::string name;   // simple name: class name or the namespace of a self struct
    std::string id;     // dotted, for messages
    size_t file = 0, order = 0;
    Piece piece;
    std::unordered_set<std::string> hard, soft;
};

struct FileParts {
    fs::path    path;
    std::string rel; // output stem relative to the output root, '/'-separated, no extension
    std::vector<Token> shared;
    std::vector<Piece> fwdDecls, enums, aliases, decl, bodies, src;
    std::vector<TypeItem> types;
    std::unordered_set<std::string> exports, idents;
};

static std::string directiveWord(const std::string& v) {
    size_t i = 0;
    while (i < v.size() && (v[i] == '#' || v[i] == ' ' || v[i] == '\t')) i++;
    size_t j = i;
    while (j < v.size() && std::isalpha((unsigned char)v[j])) j++;
    return v.substr(i, j - i);
}

static Token tk(TK type, const std::string& v, int line) { return {type, v, line}; }

static const std::unordered_set<std::string> ATTR_KW = {
    "__attribute__", "__attribute", "__declspec", "alignas", "_Alignas", "deprecated",
};

static const std::unordered_set<std::string> LEADING_KW = {
    "static", "inline", "constexpr", "extern", "const", "volatile", "unused", "typedef",
    "using", "thread_local", "consteval", "constinit", "mutable", "register", "friend",
};

class Splitter {
public:
    Splitter(const std::vector<Token>& toks, FileParts& out,
             const std::unordered_set<std::string>& projectStems,
             const std::unordered_set<std::string>& nsSet)
        : t(toks), real(out), stems(projectStems), namespaces(nsSet) {}

    void run() {
        // Pass 1 (output discarded): find the user-written prototypes. A function both
        // prototyped and defined in this file is declared by its own prototype (with the
        // default arguments); its definition then adds no second one.
        FileParts scratch;
        fp = &scratch;
        scope(0, t.size());
        for (auto& f : funcs)
            if (!f.hasBody && !f.isStatic && f.qual.empty()) protoKeys.insert(f.key);
        // Pass 2: split, keeping source order within every output part.
        funcs.clear();
        seenDecl = false;
        sharedConds = 0;
        fp = &real;
        emitNow = true;
        for (auto& x : t) if (x.type == TK::IDENT) fp->idents.insert(x.value);
        scope(0, t.size());
    }

private:
    const std::vector<Token>& t;
    FileParts&                real;
    FileParts*                fp = nullptr;
    bool                      emitNow = false;
    const std::unordered_set<std::string>& stems;
    const std::unordered_set<std::string>& namespaces;

    std::vector<std::string>              wrap, nsNames;
    std::vector<std::vector<std::string>> conds;
    bool   seenDecl    = false;
    int    sharedConds = 0; // #if depth opened in the top-of-file region

    struct Func {
        size_t b, e, lp, rp, body; // body = SIZE_MAX: prototype
        bool hasBody, isStatic, inBodies;
        std::string key;
        std::vector<std::string> wrap;
        std::vector<std::vector<std::string>> conds;
        std::vector<std::string> qual; // `Ns . f` definition outside its namespace
        size_t qualB = SIZE_MAX, nameIdx = SIZE_MAX;
        bool classMember = false;      // `Name::f` out-of-line class member
    };
    std::vector<Func> funcs;
    std::unordered_set<std::string> protoKeys;

    Piece piece(size_t b, size_t e, const std::vector<std::string>& extra = {}) const {
        Piece p;
        p.wrap = wrap;
        p.wrap.insert(p.wrap.end(), extra.begin(), extra.end());
        p.conds = conds;
        p.toks.assign(t.begin() + b, t.begin() + e);
        return p;
    }
    void exportName(const std::string& n) {
        fp->exports.insert(nsNames.empty() ? n : nsNames[0]);
    }

    void directive(size_t k) {
        const std::string& v = t[k].value;
        std::string w = directiveWord(v);
        if (w == "pragma" && v.find("once") != std::string::npos) return;
        if (w == "include") {
            // #include of another project file: everything is in the generated headers
            size_t a = v.find_first_of("<\""), z = v.find_last_of(">\"");
            if (a != std::string::npos && z != std::string::npos && z > a) {
                fs::path inc = v.substr(a + 1, z - a - 1);
                std::string ext = inc.extension().string();
                if ((ext == ".uhh" || ext == ".uhc") &&
                    stems.count(inc.stem().string()))
                    return;
            }
        }
        bool top = !seenDecl && wrap.empty();
        // A top-of-file #if block holding declarations is not shared: its condition
        // must follow those declarations into whichever layer they land in.
        if (top && (w == "if" || w == "ifdef" || w == "ifndef")) {
            int depth = 0;
            for (size_t j = k + 1; j < t.size() && t[j].type != TK::END; j++) {
                if (t[j].type == TK::PREPROCESSOR) {
                    std::string w2 = directiveWord(t[j].value);
                    if (w2 == "if" || w2 == "ifdef" || w2 == "ifndef") depth++;
                    else if (w2 == "endif" && depth-- == 0) break;
                    continue;
                }
                if (!isTrivia(t[j]) && t[j].type != TK::SEMICOLON) { top = false; break; }
            }
            if (!top) seenDecl = true;
        }
        if (w == "if" || w == "ifdef" || w == "ifndef") {
            if (top) { sharedConds++; fp->shared.push_back(t[k]); return; }
            conds.push_back({v});
            return;
        }
        if (w == "elif" || w == "else" || w == "endif") {
            if (conds.empty()) {
                if (sharedConds > 0) {
                    fp->shared.push_back(t[k]);
                    if (w == "endif") sharedConds--;
                }
                return;
            }
            if (w == "endif") conds.pop_back();
            else conds.back().push_back(v);
            return;
        }
        if (top) { fp->shared.push_back(t[k]); return; }
        // An #undef below the top of a file is local to it (e.g. undefining a macro
        // just before implementing the function it stands for): it must not switch
        // the macro off for every file that sees the shared declarations.
        if (w == "undef") { fp->src.push_back(piece(k, k + 1)); return; }
        if (w == "define") {
            size_t i = v.find("define") + 6;
            while (i < v.size() && std::isspace((unsigned char)v[i])) i++;
            size_t j = i;
            while (j < v.size() && (std::isalnum((unsigned char)v[j]) || v[j] == '_')) j++;
            if (j > i) fp->exports.insert(v.substr(i, j - i));
        }
        fp->decl.push_back(piece(k, k + 1));
    }

    size_t itemEnd(size_t k, size_t e) const {
        int depth = 0;
        size_t end = e;
        for (size_t j = k; j < e; j++) {
            TK ty = t[j].type;
            if (ty == TK::LPAREN || ty == TK::LBRACE) depth++;
            else if (ty == TK::RPAREN) depth--;
            else if (ty == TK::RBRACE) {
                if (--depth == 0) {
                    size_t n = nextReal(t, j + 1);
                    end = (n < e && t[n].type == TK::SEMICOLON) ? n + 1 : j + 1;
                    break;
                }
            } else if (ty == TK::SEMICOLON && depth == 0) { end = j + 1; break; }
        }
        // uhc_tostring overload emitted after a lowered class belongs to it
        size_t n = nextReal(t, end);
        if (n < e && t[n].type == TK::OTHER && t[n].value.find("uhc_tostring(") != std::string::npos)
            end = n + 1;
        return end;
    }

    void scope(size_t b, size_t e) {
        size_t k = b;
        while (k < e) {
            const Token& x = t[k];
            if (x.type == TK::END) break;
            if (isTrivia(x) || x.type == TK::SEMICOLON) { k++; continue; }
            if (x.type == TK::PREPROCESSOR) { directive(k); k++; continue; }
            if (isIdent(x, "namespace")) {
                size_t n = nextReal(t, k + 1);
                // Anonymous namespace: file-local, the whole block stays in the .cc
                if (n < e && t[n].type == TK::LBRACE) {
                    size_t rb = std::min(matchClose(t, n), e);
                    seenDecl = true;
                    fp->src.push_back(piece(k, rb + 1));
                    k = rb + 1;
                    continue;
                }
                size_t lb = n < e ? nextReal(t, n + 1) : e;
                if (n < e && t[n].type == TK::IDENT && lb < e && t[lb].type == TK::LBRACE) {
                    size_t rb = matchClose(t, lb);
                    seenDecl = true;
                    if (nsNames.empty()) fp->exports.insert(t[n].value);
                    wrap.push_back("namespace " + t[n].value);
                    nsNames.push_back(t[n].value);
                    scope(lb + 1, std::min(rb, e));
                    wrap.pop_back();
                    nsNames.pop_back();
                    k = rb + 1;
                    continue;
                }
            }
            if (isIdent(x, "extern")) {
                size_t n = nextReal(t, k + 1);
                size_t lb = n < e ? nextReal(t, n + 1) : e;
                if (n < e && t[n].type == TK::STRING && lb < e && t[lb].type == TK::LBRACE) {
                    size_t rb = matchClose(t, lb);
                    seenDecl = true;
                    wrap.push_back("extern " + t[n].value);
                    scope(lb + 1, std::min(rb, e));
                    wrap.pop_back();
                    k = rb + 1;
                    continue;
                }
            }
            size_t end = itemEnd(k, e);
            item(k, end);
            k = end;
        }
    }

    // First token of the item that is not a template prefix / leading keyword.
    void item(size_t b, size_t e) {
        seenDecl = true;
        auto R = cls::realIn(t, b, e);
        if (R.empty()) return;
        size_t p = 0;
        size_t tplEnd = SIZE_MAX; // token index past `template<...>`
        if (isIdent(t[R[0]], "template") && R.size() > 1 && isOp(t[R[1]], "<")) {
            size_t c = matchClose(t, R[1]);
            if (c >= e) { fp->src.push_back(piece(b, e)); return; }
            tplEnd = c + 1;
            while (p < R.size() && R[p] <= c) p++;
        }
        std::unordered_set<std::string> kw;
        size_t attrEnd = b; // past leading attributes: they are not the declarator's (...)
        while (p < R.size()) {
            const Token& x = t[R[p]];
            if (x.type == TK::IDENT && LEADING_KW.count(x.value)) { kw.insert(x.value); p++; continue; }
            // __attribute__((...)) / __declspec(...) / alignas(...) / deprecated(...)
            if (x.type == TK::IDENT && ATTR_KW.count(x.value) && p + 1 < R.size() &&
                t[R[p + 1]].type == TK::LPAREN) {
                size_t c = matchClose(t, R[p + 1]);
                if (c >= e) break;
                attrEnd = c + 1;
                while (p < R.size() && R[p] <= c) p++;
                continue;
            }
            // [[...]]
            if (isOp(x, "[") && p + 1 < R.size() && isOp(t[R[p + 1]], "[")) {
                size_t q = p + 2;
                while (q + 1 < R.size() && !(isOp(t[R[q]], "]") && isOp(t[R[q + 1]], "]"))) q++;
                if (q + 1 >= R.size()) break;
                attrEnd = R[q + 1] + 1;
                p = q + 2;
                continue;
            }
            break;
        }
        (void)attrEnd;
        if (p >= R.size()) { fp->src.push_back(piece(b, e)); return; }
        const Token& head = t[R[p]];

        bool hasBrace = false;
        {
            int d = 0;
            for (size_t j = R[p]; j < e; j++) {
                if (t[j].type == TK::LPAREN) d++;
                else if (t[j].type == TK::RPAREN) d--;
                else if (d == 0 && (isOp(t[j], "=") || t[j].type == TK::SEMICOLON)) break;
                else if (d == 0 && t[j].type == TK::LBRACE) { hasBrace = true; break; }
            }
        }

        if (head.type == TK::IDENT && head.value == "self") {
            if (nsNames.empty()) { fp->src.push_back(piece(b, e)); return; }
            std::vector<Token> fwd;
            if (tplEnd != SIZE_MAX) fwd.insert(fwd.end(), t.begin() + R[0], t.begin() + tplEnd);
            int ln = head.line;
            fwd.push_back(tk(TK::OTHER, " ", ln));
            fwd.push_back(tk(TK::IDENT, "struct", ln));
            fwd.push_back(tk(TK::OTHER, " ", ln));
            fwd.push_back(tk(TK::IDENT, "It", ln));
            fwd.push_back(tk(TK::SEMICOLON, ";", ln));
            Piece fp1 = piece(b, b);
            fp1.toks = fwd;
            fp->fwdDecls.push_back(fp1);
            addType(nsNames.back(), b, e);
            return;
        }
        if (head.type == TK::IDENT && head.value == "enum") {
            if (hasBrace || kw.count("typedef")) fp->enums.push_back(piece(b, e));
            else fp->fwdDecls.push_back(piece(b, e));
            return;
        }
        if (head.type == TK::IDENT &&
            (head.value == "class" || head.value == "struct" || head.value == "union") &&
            (hasBrace || kw.count("typedef"))) {
            size_t n = p + 1 < R.size() ? R[p + 1] : e;
            std::string name;
            if (n < e && t[n].type == TK::IDENT && !kw.count("typedef")) {
                name = t[n].value;
                std::vector<Token> fwd;
                if (tplEnd != SIZE_MAX) fwd.insert(fwd.end(), t.begin() + R[0], t.begin() + tplEnd);
                int ln = head.line;
                fwd.push_back(tk(TK::OTHER, " ", ln));
                fwd.push_back(tk(TK::IDENT, head.value == "union" ? "union" : head.value, ln));
                fwd.push_back(tk(TK::OTHER, " ", ln));
                fwd.push_back(tk(TK::IDENT, name, ln));
                fwd.push_back(tk(TK::SEMICOLON, ";", ln));
                Piece fp1 = piece(b, b);
                fp1.toks = fwd;
                fp->fwdDecls.push_back(fp1);
            } else {
                // typedef struct { ... } Name;  → the last identifier
                for (size_t q = R.size(); q-- > 0;)
                    if (t[R[q]].type == TK::IDENT) { name = t[R[q]].value; break; }
            }
            exportName(name);
            addType(name, b, e);
            // Default template arguments are on the forward declaration; the
            // definition must not repeat them.
            if (tplEnd != SIZE_MAX && !name.empty() && !kw.count("typedef"))
                fp->types.back().piece.toks = stripTemplateDefaults(b, e, R[1], tplEnd - 1);
            return;
        }
        if (kw.count("typedef") || (kw.count("using") && !(head.type == TK::IDENT && head.value == "namespace"))) {
            fp->aliases.push_back(piece(b, e));
            return;
        }
        if (kw.count("using")) { fp->decl.push_back(piece(b, e)); return; }
        if (head.type == TK::IDENT &&
            (head.value == "static_assert" || head.value == "asm" || head.value == "__asm__" ||
             head.value == "__asm")) {
            fp->src.push_back(piece(b, e));
            return;
        }

        // Function or variable: a `(` at depth 0 before any `=` / `{` / `;`
        size_t lp = SIZE_MAX, opIdx = SIZE_MAX;
        {
            int ang = 0;
            for (size_t j = R[p]; j < e; j++) {
                if (isIdent(t[j], "operator")) {
                    opIdx = j;
                    // Skip the operator's own symbol: `()`, `[]`, `+=`, `==`, `<<`, ...
                    size_t a = nextReal(t, j + 1);
                    if (a < e && t[a].type == TK::LPAREN) {
                        size_t z = nextReal(t, a + 1);
                        if (z < e && t[z].type == TK::RPAREN) a = nextReal(t, z + 1);
                    } else {
                        while (a < e && t[a].type == TK::OTHER) a = nextReal(t, a + 1);
                    }
                    if (a < e && t[a].type == TK::LPAREN) { lp = a; break; }
                    continue;
                }
                if (isOp(t[j], "<")) ang++;
                else if (isOp(t[j], ">") && ang > 0) ang--;
                else if (t[j].type == TK::LPAREN) { lp = j; break; }
                else if (ang == 0 && (isOp(t[j], "=") || t[j].type == TK::LBRACE ||
                                      t[j].type == TK::SEMICOLON)) break;
            }
        }
        if (lp != SIZE_MAX) {
            size_t first = nextReal(t, lp + 1);
            bool ctorArgs = first < e && (t[first].type == TK::NUMBER || t[first].type == TK::STRING ||
                                          t[first].type == TK::CHAR_LIT);
            size_t rp = matchClose(t, lp);
            if (!ctorArgs && rp < e) { func(b, e, lp, rp, tplEnd != SIZE_MAX, kw, opIdx); return; }
        }
        variable(b, e, R, p, tplEnd != SIZE_MAX, kw);
    }

    void addType(const std::string& name, size_t b, size_t e) {
        TypeItem ti;
        ti.name  = name;
        ti.id    = nsNames.empty() ? name : [&] {
            std::string s;
            for (auto& n : nsNames) s += (s.empty() ? "" : ".") + n;
            return s == name || nsNames.back() == name ? s : s + "." + name;
        }();
        ti.order = fp->types.size();
        ti.piece = piece(b, e);
        // Dependencies: identifiers in field declarations (outside <...>, not behind * or &)
        // must be complete first; everything else (method bodies, template args) is soft.
        size_t lb = SIZE_MAX;
        for (size_t j = b; j < e; j++) if (t[j].type == TK::LBRACE) { lb = j; break; }
        size_t rb = lb == SIZE_MAX ? e : matchClose(t, lb);
        if (rb > e) rb = e;
        size_t ms = lb == SIZE_MAX ? e : lb + 1;
        // Base classes (`class B : public A, public C<T> {`) must be complete first
        if (lb != SIZE_MAX) {
            bool inBases = false;
            int ang = 0;
            for (size_t j = b; j < lb; j++) {
                if (isOp(t[j], "<")) ang++;
                else if (isOp(t[j], ">")) { if (ang) ang--; }
                else if (ang == 0 && isOp(t[j], ":")) inBases = true;
                else if (inBases && t[j].type == TK::IDENT) ti.hard.insert(t[j].value);
            }
        }
        auto member = [&](size_t mb, size_t me) {
            bool isFn = false;
            for (size_t j = mb; j < me; j++) {
                if (isOp(t[j], "=") || t[j].type == TK::LBRACE) break;
                if (t[j].type == TK::LPAREN || isIdent(t[j], "operator")) { isFn = true; break; }
            }
            int ang = 0;
            for (size_t j = mb; j < me; j++) {
                if (isOp(t[j], "<")) { ang++; continue; }
                if (isOp(t[j], ">")) { if (ang) ang--; continue; }
                if (t[j].type != TK::IDENT) continue;
                size_t n = nextReal(t, j + 1);
                bool indirect = n < me && (isOp(t[n], "*") || isOp(t[n], "&"));
                if (!isFn && ang == 0 && !indirect) ti.hard.insert(t[j].value);
                else ti.soft.insert(t[j].value);
            }
        };
        int d = 0;
        for (size_t j = ms; j < rb; j++) {
            if (t[j].type == TK::LBRACE || t[j].type == TK::LPAREN) d++;
            else if (t[j].type == TK::RBRACE || t[j].type == TK::RPAREN) {
                d--;
                if (d == 0 && t[j].type == TK::RBRACE) { member(ms, j + 1); ms = j + 1; }
            } else if (d == 0 && t[j].type == TK::SEMICOLON) { member(ms, j + 1); ms = j + 1; }
        }
        member(ms, rb);
        for (size_t j = rb; j < e; j++)
            if (t[j].type == TK::IDENT) ti.soft.insert(t[j].value);
        fp->types.push_back(std::move(ti));
    }

    void func(size_t b, size_t e, size_t lp, size_t rp, bool isTemplate,
              const std::unordered_set<std::string>& kw, size_t opIdx) {
        Func f;
        f.b = b; f.e = e; f.lp = lp; f.rp = rp;
        f.wrap = wrap; f.conds = conds;
        f.isStatic = kw.count("static") > 0;
        f.body = SIZE_MAX;
        {
            int d = 0;
            for (size_t j = rp + 1; j < e; j++) {
                if (t[j].type == TK::LPAREN) d++;
                else if (t[j].type == TK::RPAREN) d--;
                else if (d == 0 && t[j].type == TK::LBRACE) { f.body = j; break; }
                else if (d == 0 && t[j].type == TK::SEMICOLON) break;
            }
        }
        f.hasBody = f.body != SIZE_MAX;
        bool lambdaParam = false;
        for (size_t j = lp; j < rp; j++) if (isIdent(t[j], "lambda")) { lambdaParam = true; break; }
        f.inBodies = isTemplate || kw.count("inline") || kw.count("constexpr") || lambdaParam;

        // Name and qualification
        size_t nameIdx = opIdx != SIZE_MAX ? opIdx : prevReal(t, lp);
        std::string name = nameIdx != SIZE_MAX ? t[nameIdx].value : "";
        size_t q = nameIdx;
        // `Name::~Name`: the qualifier is before the `~`
        if (q != SIZE_MAX) {
            size_t tl = prevReal(t, q);
            if (tl != SIZE_MAX && tl >= b && isOp(t[tl], "~")) q = tl;
        }
        std::vector<std::string> quals;
        bool viaScope = false;
        while (true) {
            size_t sep = prevReal(t, q);
            if (sep == SIZE_MAX || sep < b) break;
            if (t[sep].type != TK::DOT && t[sep].type != TK::SCOPE) break;
            size_t id = prevReal(t, sep);
            if (id == SIZE_MAX || id < b || t[id].type != TK::IDENT) break;
            if (t[sep].type == TK::SCOPE) viaScope = true;
            quals.insert(quals.begin(), t[id].value);
            q = id;
        }
        if (!quals.empty()) {
            if (viaScope || !namespaces.count(quals[0])) f.classMember = true;
            else { f.qual = quals; f.qualB = q; f.nameIdx = nameIdx; }
        }
        std::string key;
        for (auto& w : wrap) key += w + "|";
        for (auto& w : quals) key += "namespace " + w + "|";
        f.key = key + name + "/" + std::to_string(countParams(lp, rp));
        if (!f.isStatic) {
            if (!quals.empty() && !f.classMember) fp->exports.insert(nsNames.empty() ? quals[0] : nsNames[0]);
            else if (quals.empty()) exportName(name);
        }
        funcs.push_back(f);
        if (emitNow) emitFunc(f);
    }

    size_t countParams(size_t lp, size_t rp) const {
        auto r = cls::realIn(t, lp + 1, rp);
        if (r.empty()) return 0;
        return cls::splitTop(t, lp + 1, rp).size();
    }

    // Tokens [b, e) with default arguments removed from the template list (la, ra).
    std::vector<Token> stripTemplateDefaults(size_t b, size_t e, size_t la, size_t ra) const {
        std::vector<Token> o;
        for (size_t j = b; j < e; j++) {
            if (j > la && j < ra && isOp(t[j], "=")) {
                int d = 0;
                while (j < ra) {
                    if (t[j].type == TK::LPAREN || isOp(t[j], "<")) d++;
                    else if (t[j].type == TK::RPAREN || isOp(t[j], ">")) d--;
                    else if (d == 0 && isOp(t[j], ",")) break;
                    j++;
                }
                j--;
                continue;
            }
            o.push_back(t[j]);
        }
        return o;
    }

    // Tokens [b, e) with default arguments removed from the parameter list (lp, rp).
    std::vector<Token> stripDefaults(size_t b, size_t e, size_t lp, size_t rp) const {
        std::vector<Token> o;
        for (size_t j = b; j < e; j++) {
            if (j > lp && j < rp && isOp(t[j], "=")) {
                // skip to the `,` or `)` ending this parameter
                int d = 0;
                while (j < rp) {
                    if (t[j].type == TK::LPAREN || t[j].type == TK::LBRACE || isOp(t[j], "<")) d++;
                    else if (t[j].type == TK::RPAREN || t[j].type == TK::RBRACE || isOp(t[j], ">")) d--;
                    else if (d == 0 && isOp(t[j], ",")) break;
                    j++;
                }
                j--; // the loop's j++ lands on the `,` / `)`
                continue;
            }
            o.push_back(t[j]);
        }
        return o;
    }

    // `ret name(params) [const noexcept];` from a definition (no member-initializer list).
    std::vector<Token> protoOf(const Func& f) const {
        std::vector<Token> o;
        size_t stop = f.hasBody ? f.body : f.e;
        for (size_t j = f.b; j < stop; j++) {
            if (j > f.rp && isOp(t[j], ":")) break;
            if (j > f.rp && t[j].type == TK::SEMICOLON) break;
            if (f.qualB != SIZE_MAX && j >= f.qualB && j < f.nameIdx) continue; // drop `Ns .`
            o.push_back(t[j]);
        }
        while (!o.empty() && isTrivia(o.back())) o.pop_back();
        o.push_back(tk(TK::SEMICOLON, ";", t[f.rp].line));
        return o;
    }

    void emitFunc(const Func& f) {
        Piece base;
        base.wrap = f.wrap;
        base.conds = f.conds;
        auto withToks = [&](std::vector<Token> toks, std::vector<std::string> extra = {}) {
            Piece p = base;
            p.wrap.insert(p.wrap.end(), extra.begin(), extra.end());
            p.toks = std::move(toks);
            return p;
        };
        std::vector<Token> all(t.begin() + f.b, t.begin() + f.e);
        if (f.isStatic) { fp->src.push_back(withToks(all)); return; }
        if (!f.hasBody) { fp->decl.push_back(withToks(all)); return; }
        if (f.classMember) {
            (f.inBodies ? fp->bodies : fp->src).push_back(withToks(all));
            return;
        }
        std::vector<std::string> qualWrap;
        for (auto& q : f.qual) qualWrap.push_back("namespace " + q);
        bool ownProto = protoKeys.count(f.key) > 0;
        if (!ownProto) fp->decl.push_back(withToks(protoOf(f), qualWrap));
        // The prototype carries the default arguments; the definition must not repeat them.
        std::vector<Token> def = stripDefaults(f.b, f.e, f.lp, f.rp);
        (f.inBodies ? fp->bodies : fp->src).push_back(withToks(def));
    }

    void variable(size_t b, size_t e, const std::vector<size_t>& R, size_t p, bool isTemplate,
                  const std::unordered_set<std::string>& kw) {
        if (kw.count("extern")) { fp->decl.push_back(piece(b, e)); return; }
        if (kw.count("static")) { fp->src.push_back(piece(b, e)); return; }

        // Declarator end: first top-level `=`, `{`, `(` or `;`
        size_t init = e;
        bool ptr = false;
        {
            int ang = 0;
            for (size_t j = R[p]; j < e; j++) {
                if (isOp(t[j], "<")) ang++;
                else if (isOp(t[j], ">") && ang) ang--;
                else if (ang == 0 && isOp(t[j], "*")) ptr = true;
                else if (ang == 0 && (isOp(t[j], "=") || t[j].type == TK::LBRACE ||
                                      t[j].type == TK::LPAREN || t[j].type == TK::SEMICOLON)) {
                    init = j; break;
                }
            }
        }
        // A const object has internal linkage: the whole definition goes in the header.
        bool constObj = (kw.count("const") || kw.count("constexpr")) && !ptr;
        if (isTemplate || constObj || kw.count("inline")) { fp->bodies.push_back(piece(b, e)); return; }

        // Name, possibly qualified `Ns.var`
        size_t nameIdx = prevReal(t, init);
        while (nameIdx != SIZE_MAX && nameIdx > b && isOp(t[nameIdx], "]")) {
            // `I32 a[8]`: step back over the dimensions
            int d = 0;
            size_t j = nameIdx;
            for (; j > b; j--) {
                if (isOp(t[j], "]")) d++;
                else if (isOp(t[j], "[") && --d == 0) break;
            }
            nameIdx = prevReal(t, j);
        }
        std::vector<std::string> extra;
        size_t qualB = SIZE_MAX;
        {
            size_t q = nameIdx;
            while (q != SIZE_MAX) {
                size_t sep = prevReal(t, q);
                if (sep == SIZE_MAX || sep < b || t[sep].type != TK::DOT) break;
                size_t id = prevReal(t, sep);
                if (id == SIZE_MAX || id < b || t[id].type != TK::IDENT || !namespaces.count(t[id].value)) break;
                extra.insert(extra.begin(), "namespace " + t[id].value);
                q = id;
                qualB = id;
            }
        }
        if (nameIdx != SIZE_MAX && t[nameIdx].type == TK::IDENT) {
            if (qualB != SIZE_MAX) fp->exports.insert(nsNames.empty() ? t[qualB].value : nsNames[0]);
            else exportName(t[nameIdx].value);
        }

        // extern declaration: everything before the initializer, minus `Ns .`
        Piece d = piece(b, b, extra);
        int ln = t[R[0]].line;
        d.toks.push_back(tk(TK::IDENT, "extern", ln));
        d.toks.push_back(tk(TK::OTHER, " ", ln));
        for (size_t j = b; j < init; j++) {
            if (qualB != SIZE_MAX && j >= qualB && j < nameIdx) continue;
            if (isIdent(t[j], "unused")) continue;
            d.toks.push_back(t[j]);
        }
        while (!d.toks.empty() && isTrivia(d.toks.back())) d.toks.pop_back();
        d.toks.push_back(tk(TK::SEMICOLON, ";", ln));
        fp->decl.push_back(d);
        fp->src.push_back(piece(b, e));
    }
};

// Tokens for a list of pieces, merging neighbours that share wrappers and conditions.
static std::vector<Token> assemble(const std::vector<Piece>& ps) {
    std::vector<Token> o;
    const Piece* open = nullptr;
    auto close = [&](const Piece& p) {
        int ln = o.empty() ? 1 : o.back().line;
        for (size_t w = 0; w < p.wrap.size(); w++) {
            o.push_back(tk(TK::OTHER, "\n", ln));
            o.push_back(tk(TK::RBRACE, "}", ln));
        }
        for (size_t c = 0; c < p.conds.size(); c++) {
            o.push_back(tk(TK::OTHER, "\n", ln));
            o.push_back(tk(TK::PREPROCESSOR, "#endif", ln));
        }
    };
    for (auto& p : ps) {
        if (p.toks.empty()) continue;
        int ln = p.toks.front().line;
        if (!open || open->wrap != p.wrap || open->conds != p.conds) {
            if (open) close(*open);
            for (auto& chain : p.conds)
                for (auto& line : chain) {
                    o.push_back(tk(TK::OTHER, "\n", ln));
                    o.push_back(tk(TK::PREPROCESSOR, line, ln));
                }
            for (auto& w : p.wrap) {
                o.push_back(tk(TK::OTHER, "\n", ln));
                if (w.rfind("namespace ", 0) == 0) {
                    o.push_back(tk(TK::IDENT, "namespace", ln));
                    o.push_back(tk(TK::OTHER, " ", ln));
                    o.push_back(tk(TK::IDENT, w.substr(10), ln));
                } else {
                    o.push_back(tk(TK::IDENT, "extern", ln));
                    o.push_back(tk(TK::OTHER, " ", ln));
                    o.push_back(tk(TK::STRING, w.substr(7), ln));
                }
                o.push_back(tk(TK::OTHER, " ", ln));
                o.push_back(tk(TK::LBRACE, "{", ln));
            }
            open = &p;
        }
        // A line break before the piece puts it on its source line (#line markers)
        o.push_back(tk(TK::OTHER, "\n", ln > 1 ? ln - 1 : 1));
        o.insert(o.end(), p.toks.begin(), p.toks.end());
    }
    if (open) close(*open);
    o.push_back(tk(TK::OTHER, "\n", o.empty() ? 1 : o.back().line));
    return o;
}

} // namespace hl
// `s` without its #line directives and empty lines.
static std::string withoutLineDirectives(const std::string& s) {
    std::string res;
    res.reserve(s.size());
    for (size_t b = 0; b < s.size();) {
        size_t e = s.find('\n', b);
        e = e == std::string::npos ? s.size() : e + 1;
        if (s[b] != '\n' && s.compare(b, 6, "#line ") != 0) res.append(s, b, e - b);
        b = e;
    }
    return res;
}

static void writeIfChanged(const fs::path& p, const std::string& content) {
    // UHC_STABLE_HEADERS=1: a header whose #line numbers alone moved is kept, so adding a
    // line to one function body does not rebuild every file. Until that header changes for
    // real, errors and debug info pointing into it can be some lines off (a .cc never is).
    static const char* env = std::getenv("UHC_STABLE_HEADERS");
    static const bool stable = env && *env && std::string(env) != "0";
    std::error_code ec;
    if (fs::exists(p, ec)) {
        std::ifstream f(p, std::ios::binary);
        std::string old{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        if (old == content) return; // keep the mtime: make does not rebuild dependents
        if (stable && p.extension() == ".hh" &&
            withoutLineDirectives(old) == withoutLineDirectives(content)) return;
    }
    fs::create_directories(p.parent_path(), ec);
    writeFile(p.string(), content);
}

// `#include "..."` line for `to`, relative to the directory of `from`.
static std::string includeLine(const fs::path& from, const fs::path& to) {
    return "#include \"" + to.lexically_relative(from.parent_path()).generic_string() + "\"\n";
}

// `pre` (whole lines) before a transpiled file, then a #line directive so the output's
// own lines keep mapping to the source.
static std::string prependLines(const std::string& pre, const std::string& out,
                                const std::string& sourceName) {
    if (pre.empty()) return out;
    std::string esc;
    for (char c : sourceName) {
        if (c == '\\' || c == '"') esc += '\\';
        esc += c;
    }
    return pre + "#line 1 \"" + esc + "\"\n" + out;
}

// Transpile every .uhc of a headerless project; returns false on error.
// Generated header of one headerless file and the names it exports.
struct GenHeader {
    fs::path hh;
    std::unordered_set<std::string> exports;
};

// `stems`: every project .uhc / .uhh (an #include of one is dropped: the generated
// headers already provide it). `projectHeaders`: transpiled hand-written headers
// (.hh of a .uhh) that the generated layers include after the forward declarations.
static bool runHeaderless(const std::vector<fs::path>& files, const fs::path& inRoot,
                          const fs::path& outRoot, const std::unordered_set<std::string>& stems,
                          const std::vector<fs::path>& projectHeaders,
                          const std::unordered_set<std::string>& ns,
                          const std::unordered_set<std::string>& userToString,
                          const std::unordered_map<std::string, LambdaReg>& lambdas, bool verbose,
                          std::vector<GenHeader>& generated) {

    std::vector<hl::FileParts> parts(files.size());
    for (size_t i = 0; i < files.size(); i++) {
        auto& fp = parts[i];
        fp.path = files[i];
        fs::path rel = files[i].lexically_relative(inRoot);
        rel.replace_extension("");
        fp.rel = rel.generic_string();
        auto toks = Lexer(readFile(files[i].string())).tokenize();
        std::unordered_set<std::string> local;
        auto processed = lowerClasses(injectImplicitSemicolons(toks), local);
        hl::Splitter(processed, fp, stems, ns).run();
        for (auto& ti : fp.types) ti.file = i;
    }

    auto emit = [&](std::vector<Token> toks, size_t fi) -> std::string {
        bool any = false;
        for (auto& x : toks) if (!isWSTok(x)) { any = true; break; }
        if (!any) return "";
        toks.push_back({TK::END, "", toks.back().line});
        auto info = collectNSInfo(toks);
        return Transpiler(toks, ns, info, userToString, lambdas,
                          lineDirectiveName(parts[fi].path)).run() + "\n";
    };

    fs::path gen      = outRoot / "__uhc";
    fs::path fwdPath  = gen / "fwd.hh";
    fs::path typePath = gen / "types.hh";
    auto declPath = [&](size_t i) { return gen / (parts[i].rel + ".decl.hh"); };
    auto hhPath   = [&](size_t i) { return outRoot / (parts[i].rel + ".hh"); };
    auto ccPath   = [&](size_t i) { return outRoot / (parts[i].rel + ".cc"); };

    // --- __uhc/fwd.hh -----------------------------------------------------
    std::string fwd = "#pragma once\n";
    for (size_t i = 0; i < parts.size(); i++) {
        std::vector<Token> sh;
        for (auto& x : parts[i].shared) {
            sh.push_back({TK::OTHER, "\n", x.line > 1 ? x.line - 1 : 1});
            sh.push_back(x);
        }
        if (!sh.empty()) sh.push_back({TK::OTHER, "\n", sh.back().line});
        fwd += emit(sh, i);
    }
    for (size_t i = 0; i < parts.size(); i++) fwd += emit(hl::assemble(parts[i].fwdDecls), i);
    // Hand-written headers see the generated types as forward declarations
    for (auto& h : projectHeaders) fwd += includeLine(fwdPath, h);
    for (size_t i = 0; i < parts.size(); i++) fwd += emit(hl::assemble(parts[i].enums), i);
    for (size_t i = 0; i < parts.size(); i++) fwd += emit(hl::assemble(parts[i].aliases), i);
    writeIfChanged(fwdPath, fwd);

    // --- __uhc/<file>.decl.hh ---------------------------------------------
    for (size_t i = 0; i < parts.size(); i++) {
        fs::path p = declPath(i);
        writeIfChanged(p, "#pragma once\n" + includeLine(p, fwdPath) +
                          emit(hl::assemble(parts[i].decl), i));
    }

    // --- __uhc/types.hh: types sorted by dependency -------------------------
    std::vector<hl::TypeItem*> all;
    for (auto& fp : parts) for (auto& ti : fp.types) all.push_back(&ti);
    std::unordered_map<std::string, std::vector<size_t>> byName;
    for (size_t k = 0; k < all.size(); k++) byName[all[k]->name].push_back(k);
    auto depsOf = [&](size_t k, bool hardOnly) {
        std::vector<size_t> d;
        auto add = [&](const std::unordered_set<std::string>& names) {
            for (auto& n : names) {
                auto it = byName.find(n);
                if (it == byName.end()) continue;
                for (size_t j : it->second) if (j != k) d.push_back(j);
            }
        };
        add(all[k]->hard);
        if (!hardOnly) add(all[k]->soft);
        return d;
    };
    std::vector<bool>   done(all.size(), false);
    std::vector<size_t> order;
    while (order.size() < all.size()) {
        size_t pick = SIZE_MAX;
        for (int pass = 0; pass < 2 && pick == SIZE_MAX; pass++)
            for (size_t k = 0; k < all.size() && pick == SIZE_MAX; k++) {
                if (done[k]) continue;
                bool ok = true;
                for (size_t j : depsOf(k, pass == 1)) if (!done[j]) { ok = false; break; }
                if (ok) pick = k;
            }
        if (pick == SIZE_MAX) {
            std::cerr << "Error: types contain each other by value (infinite size):";
            for (size_t k = 0; k < all.size(); k++)
                if (!done[k]) std::cerr << " " << all[k]->id;
            std::cerr << "\n  Hold one of them through a pointer.\n";
            return false;
        }
        done[pick] = true;
        order.push_back(pick);
    }
    std::string types = "#pragma once\n" + includeLine(typePath, fwdPath);
    for (size_t i = 0; i < parts.size(); i++) types += includeLine(typePath, declPath(i));
    for (size_t k : order) types += emit(hl::assemble({all[k]->piece}), all[k]->file);
    writeIfChanged(typePath, types);

    // --- <file>.hh and <file>.cc -------------------------------------------
    for (size_t i = 0; i < parts.size(); i++) {
        fs::path hh = hhPath(i);
        std::string h = "#pragma once\n" + includeLine(hh, typePath) +
                        emit(hl::assemble(parts[i].bodies), i);
        // Template / inline bodies of the files this one uses
        for (size_t j = 0; j < parts.size(); j++) {
            if (j == i) continue;
            for (auto& n : parts[j].exports)
                if (parts[i].idents.count(n)) { h += includeLine(hh, hhPath(j)); break; }
        }
        writeIfChanged(hh, h);
        fs::path cc = ccPath(i);
        writeIfChanged(cc, includeLine(cc, hh) + emit(hl::assemble(parts[i].src), i));
        if (verbose) std::cout << parts[i].path.string() << "  ->  " << cc.string() << " + .hh\n";
        generated.push_back({hh, parts[i].exports});
    }
    return true;
}

int main(int argc, char* argv[]) {
    if (argc >= 2 && std::string(argv[1]) == "--lsp")
        return runLanguageServer(argc, argv);

    std::vector<fs::path>    includeDirs;
    std::vector<fs::path>    userIncludeDirs; // -I dirs only, not the stdlib prefix
    std::vector<std::string> positional;
    std::vector<std::string> compilerFlags;
    std::string outputBinary;
    bool preserveSource = false;
    bool verbose        = false;

    static const std::unordered_set<std::string> twoArgFlags = {
        "-framework", "-isystem", "-arch", "-target", "-x",
        "-include", "-MF", "-MT", "-iframework", "-isysroot", "-rpath"
    };

    for (int a = 1; a < argc; a++) {
        std::string arg = argv[a];
        if (arg == "--version") {
            std::cout << "unholyc " UHC_VERSION(UHC_COMMIT) "\n";
            return 0;
        } else if (arg == "-v") {
            verbose = true;
        } else if (arg == "--preserve-source") {
            preserveSource = true;
        } else if (arg == "--overlay" && a + 2 < argc) {
            std::error_code ec;
            g_overlayPath   = fs::weakly_canonical(argv[++a], ec).string();
            g_overlaySource = argv[++a];
        } else if (arg == "-o" && a + 1 < argc) {
            outputBinary = argv[++a];
        } else if (arg.size() >= 2 && arg[0] == '-' && arg[1] == 'I') {
            std::string dirStr = arg.substr(2);
            if (dirStr.empty() && a + 1 < argc) {
                dirStr = argv[++a];
                compilerFlags.push_back("-I" + dirStr);
            } else {
                compilerFlags.push_back(arg);
            }
            fs::path dir = dirStr;
            if (!fs::is_directory(dir)) {
                std::cerr << "Warning: -I path is not a directory: " << dir << "\n";
            } else {
                includeDirs.push_back(dir);
                userIncludeDirs.push_back(dir);
            }
        } else if (arg.size() >= 2 && arg[0] == '-' && arg[1] == 'L') {
            std::string dirStr = arg.substr(2);
            if (dirStr.empty() && a + 1 < argc) {
                dirStr = argv[++a];
                compilerFlags.push_back("-L" + dirStr);
            } else {
                compilerFlags.push_back(arg);
            }
        } else if (!arg.empty() && arg[0] == '-') {
            if (arg == "-ffreestanding") g_freestanding = true; // still passed to the compiler
            compilerFlags.push_back(arg);
            if (twoArgFlags.count(arg) && a + 1 < argc)
                compilerFlags.push_back(argv[++a]);
        } else {
            positional.push_back(arg);
        }
    }

    bool driverMode = !outputBinary.empty();

    // Auto-detect UHC stdlib prefix: UHC_HOME env > binary sibling > $HOME/.local > /usr/local
    // Not in freestanding mode: libuhc and its headers need a hosted libc.
    if (!g_freestanding) {
        fs::path prefix = findStdlibPrefix(argv[0]);

        if (!prefix.empty()) {
            fs::path incDir = prefix / "include";
            fs::path libDir = prefix / "lib";
            if (fs::is_directory(incDir))
                includeDirs.push_back(incDir);
            if (driverMode) {
                bool hasLuhc = std::find(compilerFlags.begin(), compilerFlags.end(), "-luhc") != compilerFlags.end();
                compilerFlags.insert(compilerFlags.begin(), "-I" + incDir.string());
                compilerFlags.insert(compilerFlags.begin() + 1, "-L" + libDir.string());
                if (!hasLuhc) compilerFlags.push_back("-luhc");
#if defined(_WIN32)
                // libuhc's networking needs Winsock; it has to come after -luhc.
                compilerFlags.push_back("-lws2_32");
#endif
            }
        }
    }

    if (driverMode && positional.size() < 1) {
        std::cerr << "Usage: unholyc <input_dir_or_file> -o <output> [flags...] [--preserve-source]\n";
        return 1;
    }
    if (!driverMode && positional.size() < 2) {
        std::cerr << "Usage: unholyc <input_dir_or_file> <output_dir> [-I<include_dir> ...]\n";
        return 1;
    }

    fs::path inRoot  = positional[0];
    fs::path outRoot;
    if (driverMode) {
        // Timestamp plus a random suffix: parallel invocations must not share a directory.
        auto ts  = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch()).count();
        outRoot  = fs::temp_directory_path() /
                   ("uhc_" + std::to_string(ts) + "_" + std::to_string(std::random_device{}()));
    } else {
        outRoot  = fs::absolute(fs::path(positional[1]));
    }

    // Accept a single file as input: use its parent as the scan root but only
    // compile that one file in the main processing loop.
    fs::path singleInputFile;
    if (fs::is_regular_file(inRoot)) {
        singleInputFile = fs::canonical(inRoot);
        inRoot          = singleInputFile.parent_path();
    } else if (!fs::is_directory(inRoot)) {
        std::cerr << "Error: " << inRoot << " is not a file or directory\n";
        return 1;
    }

    inRoot = fs::canonical(inRoot);

    // Headers are optional, per file. foo.uhh beside foo.uhc is foo's hand-written
    // header (both transpiled as written); a .uhh with no .uhc twin is a facade header.
    // Every other .uhc gets generated headers (see runHeaderless).
    auto inGenDir = [&](const fs::path& path) {
        auto rel = path.lexically_relative(inRoot).generic_string();
        return rel.rfind("__uhc/", 0) == 0;
    };
    auto twinOf = [](fs::path p, const char* ext) { return p.replace_extension(ext); };
    std::set<fs::path> uhhFiles;
    std::vector<fs::path> uhcFiles;
    forEachFile(inRoot, outRoot, [&](const fs::path& path) {
        if (inGenDir(path)) return;
        if (path.extension() == ".uhh") uhhFiles.insert(path);
        else if (path.extension() == ".uhc") uhcFiles.push_back(path);
    });
    std::vector<fs::path> headerlessFiles;
    std::set<fs::path>    pairedSources; // .uhc with a hand-written .uhh
    std::unordered_set<std::string> projectStems;
    for (auto& f : uhcFiles) {
        projectStems.insert(f.stem().string());
        if (uhhFiles.count(twinOf(f, ".uhh"))) pairedSources.insert(f);
        else headerlessFiles.push_back(f);
    }
    std::sort(headerlessFiles.begin(), headerlessFiles.end());
    // `unholyc file.uhc -o bin`: build that file alone (e.g. one of several examples in a
    // directory). Transpile-only keeps the whole project: editors preview one file of it.
    if (driverMode && !singleInputFile.empty() &&
        std::find(headerlessFiles.begin(), headerlessFiles.end(), singleInputFile) != headerlessFiles.end())
        headerlessFiles = { singleInputFile };
    // Only the named file (no copies of other C/C++ files): legacy projects, and the driver
    bool singleOnly = !singleInputFile.empty() && (headerlessFiles.empty() || driverMode);
    // Hand-written headers the generated layers include: every .uhh that does not
    // itself include a .uhc (a facade over generated headers would include them back).
    std::vector<fs::path> projectHeaders;
    for (auto& h : uhhFiles) {
        projectStems.insert(h.stem().string());
        bool facade = false;
        for (auto& tok : Lexer(readFile(h.string())).tokenize())
            if (tok.type == TK::PREPROCESSOR && tok.value.find("include") != std::string::npos &&
                (tok.value.find(".uhc\"") != std::string::npos || tok.value.find(".uhc>") != std::string::npos))
                facade = true;
        if (!facade) projectHeaders.push_back(relativeOutputPath(h, inRoot, outRoot));
    }
    fs::path fwdHeader = outRoot / "__uhc" / "fwd.hh";

    std::unordered_set<std::string> globalNS;
    std::unordered_set<std::string> globalUserToStringNS;

    auto scanDir = [&](const fs::path& dir) {
        forEachFile(dir, outRoot, [&](const fs::path& path) {
            auto ext = path.extension().string();
            if (ext == ".uhc" || ext == ".uhh" ||
                ext == ".hh"  || ext == ".h"   || ext == ".hpp") {
                auto src    = readFile(path.string());
                auto tokens = Lexer(src).tokenize();
                auto ns     = collectNamespaces(tokens);
                globalNS.insert(ns.begin(), ns.end());
                auto sn     = collectSelfNamespaces(tokens);
                g_selfNamespaces.insert(sn.begin(), sn.end());
                // Hand-written C/C++ headers keep their classes' by-value parameters.
                if (ext == ".uhc" || ext == ".uhh" || ext == ".hh") {
                    auto cn = collectClassNames(tokens);
                    g_classes.insert(cn.begin(), cn.end());
                }
                auto info   = collectNSInfo(tokens);
                // Only treat toString as user-defined when found in UHC source files
                // (.uhh/.uhc). Compiled .hh headers may contain auto-generated toString
                // methods from a previous build — scanning those would incorrectly suppress
                // toString auto-generation for the same namespace in the current build.
                if (ext == ".uhh" || ext == ".uhc") {
                    for (auto& [name, ni] : info)
                        if (ni.hasUserToString) globalUserToStringNS.insert(name);
                }
            }
        });
    };

    scanDir(inRoot);
    for (auto& incDir : includeDirs)
        scanDir(incDir);
    for (auto& c : g_classes) globalNS.erase(c); // classes shadow same-named namespaces

    // Pre-collect lambda declarations from all .uhh files so trailing-lambda
    // syntax works when the function is defined in an included header.
    std::unordered_map<std::string, LambdaReg> globalLambdas;
    auto scanLambdas = [&](const fs::path& dir) {
        forEachFile(dir, outRoot, [&](const fs::path& path) {
            auto ext = path.extension().string();
            if (ext != ".uhh" && ext != ".hh" && ext != ".uhc")
                return; // don't read assets, objects, ...
            auto src    = readFile(path.string());
            auto tokens = Lexer(src).tokenize();
            if (ext == ".uhh" || ext == ".uhc") {
                auto decls = collectLambdaDecls(tokens);
                globalLambdas.insert(decls.begin(), decls.end());
            } else if (ext == ".hh") {
                auto decls = collectLambdaDeclsFromHH(tokens);
                globalLambdas.insert(decls.begin(), decls.end());
            }
        });
    };
    scanLambdas(inRoot);
    for (auto& incDir : includeDirs)
        scanLambdas(incDir);
    for (auto& [key, lr] : globalLambdas) {
        const std::string& c = lr.calleeName;
        size_t p = c.rfind("::");
        g_lambdaCallees.insert(p == std::string::npos ? c : c.substr(p + 2));
    }

    static const std::unordered_set<std::string> copyExts = {
        ".c", ".cpp", ".cc", ".h", ".hpp", ".hh"
    };

    std::unordered_set<std::string> writtenOutputs;

    std::vector<GenHeader> generated;
    if (!headerlessFiles.empty() &&
        !runHeaderless(headerlessFiles, inRoot, outRoot, projectStems, projectHeaders, globalNS,
                       globalUserToStringNS, globalLambdas, verbose, generated))
        return 1;

    forEachFile(inRoot, outRoot, [&](const fs::path& path) {
        auto ext     = path.extension().string();
        if (inGenDir(path)) return;                     // generated headers of an earlier run
        if (ext == ".uhc" && !pairedSources.count(path)) return; // headerless: done above
        if (singleOnly && path != singleInputFile && path != twinOf(singleInputFile, ".uhh")) return;
        if (ext != ".uhc" && ext != ".uhh" && !copyExts.count(ext)) return;

        auto outPath = relativeOutputPath(path, inRoot, outRoot);
        fs::create_directories(outPath.parent_path());
        writtenOutputs.insert(outPath.lexically_normal().string());

        if (ext == ".uhc" || ext == ".uhh") {
            auto src      = readFile(path.string());
            auto tokens   = Lexer(src).tokenize();
            auto fileInfo = collectNSInfo(tokens);
            auto output   = transpile(tokens, globalNS, fileInfo, globalUserToStringNS, globalLambdas,
                                      lineDirectiveName(path));
            // Mixed project: a hand-written header sees the generated types (forward
            // declared); its source gets the generated headers of the files it uses.
            std::string pre;
            if (!generated.empty()) {
                // `#pragma once` first: fwd.hh includes this header back, which must
                // be a no-op (a class cannot be defined twice)
                if (ext == ".uhh" && fs::exists(twinOf(path, ".uhc")))
                    pre = "#pragma once\n" + includeLine(outPath, fwdHeader);
                if (ext == ".uhc") {
                    std::unordered_set<std::string> idents;
                    for (auto& tok : tokens) if (tok.type == TK::IDENT) idents.insert(tok.value);
                    for (auto& g : generated)
                        for (auto& n : g.exports)
                            if (idents.count(n)) { pre += includeLine(outPath, g.hh); break; }
                }
            }
            writeFile(outPath.string(), prependLines(pre, output, lineDirectiveName(path)));
            if (verbose) std::cout << path.string() << "  ->  " << outPath.string() << "\n";
        } else {
            // A .cc / .hh next to a .uhc / .uhh of the same name is that file's output
            // from an earlier run (e.g. `unholyc src/ src/`): it is regenerated, and
            // copying the stale one could overwrite the fresh output.
            if (ext == ".cc" || ext == ".hh") {
                fs::path twin = path;
                twin.replace_extension(".uhc");
                if (!fs::exists(twin) && ext == ".hh") twin.replace_extension(".uhh");
                if (fs::exists(twin)) {
                    if (verbose) std::cout << path.string() << "  (skipped, generated from " << twin.filename().string() << ")\n";
                    return;
                }
            }
            // Output dir == input dir: the file is already where it belongs.
            std::error_code ec;
            if (fs::exists(outPath) && fs::equivalent(path, outPath, ec)) return;
            fs::copy_file(path, outPath, fs::copy_options::overwrite_existing);
            if (verbose) std::cout << path.string() << "  ->  " << outPath.string() << " (copied)\n";
        }
    });

    // Transpile .uhh headers from user -I dirs into the output tree, keeping their
    // path relative to the include dir, so `#include "a/b.uhh"` (rewritten to
    // "a/b.hh") resolves against the output root. Headers already produced from
    // the input tree win over same-named ones from include dirs.
    for (auto& incDir : userIncludeDirs) {
        fs::path incRoot = fs::canonical(incDir);
        forEachFile(incRoot, outRoot, [&](const fs::path& path) {
            if (path.extension() != ".uhh") return;
            auto outPath = relativeOutputPath(path, incRoot, outRoot);
            auto key     = outPath.lexically_normal().string();
            if (writtenOutputs.count(key)) {
                if (verbose) std::cout << path.string() << "  (skipped, " << outPath.string() << " already generated)\n";
                return;
            }
            writtenOutputs.insert(key);
            fs::create_directories(outPath.parent_path());
            auto src      = readFile(path.string());
            auto tokens   = Lexer(src).tokenize();
            auto fileInfo = collectNSInfo(tokens);
            auto output   = transpile(tokens, globalNS, fileInfo, globalUserToStringNS, globalLambdas,
                                      lineDirectiveName(path));
            writeFile(outPath.string(), output);
            if (verbose) std::cout << path.string() << "  ->  " << outPath.string() << "\n";
        });
    }

    if (!driverMode)
        return 0;

    // --- compiler driver ---
    if (!fs::exists(outRoot)) {
        std::cerr << "Error: no .uhc sources found in " << positional[0] << "\n";
        return 1;
    }
    std::vector<std::string> sources;
    std::ostringstream       autoIncludes;
    autoIncludes << " -I\"" << outRoot.string() << "\"";
    for (auto& e : fs::recursive_directory_iterator(outRoot)) {
        if (e.is_directory())
            autoIncludes << " -I\"" << e.path().string() << "\"";
        else if (e.path().extension() == ".cc" || e.path().extension() == ".cpp")
            sources.push_back("\"" + e.path().string() + "\""); // .cpp: C++ copied from the input
    }

    const char* envCxx = std::getenv("CXX");
    std::string cxx    = (envCxx && *envCxx) ? envCxx : "c++";

    std::ostringstream cmd;
    cmd << cxx << " -std=c++17";
    cmd << autoIncludes.str();
    for (auto& s : sources)      cmd << " " << s;
    for (auto& f : compilerFlags) cmd << " " << shellQuote(f);
    cmd << " -o \"" << outputBinary << "\"";

    if (verbose) std::cout << cmd.str() << "\n";

    int ret = std::system(cmd.str().c_str());

    if (!preserveSource)
        fs::remove_all(outRoot);

    return ret == 0 ? 0 : 1;
}
