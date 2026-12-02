#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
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

enum class TK {
    IDENT,
    NUMBER,
    STRING,
    CHAR_LIT,
    LINE_COMMENT,
    BLOCK_COMMENT,
    PREPROCESSOR,
    DOT,
    SCOPE,
    LBRACE,
    RBRACE,
    LPAREN,
    RPAREN,
    SEMICOLON,
    OTHER,
    END
};

struct Token {
    TK          type;
    std::string value;
    int         line;
};

class Lexer {
    const std::string& src;
    size_t pos  = 0;
    int    line = 1;

    char peek(int off = 0) const {
        size_t i = pos + off;
        return i < src.size() ? src[i] : '\0';
    }

    char advance() {
        char c = src[pos++];
        if (c == '\n') line++;
        return c;
    }

    std::string readUntil(const std::string& end) {
        std::string val;
        while (pos < src.size()) {
            if (src.compare(pos, end.size(), end) == 0) {
                for (size_t i = 0; i < end.size(); i++) val += advance();
                return val;
            }
            val += advance();
        }
        return val;
    }

    std::string readLineRest() {
        std::string val;
        while (pos < src.size() && peek() != '\n') val += advance();
        return val;
    }

    Token lexString(char delim) {
        std::string val(1, advance());
        while (pos < src.size() && peek() != delim) {
            if (peek() == '\\') val += advance();
            if (pos < src.size()) val += advance();
        }
        if (pos < src.size()) val += advance();
        return { delim == '"' ? TK::STRING : TK::CHAR_LIT, val, line };
    }

    Token lexNumber() {
        std::string val;
        if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X')) {
            val += advance(); val += advance();
            while (std::isxdigit((unsigned char)peek())) val += advance();
        } else {
            while (std::isdigit((unsigned char)peek())) val += advance();
            if (peek() == '.') {
                val += advance();
                while (std::isdigit((unsigned char)peek())) val += advance();
            }
            if (peek() == 'e' || peek() == 'E') {
                val += advance();
                if (peek() == '+' || peek() == '-') val += advance();
                while (std::isdigit((unsigned char)peek())) val += advance();
            }
        }
        while (peek() == 'f' || peek() == 'F' ||
               peek() == 'u' || peek() == 'U' ||
               peek() == 'l' || peek() == 'L') val += advance();
        return { TK::NUMBER, val, line };
    }

    Token lexIdent() {
        std::string val;
        while (std::isalnum((unsigned char)peek()) || peek() == '_') val += advance();
        return { TK::IDENT, val, line };
    }

public:
    explicit Lexer(const std::string& source) : src(source) {}

    std::vector<Token> tokenize() {
        std::vector<Token> tokens;

        while (pos < src.size()) {
            if (std::isspace((unsigned char)peek())) {
                std::string ws;
                while (pos < src.size() && std::isspace((unsigned char)peek())) {
                    ws += advance();
                }
                tokens.push_back({ TK::OTHER, ws, line });
                continue;
            }

            char c = peek();
            int  l = line;

            if (c == '/' && peek(1) == '/') {
                advance(); advance();
                std::string val = "//" + readLineRest();
                tokens.push_back({ TK::LINE_COMMENT, val, l });
                continue;
            }

            if (c == '/' && peek(1) == '*') {
                advance(); advance();
                std::string val = "/*" + readUntil("*/");
                tokens.push_back({ TK::BLOCK_COMMENT, val, l });
                continue;
            }

            if (c == '#') {
                std::string val = readLineRest();
                // Backslash-newline continues the directive (multi-line #define):
                // keep it as a single token so the macro body is passed through untouched.
                while (pos < src.size()) {
                    size_t e = val.find_last_not_of('\r');
                    if (e == std::string::npos || val[e] != '\\') break;
                    val += advance(); // the newline
                    val += readLineRest();
                }
                tokens.push_back({ TK::PREPROCESSOR, val, l });
                continue;
            }

            if (c == '"' || c == '\'') {
                tokens.push_back(lexString(c));
                continue;
            }

            if (std::isdigit((unsigned char)c) || (c == '.' && std::isdigit((unsigned char)peek(1)))) {
                tokens.push_back(lexNumber());
                continue;
            }

            if (std::isalpha((unsigned char)c) || c == '_') {
                tokens.push_back(lexIdent());
                continue;
            }

            if (c == ':' && peek(1) == ':') {
                advance(); advance();
                tokens.push_back({ TK::SCOPE, "::", l });
                continue;
            }

            if (c == '+' && peek(1) == '+') {
                advance(); advance();
                tokens.push_back({ TK::OTHER, "++", l });
                continue;
            }

            if (c == '-' && peek(1) == '-') {
                advance(); advance();
                tokens.push_back({ TK::OTHER, "--", l });
                continue;
            }

            advance();
            TK t = TK::OTHER;
            switch (c) {
                case '.': t = TK::DOT;       break;
                case '{': t = TK::LBRACE;    break;
                case '}': t = TK::RBRACE;    break;
                case '(': t = TK::LPAREN;    break;
                case ')': t = TK::RPAREN;    break;
                case ';': t = TK::SEMICOLON; break;
                default:  break;
            }
            tokens.push_back({ t, std::string(1, c), l });
        }

        tokens.push_back({ TK::END, "", line });
        return tokens;
    }
};

static const std::unordered_map<std::string, std::string> TYPE_MAP = {
    { "U0",   "void"               },
    { "U8",   "unsigned char"      },
    { "U16",  "unsigned short"     },
    { "U32",  "unsigned int"       },
    { "U64",  "unsigned long long" },
    { "I8",   "char"               },
    { "I16",  "short"              },
    { "I32",  "int"                },
    { "I64",  "long long"          },
    { "F32",  "float"              },
    { "F64",  "double"             },
    { "F128", "long double"        },
};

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
    "deprecated","operator","sizeof","alignof","case","export"
};

static std::vector<Token> injectImplicitSemicolons(const std::vector<Token>& tokens) {
    std::vector<Token> out;
    out.reserve(tokens.size() + 64);

    int  lastReal        = -1;
    bool lastRParenWasCF = false;
    int  parenDepth      = 0;
    std::vector<bool> cfParenStack;
    // true = initializer list  {}; false = code block {}
    std::vector<bool> initBraceStack;
    // true = this brace is the body of a `do`
    std::vector<bool> doBraceStack;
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
                       (t.value == "]" || t.value == "++" || t.value == "--");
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
        if (next.type == TK::LBRACE &&
            (prev.type == TK::IDENT || prev.type == TK::RPAREN))
            return true;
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
                (prev.type == TK::OTHER && prev.value == "]") ||
                (prev.type == TK::RPAREN && !lastRParenWasCF) ||
                (prev.type == TK::IDENT &&
                 !STMT_START_KW.count(prev.value) &&
                 !NO_SEMI_KW.count(prev.value) &&
                 !PREFIX_KW.count(prev.value)));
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
                } else {
                    isInit = true; // OTHER (=, ,, [, etc.), LBRACE, LPAREN, ...
                }
            }
            initBraceStack.push_back(isInit);
            doBraceStack.push_back(isDo);
        } else if (tok.type == TK::RBRACE) {
            if (!initBraceStack.empty()) initBraceStack.pop_back();
            if (!doBraceStack.empty()) {
                afterDoBlock = doBraceStack.back();
                doBraceStack.pop_back();
            }
        }

        out.push_back(tok);

        // Update lastReal for meaningful tokens
        if (real) {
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

class Transpiler {
    const std::vector<Token>&              tokens;
    const std::unordered_set<std::string>& namespaces;
    const std::unordered_map<std::string, NSInfo>& fileNSInfo;
    const std::unordered_set<std::string>& globalUserToStringNS;

    std::ostringstream out;
    std::ostringstream preamble;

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
        dst << "#include <type_traits>\n";
        for (auto& sw : swizzleOrder) {
            dst << "#ifndef UHC_SWIZZLE_" << sw << "\n"
                << "#define UHC_SWIZZLE_" << sw << "\n"
                << "template<typename T> inline auto __uhc_sw_" << sw
                << "(T&& v, int) -> decltype((v." << sw << ")) { return v." << sw << "; }\n"
                << "template<typename T> inline auto __uhc_sw_" << sw
                << "(T&& v, long) { return std::remove_reference_t<T>{";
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

    ExtractedBody extractBody(size_t& i) {
        ExtractedBody result;

        i++;

        size_t j = nextNonWS(i);

        if (j < tokens.size() && tokens[j].type == TK::LPAREN) {
            size_t save_j = j;
            j++;
            std::vector<std::string> params;
            bool valid = true;
            while (true) {
                j = nextNonWS(j);
                if (j >= tokens.size() || tokens[j].type == TK::END) { valid = false; break; }
                if (tokens[j].type == TK::RPAREN) { j++; break; }
                if (tokens[j].type == TK::OTHER && tokens[j].value == ",") { j++; continue; }
                if (tokens[j].type == TK::IDENT) {
                    params.push_back(tokens[j].value);
                    j++;
                } else {
                    valid = false; break;
                }
            }
            if (valid) {
                size_t j2 = nextNonWS(j);
                if (j2 < tokens.size() && tokens[j2].type == TK::OTHER && tokens[j2].value == "-") {
                    size_t j3 = nextNonWS(j2 + 1);
                    if (j3 < tokens.size() && tokens[j3].type == TK::OTHER && tokens[j3].value == ">") {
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
        while (i < tokens.size()) {
            const Token& t = tokens[i];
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
        out << "[&](";
        // argCTypes may be empty when the registry came from a compiled .hh;
        // fall back to the header's parameter count so params are still emitted.
        size_t paramCount = reg.argCTypes.empty()
            ? eb.headerParams.size()
            : reg.argCTypes.size();
        for (size_t k = 0; k < paramCount; k++) {
            if (k > 0) out << ", ";
            out << "auto";
            if (k < eb.headerParams.size()) out << " " << eb.headerParams[k];
        }
        out << ") {" << transpileTokensToString(eb.bodyTokens) << "}";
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
                    std::string newFmt = tok.value;
                    size_t p = 0;
                    while ((p = newFmt.find("%T", p)) != std::string::npos) {
                        newFmt.replace(p, 2, "%s"); p += 2;
                    }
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
                    buf << "String::It(" << tok.value << ")";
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
                }
                buf << val; i++; continue;
            }

            if (tok.type == TK::SCOPE) { buf << "::"; i++; continue; }
            if (tok.type == TK::DOT)   { buf << tok.value; i++; continue; }

            if (tok.type == TK::IDENT) {
                const std::string& v = tok.value;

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
                    } else if (!prevMeaningfulIs(i, "namespace")) {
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
        preamble << "#include <stdio.h>\n"
                 << "#ifndef UHC_TOSTRING_DEFINED\n"
                 << "#define UHC_TOSTRING_DEFINED\n"
                 << "template<typename T> inline const char* uhc_tostring(const T&) { return \"[object]\"; }\n"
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
                    if (it != fileNSInfo.end() && it->second.hasSelf &&
                        !it->second.isTemplate &&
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
                        !emittedUhcToString.count(closingNS)) {
                        emittedUhcToString.insert(closingNS);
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
                        std::string newFmt = tok.value;
                        size_t p = 0;
                        while ((p = newFmt.find("%T", p)) != std::string::npos) {
                            newFmt.replace(p, 2, "%s");
                            p += 2;
                        }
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
                    out << "String::It(" << tok.value << ")";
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

                if (v == "deprecated") {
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

                if (v == "unused") {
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
                    } else if (!prevMeaningfulIs(i, "namespace")) {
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
        return preamble.str() + outStr;
    }
};

std::string transpile(const std::vector<Token>& tokens,
                      const std::unordered_set<std::string>& namespaces,
                      const std::unordered_map<std::string, NSInfo>& fileNSInfo,
                      const std::unordered_set<std::string>& globalUserToStringNS,
                      const std::unordered_map<std::string, LambdaReg>& externalLambdas = {},
                      const std::string& sourceName = "") {
    auto processed = injectImplicitSemicolons(tokens);
    return Transpiler(processed, namespaces, fileNSInfo, globalUserToStringNS, externalLambdas,
                      sourceName).run();
}

static std::string readFile(const std::string& path) {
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
static fs::path selfExePath(const char* argv0) {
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

int main(int argc, char* argv[]) {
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
            compilerFlags.push_back(arg);
            if (twoArgFlags.count(arg) && a + 1 < argc)
                compilerFlags.push_back(argv[++a]);
        } else {
            positional.push_back(arg);
        }
    }

    bool driverMode = !outputBinary.empty();

    // Auto-detect UHC stdlib prefix: UHC_HOME env > binary sibling > $HOME/.local > /usr/local
    {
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
            fs::path bin = selfExePath(argv[0]);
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

    // Pre-collect lambda declarations from all .uhh files so trailing-lambda
    // syntax works when the function is defined in an included header.
    std::unordered_map<std::string, LambdaReg> globalLambdas;
    auto scanLambdas = [&](const fs::path& dir) {
        forEachFile(dir, outRoot, [&](const fs::path& path) {
            auto ext = path.extension().string();
            if (ext != ".uhh" && ext != ".hh") return; // don't read assets, objects, ...
            auto src    = readFile(path.string());
            auto tokens = Lexer(src).tokenize();
            if (ext == ".uhh") {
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

    static const std::unordered_set<std::string> copyExts = {
        ".c", ".cpp", ".cc", ".h", ".hpp", ".hh"
    };

    std::unordered_set<std::string> writtenOutputs;

    forEachFile(inRoot, outRoot, [&](const fs::path& path) {
        if (!singleInputFile.empty() && path != singleInputFile) return;
        auto ext     = path.extension().string();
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
            writeFile(outPath.string(), output);
            if (verbose) std::cout << path.string() << "  ->  " << outPath.string() << "\n";
        } else {
            // A .cc / .hh next to a .uhc / .uhh of the same name is that file's output
            // from an earlier run (e.g. `unholyc src/ src/`): it is regenerated, and
            // copying the stale one could overwrite the fresh output.
            if (ext == ".cc" || ext == ".hh") {
                fs::path twin = path;
                twin.replace_extension(ext == ".cc" ? ".uhc" : ".uhh");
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
