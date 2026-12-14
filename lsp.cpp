// UnholyC language server: `unholyc --lsp`
//
// Speaks the Language Server Protocol (JSON-RPC 2.0 over stdio, Content-Length framing).
//
//   completion   `Log.` -> members of namespace Log, `c.` -> fields of c's type,
//                bare words -> namespaces, globals, UHC types and keywords
//   hover        signature + /// doc comment of the symbol under the cursor
//   definition   declaration(s) of the symbol under the cursor
//   diagnostics  on open/save: transpile the project with this binary, run
//                `c++ -fsyntax-only` on the generated file, map errors back to
//                .uhc/.uhh lines through the #line directives
//
// Symbols come from every .uhc/.uhh in the workspace plus the installed stdlib:
// its .uhc/.uhh sources in <prefix>/share/unholyc/src when present, else the
// precompiled <prefix>/include/*.hh, shown with UHC types.
//
// The index is token-based (same Lexer as the transpiler) and heuristic: it reads
// declarations at namespace / file scope, `self` / struct fields and enumerators,
// and skips function bodies.

#include "lexer.hpp"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <process.h>
#define UHC_POPEN  _popen
#define UHC_PCLOSE _pclose
#define UHC_GETPID _getpid
#else
#include <unistd.h>
#define UHC_POPEN  popen
#define UHC_PCLOSE pclose
#define UHC_GETPID getpid
#endif

namespace fs = std::filesystem;

// Defined in transpiler.cpp
fs::path selfExePath(const char* argv0);
fs::path findStdlibPrefix(const char* argv0);

namespace {

// ===========================================================================
// JSON
// ===========================================================================

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object };
    Type                     type = Null;
    bool                     b    = false;
    double                   n    = 0;
    std::string              s;
    std::vector<Json>        arr;  // Array items, or Object values
    std::vector<std::string> keys; // Object keys, parallel to arr

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool v) : type(Bool), b(v) {}
    Json(int v) : type(Number), n(v) {}
    Json(double v) : type(Number), n(v) {}
    Json(const char* v) : type(String), s(v) {}
    Json(std::string v) : type(String), s(std::move(v)) {}

    static Json object() { Json j; j.type = Object; return j; }
    static Json array()  { Json j; j.type = Array;  return j; }

    const Json& operator[](const std::string& k) const {
        static const Json null;
        if (type == Object)
            for (size_t i = 0; i < keys.size(); i++)
                if (keys[i] == k) return arr[i];
        return null;
    }
    const Json& operator[](size_t i) const {
        static const Json null;
        return (type == Array && i < arr.size()) ? arr[i] : null;
    }
    Json& set(const std::string& k, Json v) {
        type = Object;
        for (size_t i = 0; i < keys.size(); i++)
            if (keys[i] == k) { arr[i] = std::move(v); return *this; }
        keys.push_back(k);
        arr.push_back(std::move(v));
        return *this;
    }
    Json& push(Json v) { type = Array; arr.push_back(std::move(v)); return *this; }

    bool        isNull() const { return type == Null; }
    std::string str() const { return type == String ? s : std::string(); }
    int         integer(int def = 0) const { return type == Number ? (int)n : def; }
    size_t      size() const { return (type == Array) ? arr.size() : 0; }
};

struct JsonParser {
    const std::string& t;
    size_t             i = 0;

    explicit JsonParser(const std::string& text) : t(text) {}

    void ws() {
        while (i < t.size() && (t[i] == ' ' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t')) i++;
    }

    static void appendUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += (char)cp;
        } else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18));
            out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
    }

    bool hex4(unsigned& v) {
        if (i + 4 > t.size()) return false;
        v = 0;
        for (int k = 0; k < 4; k++) {
            char c = t[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool parseString(std::string& out) {
        if (i >= t.size() || t[i] != '"') return false;
        i++;
        while (i < t.size()) {
            char c = t[i++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (i >= t.size()) return false;
            char e = t[i++];
            switch (e) {
                case '"':  out += '"';  break;
                case '\\': out += '\\'; break;
                case '/':  out += '/';  break;
                case 'b':  out += '\b'; break;
                case 'f':  out += '\f'; break;
                case 'n':  out += '\n'; break;
                case 'r':  out += '\r'; break;
                case 't':  out += '\t'; break;
                case 'u': {
                    unsigned cp;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= t.size() &&
                        t[i] == '\\' && t[i + 1] == 'u') {
                        i += 2;
                        unsigned lo;
                        if (!hex4(lo)) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    bool literal(const char* word) {
        size_t n = std::strlen(word);
        if (t.compare(i, n, word) != 0) return false;
        i += n;
        return true;
    }

    bool parse(Json& out) {
        ws();
        if (i >= t.size()) return false;
        char c = t[i];
        if (c == '{') {
            i++;
            out = Json::object();
            ws();
            if (i < t.size() && t[i] == '}') { i++; return true; }
            while (true) {
                ws();
                std::string key;
                if (!parseString(key)) return false;
                ws();
                if (i >= t.size() || t[i] != ':') return false;
                i++;
                Json v;
                if (!parse(v)) return false;
                out.keys.push_back(std::move(key));
                out.arr.push_back(std::move(v));
                ws();
                if (i < t.size() && t[i] == ',') { i++; continue; }
                if (i < t.size() && t[i] == '}') { i++; return true; }
                return false;
            }
        }
        if (c == '[') {
            i++;
            out = Json::array();
            ws();
            if (i < t.size() && t[i] == ']') { i++; return true; }
            while (true) {
                Json v;
                if (!parse(v)) return false;
                out.arr.push_back(std::move(v));
                ws();
                if (i < t.size() && t[i] == ',') { i++; continue; }
                if (i < t.size() && t[i] == ']') { i++; return true; }
                return false;
            }
        }
        if (c == '"') { out = Json(std::string()); return parseString(out.s); }
        if (literal("true"))  { out = Json(true);  return true; }
        if (literal("false")) { out = Json(false); return true; }
        if (literal("null"))  { out = Json();      return true; }
        const char* start = t.c_str() + i;
        char*       end   = nullptr;
        double      v     = std::strtod(start, &end);
        if (end == start) return false;
        i += (size_t)(end - start);
        out = Json(v);
        return true;
    }
};

void dumpString(const std::string& s, std::string& o) {
    o += '"';
    for (char c : s) {
        switch (c) {
            case '"':  o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n";  break;
            case '\r': o += "\\r";  break;
            case '\t': o += "\\t";  break;
            case '\b': o += "\\b";  break;
            case '\f': o += "\\f";  break;
            default:
                if ((unsigned char)c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", (unsigned)(unsigned char)c);
                    o += buf;
                } else {
                    o += c;
                }
        }
    }
    o += '"';
}

void dump(const Json& j, std::string& o) {
    switch (j.type) {
        case Json::Null:   o += "null"; break;
        case Json::Bool:   o += j.b ? "true" : "false"; break;
        case Json::Number: {
            char buf[64];
            if (std::floor(j.n) == j.n && std::fabs(j.n) < 1e15)
                std::snprintf(buf, sizeof buf, "%lld", (long long)j.n);
            else
                std::snprintf(buf, sizeof buf, "%.17g", j.n);
            o += buf;
            break;
        }
        case Json::String: dumpString(j.s, o); break;
        case Json::Array:
            o += '[';
            for (size_t k = 0; k < j.arr.size(); k++) {
                if (k) o += ',';
                dump(j.arr[k], o);
            }
            o += ']';
            break;
        case Json::Object:
            o += '{';
            for (size_t k = 0; k < j.keys.size(); k++) {
                if (k) o += ',';
                dumpString(j.keys[k], o);
                o += ':';
                dump(j.arr[k], o);
            }
            o += '}';
            break;
    }
}

// ===========================================================================
// Transport
// ===========================================================================

std::mutex outMutex;

bool readMessage(std::string& body) {
    size_t contentLength = 0;
    bool   haveLength    = false;
    while (true) {
        std::string line;
        int c;
        while ((c = std::getchar()) != EOF && c != '\n') line += (char)c;
        if (c == EOF) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) {
            if (haveLength) break;
            continue;
        }
        std::string lower = line;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char ch) { return (char)std::tolower(ch); });
        if (lower.rfind("content-length:", 0) == 0) {
            contentLength = std::strtoul(line.c_str() + 15, nullptr, 10);
            haveLength    = true;
        }
    }
    body.assign(contentLength, '\0');
    if (contentLength == 0) return true;
    return std::fread(&body[0], 1, contentLength, stdin) == contentLength;
}

void send(const Json& msg) {
    std::string body;
    dump(msg, body);
    std::lock_guard<std::mutex> lock(outMutex);
    std::fprintf(stdout, "Content-Length: %zu\r\n\r\n", body.size());
    std::fwrite(body.data(), 1, body.size(), stdout);
    std::fflush(stdout);
}

void reply(const Json& id, Json result) {
    Json m = Json::object();
    m.set("jsonrpc", "2.0");
    m.set("id", id);
    m.set("result", std::move(result));
    send(m);
}

void replyError(const Json& id, int code, const std::string& message) {
    Json err = Json::object();
    err.set("code", code);
    err.set("message", message);
    Json m = Json::object();
    m.set("jsonrpc", "2.0");
    m.set("id", id);
    m.set("error", std::move(err));
    send(m);
}

void notify(const std::string& method, Json params) {
    Json m = Json::object();
    m.set("jsonrpc", "2.0");
    m.set("method", method);
    m.set("params", std::move(params));
    send(m);
}

void logLine(const std::string& msg) {
    std::fprintf(stderr, "[unholyc-lsp] %s\n", msg.c_str());
    std::fflush(stderr);
}

// ===========================================================================
// Paths / URIs / text
// ===========================================================================

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string uriToPath(const std::string& uri) {
    if (uri.rfind("file://", 0) != 0) return uri;
    std::string raw = uri.substr(7);
    std::string p;
    for (size_t i = 0; i < raw.size(); i++) {
        if (raw[i] == '%' && i + 2 < raw.size() && hexVal(raw[i + 1]) >= 0 && hexVal(raw[i + 2]) >= 0) {
            p += (char)(hexVal(raw[i + 1]) * 16 + hexVal(raw[i + 2]));
            i += 2;
        } else {
            p += raw[i];
        }
    }
#if defined(_WIN32)
    if (p.size() >= 3 && p[0] == '/' && std::isalpha((unsigned char)p[1]) && p[2] == ':')
        p = p.substr(1);
#endif
    return p;
}

std::string pathToUri(const fs::path& path) {
    std::string p = path.generic_string();
#if defined(_WIN32)
    if (p.size() >= 2 && p[1] == ':') p = "/" + p;
#endif
    std::string out = "file://";
    for (unsigned char c : p) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~' || c == ':') {
            out += (char)c;
        } else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "%%%02X", (unsigned)c);
            out += buf;
        }
    }
    return out;
}

// Canonical key for a path: absolute, normalized, symlinks resolved when it exists.
std::string normPath(const fs::path& p) {
    std::error_code ec;
    fs::path c = fs::weakly_canonical(fs::absolute(p, ec), ec);
    if (ec) c = fs::absolute(p, ec).lexically_normal();
    return c.string();
}

bool isUhcFile(const fs::path& p) {
    auto e = p.extension().string();
    return e == ".uhc" || e == ".uhh";
}

bool readFile(const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::string cur;
    for (char c : text) {
        if (c == '\n') {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            lines.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    lines.push_back(cur);
    return lines;
}

// LSP positions count UTF-16 code units; the text is UTF-8.
size_t utf16ToByte(const std::string& line, int u16) {
    size_t i = 0;
    int    n = 0;
    while (i < line.size() && n < u16) {
        unsigned char c = (unsigned char)line[i];
        size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        n += (len == 4) ? 2 : 1;
        i += len;
    }
    return std::min(i, line.size());
}

int byteToUtf16(const std::string& line, size_t bytes) {
    size_t i = 0;
    int    n = 0;
    while (i < line.size() && i < bytes) {
        unsigned char c = (unsigned char)line[i];
        size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        n += (len == 4) ? 2 : 1;
        i += len;
    }
    return n;
}

// Byte offset of an LSP {line, character} position in text.
size_t offsetOf(const std::string& text, const Json& pos) {
    int line = pos["line"].integer();
    size_t start = 0;
    for (int l = 0; l < line && start < text.size(); l++) {
        size_t nl = text.find('\n', start);
        if (nl == std::string::npos) return text.size();
        start = nl + 1;
    }
    size_t end = text.find('\n', start);
    std::string lineText = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
    return start + utf16ToByte(lineText, pos["character"].integer());
}

bool isIdentChar(char c) { return std::isalnum((unsigned char)c) || c == '_'; }

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// ===========================================================================
// Symbol index
// ===========================================================================

enum class SymKind { Namespace, Function, Field, Variable, Struct, Enum, EnumMember };

struct Symbol {
    SymKind     kind = SymKind::Function;
    std::string name;
    std::string owner;     // dotted namespace / struct / enum path, "" = global
    std::string signature; // UHC-style declaration text
    std::string type;      // fields / variables: their type
    std::string doc;       // /// comment text
    std::string file;      // normalized path
    int         line = 0;  // 0-based
    int         col  = 0;  // 0-based, bytes
    bool        stdlib = false;
    bool        method   = false; // function declared in a UHC `class` body: called as v.f()
    bool        isStatic = false; // member of a class `object { }` block: called as Name.f()
    bool        isClass  = false; // Struct symbol declared with UHC `class`
};

// Keywords that never name a function or a declared variable.
const std::unordered_set<std::string> NOT_A_NAME = {
    "if", "for", "while", "switch", "return", "sizeof", "defined", "alignof", "decltype",
    "catch", "static_assert", "operator", "new", "delete", "case", "goto", "throw",
    "else", "do", "namespace", "struct", "class", "union", "enum", "template", "typedef",
    "using", "self", "lambda", "unused", "public", "private", "protected", "friend",
    "typename", "const", "static", "inline", "extern", "volatile", "constexpr", "mutable",
    "virtual", "explicit", "register", "auto", "unsigned", "signed", "deprecated",
    "constructor", "destructor", "this",
};

const std::vector<std::string> UHC_KEYWORDS = {
    "namespace", "self", "lambda", "unused", "struct", "enum", "union", "template",
    "class", "constructor", "destructor", "init", "object", "private", "this",
    "typename", "return", "if", "else", "for", "while", "do", "switch", "case",
    "default", "break", "continue", "const", "static", "inline", "extern", "sizeof",
    "auto", "true", "false", "nullptr", "deprecated",
};

const std::vector<std::string> UHC_TYPES = {
    "U0", "U8", "U16", "U32", "U64", "I8", "I16", "I32", "I64", "F32", "F64", "F128",
};

// C++ (generated header) -> UHC display text.
std::string cppToUhc(std::string s) {
    static const std::vector<std::pair<std::regex, std::string>> rules = [] {
        std::vector<std::pair<std::regex, std::string>> r;
        auto add = [&](const char* re, const char* to) { r.emplace_back(std::regex(re), to); };
        add(R"(template\s*<\s*typename\s+__Block_\w+\s*>\s*)", "");
        add(R"(__Block_\w+\s+(\w+))", "lambda $1");
        add(R"(\b(\w+)::It\b&?)", "$1");     // Counter::It& c -> Counter c
        add(R"(>\s*&(\s))", ">$1");           // List<T>& list  -> List<T> list
        add(R"(\bunsigned long long\b)", "U64");
        add(R"(\bunsigned short\b)", "U16");
        add(R"(\bunsigned char\b)", "U8");
        add(R"(\bunsigned int\b)", "U32");
        add(R"(\blong long\b)", "I64");
        add(R"(\blong double\b)", "F128");
        add(R"(\bdouble\b)", "F64");
        add(R"(\bfloat\b)", "F32");
        add(R"(\bshort\b)", "I16");
        add(R"(\bint\b)", "I32");
        add(R"(\bchar\b)", "I8");
        add(R"(\bvoid\b)", "U0");
        add(R"(::)", ".");
        return r;
    }();
    for (auto& rule : rules) s = std::regex_replace(s, rule.first, rule.second);
    return s;
}

class Indexer {
public:
    Indexer(const std::string& text, std::string file, bool cppHeader, bool stdlib)
        : src(text), file(std::move(file)), cpp(cppHeader), isStdlib(stdlib) {}

    std::vector<Symbol> run() {
        toks = Lexer(src).tokenize();
        // Token values concatenate back to the source; recover byte columns.
        cols.resize(toks.size());
        int col = 0;
        for (size_t i = 0; i < toks.size(); i++) {
            cols[i] = col;
            for (char c : toks[i].value) col = (c == '\n') ? 0 : col + 1;
        }
        for (size_t i = 0; i < toks.size(); i++)
            if (isReal(toks[i])) real.push_back(i);

        frames.push_back({ Frame::Global, "" });
        walk();
        return std::move(out);
    }

private:
    struct Frame {
        enum Kind { Global, Namespace, Self, Struct, Class, Enum, Body, Other } kind;
        std::string owner;
        bool        statics = false; // Class frame of an `object { }` block
    };

    const std::string&  src;
    std::string         file;
    bool                cpp;
    bool                isStdlib;
    std::vector<Token>  toks;
    std::vector<int>    cols;
    std::vector<size_t> real;   // indices of non-ws/comment tokens
    std::vector<Frame>  frames;
    std::vector<Symbol> out;
    std::vector<size_t> group;     // positions in `real` of the current statement
    std::vector<size_t> lastGroup; // previous statement (for `namespace X` + newline + `{`)
    bool                pendingBody = false;

    static bool isReal(const Token& t) {
        if (t.type == TK::LINE_COMMENT || t.type == TK::BLOCK_COMMENT ||
            t.type == TK::END) return false;
        if (t.type == TK::OTHER && !t.value.empty() && std::isspace((unsigned char)t.value[0]))
            return false;
        return true;
    }

    const Token& R(size_t r) const { return toks[real[r]]; }
    bool is(size_t r, const char* v) const { return r < real.size() && R(r).value == v; }

    std::string ownerPath() const {
        for (size_t k = frames.size(); k-- > 0;)
            if (frames[k].kind == Frame::Namespace || frames[k].kind == Frame::Global)
                return frames[k].owner;
        return "";
    }

    static std::string join(const std::string& a, const std::string& b) {
        return a.empty() ? b : a + "." + b;
    }

    // `///` lines directly above token index tokIdx (no blank line in between).
    std::string docBefore(size_t tokIdx) const {
        std::vector<std::string> lines;
        for (size_t k = tokIdx; k-- > 0;) {
            const Token& t = toks[k];
            if (t.type == TK::OTHER && !t.value.empty() && std::isspace((unsigned char)t.value[0])) {
                if (std::count(t.value.begin(), t.value.end(), '\n') > 1) break;
                continue;
            }
            if (t.type == TK::LINE_COMMENT && t.value.rfind("///", 0) == 0) {
                std::string l = t.value.substr(3);
                if (!l.empty() && l[0] == ' ') l = l.substr(1);
                lines.push_back(trim(l));
                continue;
            }
            break;
        }
        std::reverse(lines.begin(), lines.end());
        std::string doc;
        for (auto& l : lines) {
            if (!doc.empty()) doc += "\n";
            doc += l;
        }
        return doc;
    }

    // Source text of real tokens [a, b] (positions in `real`), comments dropped,
    // whitespace collapsed.
    std::string text(size_t a, size_t b) const {
        std::string s;
        bool space = false;
        for (size_t k = real[a]; k <= real[b]; k++) {
            const Token& t = toks[k];
            if (t.type == TK::LINE_COMMENT || t.type == TK::BLOCK_COMMENT) { space = true; continue; }
            if (!isReal(t)) { space = true; continue; }
            if (space && !s.empty()) {
                char last = s.back();
                char first = t.value.empty() ? ' ' : t.value[0];
                bool tight = last == '(' || last == '[' || last == '<' ||
                             first == ')' || first == ']' || first == ',' || first == '>' ||
                             first == '(' || first == '.' || last == '.';
                if (!tight) s += ' ';
            }
            space = false;
            s += t.value;
        }
        return cpp ? cppToUhc(s) : s;
    }

    void add(SymKind kind, size_t nameR, std::string owner, std::string signature,
             std::string type, size_t docTokR) {
        const std::string& name = R(nameR).value;
        if (name.rfind("__", 0) == 0 || name == "uhc_tostring") return;
        Symbol s;
        s.kind      = kind;
        s.name      = name;
        s.owner     = std::move(owner);
        s.signature = std::move(signature);
        s.type      = std::move(type);
        s.doc       = docBefore(real[docTokR]);
        s.file      = file;
        s.line      = R(nameR).line - 1;
        s.col       = cols[real[nameR]];
        s.stdlib    = isStdlib;
        if (frames.back().kind == Frame::Class) {
            s.method   = kind == SymKind::Function && !frames.back().statics;
            s.isStatic = frames.back().statics;
        }
        out.push_back(std::move(s));
    }

    // Matching `)` for the `(` at real position r, or real.size().
    size_t matchParen(size_t r) const {
        int depth = 0;
        for (size_t k = r; k < real.size(); k++) {
            if (R(k).type == TK::LPAREN) depth++;
            else if (R(k).type == TK::RPAREN && --depth == 0) return k;
        }
        return real.size();
    }

    // First position of the declaration in `group`, past any `template<...>`.
    size_t declStart() const {
        size_t g = 0;
        if (!group.empty() && R(group[0]).value == "private") g = 1;
        if (g < group.size() && R(group[g]).value == "template") {
            int depth = 0;
            for (; g < group.size(); g++) {
                const std::string& v = R(group[g]).value;
                if (v == "<") depth++;
                else if (v == ">" && --depth == 0) { g++; break; }
            }
        }
        return g;
    }

    // IDENT at r followed by `(`, preceded only by type-ish tokens on this statement.
    bool tryFunction(size_t& r, const std::string& owner) {
        const Token& t = R(r);
        if (t.type != TK::IDENT || NOT_A_NAME.count(t.value)) return false;
        if (r + 1 >= real.size() || R(r + 1).type != TK::LPAREN) return false;
        size_t g0 = declStart();
        if (g0 >= group.size()) return false; // no return type: a call, not a declaration
        for (size_t g = g0; g < group.size(); g++) {
            const Token& p = R(group[g]);
            if (p.type == TK::LPAREN || p.type == TK::RPAREN || p.type == TK::LBRACE ||
                p.type == TK::STRING) {
                if (!(p.type == TK::STRING && g > 0 && R(group[g - 1]).value == "extern"))
                    return false;
            }
            if (p.type == TK::OTHER && (p.value == "=" || p.value == "," || p.value == "?"))
                return false;
            if (p.type == TK::IDENT && (p.value == "return" || p.value == "new" ||
                                        p.value == "case" || p.value == "else"))
                return false;
        }
        size_t close = matchParen(r + 1);
        if (close >= real.size()) return false;

        // Skip `extern "C"` in the displayed signature
        size_t sigStart = group[g0];
        while (sigStart < r && (R(sigStart).value == "extern" || R(sigStart).type == TK::STRING))
            sigStart++;
        std::string sig = text(sigStart, close);
        add(SymKind::Function, r, owner, sig, "", group[0]);

        size_t next = close + 1;
        while (next < real.size() && (R(next).value == "const" || R(next).value == "override" ||
                                      R(next).value == "noexcept" || R(next).value == "final"))
            next++;
        pendingBody = next < real.size() && R(next).type == TK::LBRACE;
        r = close;
        group.clear();
        lastGroup.clear();
        return true;
    }

    // A completed statement in a namespace / file scope: variable declaration?
    void flushScopeGroup() {
        size_t g0 = declStart();
        size_t n = group.size() > g0 ? group.size() - g0 : 0;
        bool plain     = n >= 2 && R(group[g0]).type == TK::IDENT &&
                         !NOT_A_NAME.count(R(group[g0]).value);
        bool qualified = n >= 3 && (R(group[g0]).value == "const" ||
                                    R(group[g0]).value == "static");
        if (plain || qualified) {
            size_t nameG = group.size();
            for (size_t g = g0; g < group.size(); g++) {
                const Token& t = R(group[g]);
                if (t.type == TK::LPAREN || t.type == TK::STRING) { nameG = group.size(); break; }
                if (t.value == "=" || t.value == "[" || t.type == TK::LBRACE) break;
                if (t.type == TK::IDENT && !NOT_A_NAME.count(t.value)) nameG = g;
            }
            if (nameG < group.size() && nameG > g0) {
                std::string type = text(group[g0], group[nameG - 1]);
                add(SymKind::Variable, group[nameG], ownerPath(),
                    type + " " + R(group[nameG]).value, type, group[g0]);
            }
        }
        lastGroup = group;
        group.clear();
    }

    // A completed statement inside `self { }` / `struct { }`: field(s) or a method.
    void flushFieldGroup(const std::string& owner) {
        if (!group.empty() && R(group[0]).value == "private") group.erase(group.begin());
        if (!group.empty() && R(group[0]).type == TK::IDENT &&
            !NOT_A_NAME.count(R(group[0]).value)) {
            size_t nameG = group.size();
            for (size_t g = 0; g < group.size(); g++) {
                const Token& t = R(group[g]);
                if (t.value == "=" || t.value == "[" || t.value == ":") break;
                if (t.type == TK::IDENT && !NOT_A_NAME.count(t.value)) nameG = g;
            }
            if (nameG < group.size() && nameG > 0) {
                std::string type = text(group[0], group[nameG - 1]);
                add(SymKind::Field, group[nameG], owner, type + " " + R(group[nameG]).value,
                    type, group[0]);
            }
        }
        lastGroup = group;
        group.clear();
    }

    void flushEnumGroup(const std::string& owner) {
        if (!group.empty() && R(group[0]).type == TK::IDENT) {
            std::string sig = owner.empty() ? R(group[0]).value
                                            : owner + "." + R(group[0]).value;
            add(SymKind::EnumMember, group[0], owner, sig, owner, group[0]);
        }
        lastGroup = group;
        group.clear();
    }

    void flush() {
        Frame& f = frames.back();
        switch (f.kind) {
            case Frame::Global: case Frame::Namespace: flushScopeGroup(); break;
            case Frame::Self: case Frame::Struct:
            case Frame::Class:                         flushFieldGroup(f.owner); break;
            case Frame::Enum:                          flushEnumGroup(f.owner); break;
            default: group.clear(); break;
        }
    }

    void openBrace() {
        const std::vector<size_t>& G = group.empty() ? lastGroup : group;
        Frame::Kind parent = frames.back().kind;
        std::string ns = ownerPath();
        Frame next{ Frame::Other, "" };

        auto find = [&](const char* kw) -> size_t {
            for (size_t g = 0; g < G.size(); g++)
                if (R(G[g]).value == kw) return g;
            return G.size();
        };

        bool inClass = parent == Frame::Class;
        if (pendingBody) {
            next.kind = Frame::Body;
        } else if (inClass && G.size() == 1 && R(G[0]).value == "init") {
            next.kind = Frame::Body;                      // init { ... }
        } else if (inClass && G.size() == 1 && R(G[0]).value == "object") {
            next = { Frame::Class, frames.back().owner, true }; // object { static members }
        } else if (!cpp && G.size() >= 2 && R(G[0]).value == "class" &&
                   R(G[1]).type == TK::IDENT) {
            // UHC class: `class Name {` / `class Name<T> {`
            std::string name = R(G[1]).value;
            std::string sig  = "class " + text(G[1], G.back());
            add(SymKind::Struct, G[1], ns, sig, "", G[0]);
            out.back().isClass = true;
            next = { Frame::Class, join(ns, name) };
        } else if (size_t p = find("namespace"); p < G.size()) {
            std::string name;
            size_t nameR = 0;
            for (size_t g = p + 1; g < G.size(); g++) {
                const Token& t = R(G[g]);
                if (t.type == TK::IDENT) {
                    name = name.empty() ? t.value : name + "." + t.value;
                    nameR = G[g];
                }
            }
            if (!name.empty()) {
                std::string full = join(ns, name);
                add(SymKind::Namespace, nameR, ns, "namespace " + full, "", G[p]);
                next = { Frame::Namespace, full };
            }
        } else if (!G.empty() && R(G.back()).value == "self") {
            next = { Frame::Self, ns };
        } else if (cpp && G.size() >= 2 && R(G[G.size() - 2]).value == "struct" &&
                   R(G.back()).value == "It") {
            next = { Frame::Self, ns };
        } else if (size_t p = std::min({ find("struct"), find("union"), find("class") }); p < G.size()) {
            if (p + 1 < G.size() && R(G[p + 1]).type == TK::IDENT) {
                std::string name = R(G[p + 1]).value;
                add(SymKind::Struct, G[p + 1], ns, R(G[p]).value + " " + name, "", G[p]);
                next = { Frame::Struct, join(ns, name) };
            } else if (parent == Frame::Self || parent == Frame::Struct) {
                next = { parent, frames.back().owner }; // anonymous union / struct member
            }
        } else if (size_t p = find("enum"); p < G.size()) {
            size_t nameG = p + 1;
            if (nameG < G.size() && (R(G[nameG]).value == "class" || R(G[nameG]).value == "struct"))
                nameG++;
            if (nameG < G.size() && R(G[nameG]).type == TK::IDENT) {
                std::string name = R(G[nameG]).value;
                add(SymKind::Enum, G[nameG], ns, "enum " + name, "", G[p]);
                next = { Frame::Enum, join(ns, name) };
            } else {
                next = { Frame::Enum, ns };
            }
        } else if (!G.empty() && (R(G.back()).type == TK::RPAREN || R(G.back()).value == "const")) {
            next.kind = Frame::Body;
        } else if (parent == Frame::Self || parent == Frame::Struct || parent == Frame::Class) {
            next = { parent, frames.back().owner, frames.back().statics };
        }

        pendingBody = false;
        group.clear();
        lastGroup.clear();
        frames.push_back(next);
    }

    void walk() {
        int lastLine = -1;
        for (size_t r = 0; r < real.size(); r++) {
            const Token& t = R(r);
            Frame::Kind kind = frames.back().kind;

            if (kind == Frame::Body || kind == Frame::Other) {
                if (t.type == TK::LBRACE) frames.push_back({ Frame::Other, "" });
                else if (t.type == TK::RBRACE && frames.size() > 1) frames.pop_back();
                lastLine = t.line;
                continue;
            }

            // A new line ends the statement unless it is just the `{` of a header, or
            // the statement so far is a `template<...>` line heading the declaration.
            bool templateHead = !group.empty() && R(group[0]).value == "template" &&
                                R(group.back()).value == ">";
            if (!group.empty() && t.line != lastLine && t.type != TK::LBRACE && !templateHead)
                flush();
            lastLine = t.line;

            if (t.type == TK::PREPROCESSOR) { flush(); lastGroup.clear(); continue; }
            if (t.type == TK::SEMICOLON)    { flush(); lastGroup.clear(); continue; }
            if (t.type == TK::LBRACE)       { openBrace(); continue; }
            if (t.type == TK::RBRACE) {
                flush();
                lastGroup.clear();
                if (frames.size() > 1) frames.pop_back();
                continue;
            }
            if (kind == Frame::Enum && t.value == ",") { flush(); continue; }

            if (kind == Frame::Global || kind == Frame::Namespace) {
                if (tryFunction(r, ownerPath())) continue;
            } else if (kind == Frame::Self || kind == Frame::Struct || kind == Frame::Class) {
                if (tryFunction(r, frames.back().owner)) continue;
            }
            if (pendingBody && t.type != TK::LBRACE) pendingBody = false;
            group.push_back(r);
        }
        flush();
    }
};

// ===========================================================================
// Server state
// ===========================================================================

struct Document {
    std::string uri;
    std::string text;
};

struct Server {
    std::string argv0;
    fs::path    root;          // workspace root ("" = none)
    fs::path    stdlibPrefix;
    std::string cxx = "c++";
    std::vector<std::string> compilerArgs;

    std::mutex                                       docMutex;
    std::map<std::string, Document>                  docs;     // normPath -> open doc
    std::map<std::string, std::vector<Symbol>>       index;    // normPath -> symbols

    // diagnostics worker
    std::mutex                             jobMutex;
    std::condition_variable                jobCv;
    std::deque<std::string>                jobs;
    std::map<std::string, std::chrono::steady_clock::time_point> due;
    bool                                   stopping = false;
    std::thread                            worker;
    std::map<std::string, std::set<std::string>> published; // checked file -> files with diags
    fs::path                               tmpDir;

    bool shutdownRequested = false;

    // ---- indexing --------------------------------------------------------

    void indexText(const std::string& path, const std::string& text, bool cpp, bool stdlib) {
        index[path] = Indexer(text, path, cpp, stdlib).run();
    }

    void indexFile(const fs::path& p, bool cpp, bool stdlib) {
        std::string text;
        if (readFile(p, text)) indexText(normPath(p), text, cpp, stdlib);
    }

    static bool skipDir(const fs::path& p) {
        std::string n = p.filename().string();
        return n.empty() || n[0] == '.' || n == "node_modules" || n == "dist" || n == "build" ||
               n == "out" || n.rfind("out_", 0) == 0 || n.rfind("cmake-build", 0) == 0;
    }

    void scanTree(const fs::path& dir, bool cpp, bool stdlib, const char* ext1, const char* ext2,
                  size_t limit = 5000) {
        std::error_code ec;
        size_t count = 0;
        fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
        for (; it != end && !ec; it.increment(ec)) {
            if (it->is_directory(ec)) {
                if (skipDir(it->path())) it.disable_recursion_pending();
                continue;
            }
            auto e = it->path().extension().string();
            if (e != ext1 && e != ext2) continue;
            indexFile(it->path(), cpp, stdlib);
            if (++count >= limit) break;
        }
    }

    void buildIndex() {
        if (!root.empty()) scanTree(root, false, false, ".uhc", ".uhh");

        if (stdlibPrefix.empty()) {
            logLine("stdlib not found (set UHC_HOME); completion covers the workspace only");
            return;
        }
        fs::path srcDir = stdlibPrefix / "share" / "unholyc" / "src";
        if (fs::is_directory(srcDir)) {
            scanTree(srcDir, false, true, ".uhc", ".uhh");
        } else if (fs::is_directory(stdlibPrefix / "include")) {
            // Precompiled headers only: index the C++ and show it with UHC types.
            std::error_code ec;
            for (auto& e : fs::directory_iterator(stdlibPrefix / "include", ec))
                if (e.path().extension() == ".hh") indexFile(e.path(), true, true);
        }
        size_t n = 0;
        for (auto& kv : index) n += kv.second.size();
        logLine("indexed " + std::to_string(index.size()) + " files, " + std::to_string(n) + " symbols");
    }

    template<typename Fn>
    void forEachSymbol(Fn fn) const {
        for (auto& kv : index)
            for (auto& s : kv.second) fn(s);
    }

    bool isNamespace(const std::string& path) const {
        bool found = false;
        forEachSymbol([&](const Symbol& s) {
            if (s.kind == SymKind::Namespace && (s.owner.empty() ? s.name : s.owner + "." + s.name) == path)
                found = true;
        });
        return found;
    }

    // `Log` or `Outer.Inner`, or a bare name of a nested namespace.
    std::string resolveNamespace(const std::string& q) const {
        if (isNamespace(q)) return q;
        std::string hit;
        forEachSymbol([&](const Symbol& s) {
            if (s.kind == SymKind::Namespace && s.name == q && hit.empty())
                hit = s.owner.empty() ? s.name : s.owner + "." + s.name;
        });
        return hit;
    }

    // Owner path for a type name: namespace with `self`, struct, or enum.
    std::string resolveTypeOwner(std::string type) const {
        static const std::regex strip(R"(\b(const|volatile|struct|unsigned|signed)\b|[*&]|<.*>)");
        type = trim(std::regex_replace(type, strip, ""));
        if (type.empty()) return "";
        std::string ns = resolveNamespace(type);
        if (!ns.empty()) return ns;
        std::string hit;
        forEachSymbol([&](const Symbol& s) {
            if ((s.kind == SymKind::Struct || s.kind == SymKind::Enum) && s.name == type && hit.empty())
                hit = s.owner.empty() ? s.name : s.owner + "." + s.name;
        });
        return hit;
    }

    // Type of `var` from the nearest declaration above the cursor: `Type var`.
    std::string findVarType(const std::string& text, size_t cursor, const std::string& var) const {
        std::string before = text.substr(0, std::min(cursor, text.size()));
        std::regex  re("(?:^|[\\s(,{;])((?:const\\s+)?[A-Za-z_][\\w.:]*(?:<[^<>;\\n]*>)?)\\s*[*&]*\\s+" +
                       var + "\\b(?!\\s*\\()");
        std::string best;
        for (auto it = std::sregex_iterator(before.begin(), before.end(), re);
             it != std::sregex_iterator(); ++it) {
            std::string t = (*it)[1].str();
            if (t == "return" || t == "else" || t == "new" || t == "case" || t == "goto") continue;
            best = t;
        }
        return best;
    }

    // Owner path of a UHC class named `name`, or "".
    std::string resolveClass(const std::string& name) const {
        std::string hit;
        forEachSymbol([&](const Symbol& s) {
            if (s.kind == SymKind::Struct && s.isClass && s.name == name && hit.empty())
                hit = s.owner.empty() ? s.name : s.owner + "." + s.name;
        });
        return hit;
    }

    // Class whose body (or out-of-line `Name.method(...) {` body) encloses `cursor`.
    std::string enclosingClass(const std::string& text, size_t cursor) const {
        std::string before = text.substr(0, std::min(cursor, text.size()));
        static const std::regex heads(R"(\bclass\s+(\w+)[^;{]*\{|\b(\w+)\.\w+\s*\([^;{)]*\)\s*\{)");
        std::string best;
        for (auto it = std::sregex_iterator(before.begin(), before.end(), heads);
             it != std::sregex_iterator(); ++it) {
            std::string name = (*it)[1].matched ? (*it)[1].str() : (*it)[2].str();
            if (resolveClass(name).empty()) continue;
            int depth = 0;
            for (size_t k = it->position(0) + it->length(0) - 1; k < before.size(); k++) {
                if (before[k] == '{') depth++;
                else if (before[k] == '}') depth--;
            }
            if (depth > 0) best = name;
        }
        return best.empty() ? "" : resolveClass(best);
    }

    // Owner path that the qualifier `a.b.c` refers to: a namespace (isNs), a class
    // name (isStatic: its `object` members), or a value's type.
    std::string resolveQualifier(const std::string& qual, const std::string& text, size_t cursor,
                                 bool& isNs, bool& isStatic) const {
        isNs = false;
        isStatic = false;
        std::string ns = resolveNamespace(qual);
        if (!ns.empty()) { isNs = true; return ns; }
        // `Name.` / `Name<T>.` on a class: static members
        {
            std::string q = qual;
            if (size_t lt = q.find('<'); lt != std::string::npos && q.back() == '>') q = q.substr(0, lt);
            std::string vt = q.find('.') == std::string::npos ? findVarType(text, cursor, q) : "?";
            if (vt.empty() || vt == "class") {
                std::string c = resolveClass(q);
                if (!c.empty()) { isStatic = true; return c; }
            }
        }

        std::vector<std::string> parts;
        std::stringstream ss(qual);
        for (std::string p; std::getline(ss, p, '.');) parts.push_back(p);
        if (parts.empty()) return "";

        // Ns.var.field...
        std::string owner;
        size_t i = 0;
        std::string nsPrefix;
        for (size_t k = parts.size() - 1; k >= 1; k--) {
            std::string cand;
            for (size_t j = 0; j < k; j++) cand += (j ? "." : "") + parts[j];
            std::string r = resolveNamespace(cand);
            if (!r.empty()) { nsPrefix = r; i = k; break; }
            if (k == 1) break;
        }
        if (!nsPrefix.empty()) {
            std::string type;
            forEachSymbol([&](const Symbol& s) {
                if (s.kind == SymKind::Variable && s.owner == nsPrefix && s.name == parts[i] && type.empty())
                    type = s.type;
            });
            owner = resolveTypeOwner(type);
            i++;
        } else if (parts[0] == "this") {
            owner = enclosingClass(text, cursor);
            i = 1;
        } else {
            owner = resolveTypeOwner(findVarType(text, cursor, parts[0]));
            i = 1;
        }
        for (; i < parts.size() && !owner.empty(); i++) {
            std::string type;
            forEachSymbol([&](const Symbol& s) {
                if (s.kind == SymKind::Field && s.owner == owner && s.name == parts[i] && type.empty())
                    type = s.type;
            });
            owner = resolveTypeOwner(type);
        }
        return owner;
    }

    // ---- requests --------------------------------------------------------

    static int completionKind(SymKind k) {
        switch (k) {
            case SymKind::Namespace:  return 9;
            case SymKind::Function:   return 3;
            case SymKind::Field:      return 5;
            case SymKind::Variable:   return 6;
            case SymKind::Struct:     return 22;
            case SymKind::Enum:       return 13;
            case SymKind::EnumMember: return 20;
        }
        return 1;
    }

    std::string markdownDoc(const Symbol& s) const {
        std::string md;
        if (!s.doc.empty()) {
            for (auto& l : splitLines(s.doc)) {
                std::smatch m;
                static const std::regex param(R"(^@param\s+(\S+)\s*(.*)$)");
                static const std::regex ret(R"(^@returns?\s*(.*)$)");
                if (std::regex_match(l, m, param))     md += "*@param* `" + m[1].str() + "` — " + m[2].str() + "  \n";
                else if (std::regex_match(l, m, ret))  md += "*@returns* " + m[1].str() + "  \n";
                else                                   md += l + "  \n";
            }
        }
        return md;
    }

    std::string relLocation(const Symbol& s) const {
        fs::path p = s.file;
        std::error_code ec;
        if (!root.empty()) {
            fs::path rel = fs::relative(p, root, ec);
            if (!ec && !rel.empty() && rel.native()[0] != '.') p = rel;
        }
        if (s.stdlib) p = fs::path("stdlib") / p.filename();
        return p.generic_string() + ":" + std::to_string(s.line + 1);
    }

    Json completionItem(const Symbol& s) const {
        Json it = Json::object();
        it.set("label", s.name);
        it.set("kind", completionKind(s.kind));
        it.set("detail", s.signature);
        std::string md = markdownDoc(s);
        if (!md.empty()) {
            Json doc = Json::object();
            doc.set("kind", "markdown");
            doc.set("value", md);
            it.set("documentation", doc);
        }
        // Project symbols first, then stdlib
        it.set("sortText", std::string(s.stdlib ? "1" : "0") + s.name);
        return it;
    }

    static std::string dedupeKey(const Symbol& s) {
        return std::to_string((int)s.kind) + "|" + s.owner + "|" + s.name;
    }

    // Prefer the declaration that carries documentation / lives in a header.
    static bool better(const Symbol& a, const Symbol& b) {
        if (a.doc.empty() != b.doc.empty()) return !a.doc.empty();
        bool ah = fs::path(a.file).extension() == ".uhh", bh = fs::path(b.file).extension() == ".uhh";
        if (ah != bh) return ah;
        return a.stdlib < b.stdlib;
    }

    std::string docText(const std::string& path) {
        std::lock_guard<std::mutex> lock(docMutex);
        auto it = docs.find(path);
        if (it != docs.end()) return it->second.text;
        std::string t;
        readFile(path, t);
        return t;
    }

    Json completion(const Json& params) {
        std::string path = normPath(uriToPath(params["textDocument"]["uri"].str()));
        int line = params["position"]["line"].integer();
        int ch   = params["position"]["character"].integer();
        std::string text  = docText(path);
        auto        lines = splitLines(text);
        Json items = Json::array();
        if (line < 0 || (size_t)line >= lines.size()) return items;

        const std::string& l = lines[line];
        size_t cur = utf16ToByte(l, ch);
        size_t lineOffset = 0;
        for (int k = 0; k < line; k++) lineOffset += lines[k].size() + 1;

        // Expression before the cursor: `a.b.pre`
        size_t s = cur;
        while (s > 0 && (isIdentChar(l[s - 1]) || l[s - 1] == '.' ||
                         (l[s - 1] == ':' && s > 1 && l[s - 2] == ':'))) s--;
        std::string expr = l.substr(s, cur - s);
        for (size_t p; (p = expr.find("::")) != std::string::npos;) expr.replace(p, 2, ".");
        size_t dot = expr.rfind('.');

        std::map<std::string, Symbol> pick;
        auto offer = [&](const Symbol& sym) {
            std::string k = dedupeKey(sym);
            auto it = pick.find(k);
            if (it == pick.end() || better(sym, it->second)) pick[k] = sym;
        };

        if (dot != std::string::npos) {
            std::string qual = expr.substr(0, dot);
            if (qual.empty()) return items;
            bool isNs = false, isStatic = false;
            std::string owner = resolveQualifier(qual, text, lineOffset + s, isNs, isStatic);
            if (owner.empty()) return items;
            forEachSymbol([&](const Symbol& sym) {
                if (sym.owner != owner) return;
                if (isNs) {
                    // Namespace: its functions, variables, nested namespaces, types, enumerators
                    if (sym.kind != SymKind::Field) offer(sym);
                } else if (isStatic) {
                    // Class name: its `object { }` members
                    if (sym.isStatic) offer(sym);
                } else {
                    // Value: fields, plus methods of a class
                    if ((sym.kind == SymKind::Field && !sym.isStatic) || sym.method) offer(sym);
                }
            });
        } else {
            forEachSymbol([&](const Symbol& sym) {
                if (sym.owner.empty() || sym.kind == SymKind::EnumMember) {
                    if (sym.kind == SymKind::EnumMember && !sym.owner.empty()) {
                        // plain-enum enumerators are reachable unqualified
                        Symbol copy = sym;
                        copy.owner = "";
                        offer(copy);
                    } else {
                        offer(sym);
                    }
                }
            });
            for (auto& t : UHC_TYPES) {
                Json it = Json::object();
                it.set("label", t);
                it.set("kind", 25);
                auto m = TYPE_MAP.find(t);
                it.set("detail", m != TYPE_MAP.end() ? "UHC type → " + m->second : "UHC type");
                it.set("sortText", "2" + t);
                items.push(it);
            }
            for (auto& k : UHC_KEYWORDS) {
                Json it = Json::object();
                it.set("label", k);
                it.set("kind", 14);
                it.set("sortText", "3" + k);
                items.push(it);
            }
        }
        for (auto& kv : pick) items.push(completionItem(kv.second));
        return items;
    }

    // Symbols for the identifier under the cursor (with its `a.b.` qualifier).
    std::vector<Symbol> symbolsAt(const Json& params, std::string& word) {
        std::string path = normPath(uriToPath(params["textDocument"]["uri"].str()));
        int line = params["position"]["line"].integer();
        int ch   = params["position"]["character"].integer();
        std::string text  = docText(path);
        auto        lines = splitLines(text);
        std::vector<Symbol> res;
        if (line < 0 || (size_t)line >= lines.size()) return res;
        const std::string& l = lines[line];
        size_t cur = utf16ToByte(l, ch);
        size_t lineOffset = 0;
        for (int k = 0; k < line; k++) lineOffset += lines[k].size() + 1;

        size_t a = cur, b = cur;
        while (a > 0 && isIdentChar(l[a - 1])) a--;
        while (b < l.size() && isIdentChar(l[b])) b++;
        if (a == b) return res;
        word = l.substr(a, b - a);

        size_t q = a;
        while (q > 0 && (isIdentChar(l[q - 1]) || l[q - 1] == '.' ||
                         (l[q - 1] == ':' && q > 1 && l[q - 2] == ':'))) q--;
        std::string qual = a > q ? l.substr(q, a - q) : "";
        for (size_t p; (p = qual.find("::")) != std::string::npos;) qual.replace(p, 2, ".");
        while (!qual.empty() && (qual.back() == '.' || qual.back() == ':')) qual.pop_back();

        if (!qual.empty()) {
            bool isNs = false, isStatic = false;
            std::string owner = resolveQualifier(qual, text, lineOffset + q, isNs, isStatic);
            if (!owner.empty())
                forEachSymbol([&](const Symbol& s) {
                    if (s.owner == owner && s.name == word) res.push_back(s);
                });
            return res;
        }
        // Unqualified: globals and namespaces first, then any member with that name
        forEachSymbol([&](const Symbol& s) {
            if (s.name == word && (s.owner.empty() || s.kind == SymKind::Namespace))
                res.push_back(s);
        });
        if (res.empty())
            forEachSymbol([&](const Symbol& s) { if (s.name == word) res.push_back(s); });
        return res;
    }

    Json hover(const Json& params) {
        std::string word;
        auto syms = symbolsAt(params, word);
        std::string md;
        if (syms.empty()) {
            auto m = TYPE_MAP.find(word);
            if (m == TYPE_MAP.end()) return Json();
            md = "```unholyc\n" + word + "\n```\nUHC type → `" + m->second + "`";
        } else {
            std::map<std::string, Symbol> pick;
            for (auto& s : syms) {
                std::string k = dedupeKey(s) + "|" + s.signature;
                auto it = pick.find(k);
                if (it == pick.end() || better(s, it->second)) pick[k] = s;
            }
            int shown = 0;
            for (auto& kv : pick) {
                if (shown++ == 3) break;
                const Symbol& s = kv.second;
                if (!md.empty()) md += "\n---\n";
                md += "```unholyc\n" + s.signature + "\n```\n";
                std::string doc = markdownDoc(s);
                if (!doc.empty()) md += doc + "\n";
                md += "*" + relLocation(s) + "*";
            }
        }
        Json contents = Json::object();
        contents.set("kind", "markdown");
        contents.set("value", md);
        Json h = Json::object();
        h.set("contents", contents);
        return h;
    }

    Json location(const Symbol& s) {
        std::string uri;
        {
            std::lock_guard<std::mutex> lock(docMutex);
            auto it = docs.find(s.file);
            uri = it != docs.end() ? it->second.uri : pathToUri(s.file);
        }
        std::string text = docText(s.file);
        auto lines = splitLines(text);
        int c16 = (size_t)s.line < lines.size() ? byteToUtf16(lines[s.line], (size_t)s.col) : s.col;
        int e16 = (size_t)s.line < lines.size()
                      ? byteToUtf16(lines[s.line], (size_t)s.col + s.name.size()) : c16;
        Json start = Json::object(); start.set("line", s.line); start.set("character", c16);
        Json end   = Json::object(); end.set("line", s.line);   end.set("character", e16);
        Json range = Json::object(); range.set("start", start); range.set("end", end);
        Json loc   = Json::object(); loc.set("uri", uri); loc.set("range", range);
        return loc;
    }

    Json definition(const Json& params) {
        std::string word;
        auto syms = symbolsAt(params, word);
        Json locs = Json::array();
        std::set<std::string> seen;
        for (auto& s : syms) {
            std::string k = s.file + ":" + std::to_string(s.line);
            if (seen.insert(k).second) locs.push(location(s));
        }
        return locs;
    }

    // ---- diagnostics -----------------------------------------------------

    static std::string shq(const std::string& s) {
#if defined(_WIN32)
        return "\"" + s + "\"";
#else
        std::string r = "'";
        for (char c : s) {
            if (c == '\'') r += "'\\''";
            else r += c;
        }
        return r + "'";
#endif
    }

    static int runCapture(const std::string& cwd, const std::string& cmd, std::string& output) {
#if defined(_WIN32)
        std::string full = "cd /d " + shq(cwd) + " && " + cmd + " 2>&1";
#else
        std::string full = "cd " + shq(cwd) + " && " + cmd + " 2>&1";
#endif
        FILE* p = UHC_POPEN(full.c_str(), "r");
        if (!p) return -1;
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) output.append(buf, n);
        int rc = UHC_PCLOSE(p);
        return rc;
    }

    void publish(const std::string& path, Json diags) {
        std::string uri;
        {
            std::lock_guard<std::mutex> lock(docMutex);
            auto it = docs.find(path);
            uri = it != docs.end() ? it->second.uri : pathToUri(path);
        }
        Json p = Json::object();
        p.set("uri", uri);
        p.set("diagnostics", std::move(diags));
        notify("textDocument/publishDiagnostics", std::move(p));
    }

    static Json diag(int line, int c0, int c1, int severity, const std::string& msg) {
        Json start = Json::object(); start.set("line", line); start.set("character", c0);
        Json end   = Json::object(); end.set("line", line);   end.set("character", c1);
        Json range = Json::object(); range.set("start", start); range.set("end", end);
        Json d = Json::object();
        d.set("range", range);
        d.set("severity", severity);
        d.set("source", "unholyc");
        d.set("message", msg);
        return d;
    }

    // Flags for the check: initializationOptions.compilerArgs, then one flag per line
    // of <workspace>/compile_flags.txt (clangd's convention), so a project's target
    // (`--target=x86_64-elf`, -ffreestanding, -D...) lives with the project. Read on
    // every check: editing the file needs no server restart.
    // Relative paths in include flags are relative to compile_flags.txt (as in clangd),
    // not to the directory the check happens to run in.
    std::vector<std::string> checkFlags() const {
        std::vector<std::string> flags = compilerArgs;
        if (root.empty()) return flags;
        std::ifstream f(root / "compile_flags.txt");
        static const std::vector<std::string> pathFlags = {
            "-isystem", "-iquote", "-idirafter", "-include", "-I"  // longest first: -I is a prefix
        };
        auto absolute = [&](const std::string& p) {
            fs::path q = p;
            return q.is_relative() ? (root / q).lexically_normal().string() : p;
        };
        bool pathNext = false;
        std::string line;
        while (std::getline(f, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;
            if (pathNext) { flags.push_back(absolute(line)); pathNext = false; continue; }
            bool done = false;
            for (auto& pf : pathFlags) {
                if (line.rfind(pf, 0) != 0) continue;
                std::string rest = trim(line.substr(pf.size()));
                if (rest.empty()) { flags.push_back(pf); pathNext = true; }   // `-isystem` + next line
                else flags.push_back(pf + absolute(rest));                     // `-isystem<dir>` / `-I <dir>`
                done = true;
                break;
            }
            if (!done) flags.push_back(line);
        }
        return flags;
    }

    void check(const std::string& path) {
        fs::path file = path;
        std::error_code ec;
        fs::path checkRoot = file.parent_path();
        if (!root.empty()) {
            fs::path rel = fs::relative(file, root, ec);
            if (!ec && !rel.empty() && rel.native()[0] != '.') checkRoot = root;
        }
        checkRoot = normPath(checkRoot);

        fs::path out = tmpDir / "out";
        fs::remove_all(out, ec);
        fs::create_directories(out, ec);

        std::string self = selfExePath(argv0.c_str()).string();
        if (self.empty()) self = argv0;

        std::map<std::string, Json> byFile;
        byFile[path] = Json::array();
        std::string liveKey;

        // -ffreestanding changes the generated code, so the transpile runs get it too.
        std::vector<std::string> flags = checkFlags();
        bool freestanding = std::find(flags.begin(), flags.end(), "-ffreestanding") != flags.end();
        std::string uhcFlags = freestanding ? " -ffreestanding" : "";

        // Open document: check the editor buffer, not the file on disk. The buffer is
        // written to a temp file and read in place of the file (--overlay) while the
        // whole project is transpiled: in a headerless project an edit can change the
        // generated headers every other file sees.
        std::string overlay;
        {
            bool        haveLive = false;
            std::string liveText;
            {
                std::lock_guard<std::mutex> lock(docMutex);
                auto it = docs.find(path);
                if (it != docs.end()) { haveLive = true; liveText = it->second.text; }
            }
            if (haveLive) {
                fs::path liveDir = tmpDir / "live";
                fs::create_directories(liveDir, ec);
                fs::path liveFile = liveDir / file.filename();
                std::ofstream lf(liveFile, std::ios::binary);
                lf << liveText;
                overlay = " --overlay " + shq(file.string()) + " " + shq(liveFile.string());
            }
        }

        std::string tout;
        int rc = runCapture(checkRoot.string(), shq(self) + " " + shq(checkRoot.string()) + " " +
                            shq(out.string()) + uhcFlags + overlay, tout);
        if (rc != 0) {
            byFile[path].push(diag(0, 0, 1, 1, "unholyc failed:\n" + trim(tout)));
        } else {
            fs::path rel = fs::relative(file, checkRoot, ec);
            fs::path gen = out / rel;
            gen.replace_extension(file.extension() == ".uhh" ? ".hh" : ".cc");

            std::string cmd = shq(cxx) + " -std=c++17 -fsyntax-only -x c++ -Wno-pragma-once-outside-header";
            for (auto it = fs::recursive_directory_iterator(out, ec);
                 it != fs::recursive_directory_iterator(); it.increment(ec))
                if (it->is_directory(ec)) cmd += " -I" + shq(it->path().string());
            cmd += " -I" + shq(out.string());
            if (!stdlibPrefix.empty() && !freestanding)
                cmd += " -I" + shq((stdlibPrefix / "include").string());
            for (auto& a : flags) cmd += " " + shq(a);
            cmd += " " + shq(gen.string());

            std::string cout_;
            runCapture(checkRoot.string(), cmd, cout_);

            static const std::regex lineRe(R"(^(.+?):(\d+):(?:(\d+):)? (fatal error|error|warning): (.*)$)");
            std::string outKey = normPath(out);
            for (auto& l : splitLines(cout_)) {
                std::smatch m;
                if (!std::regex_match(l, m, lineRe)) continue;
                fs::path p = m[1].str();
                if (p.is_relative()) p = checkRoot / p;
                std::string key = normPath(p);
                int ln  = std::max(0, std::stoi(m[2].str()) - 1);
                int col = m[3].matched ? std::max(0, std::stoi(m[3].str()) - 1) : 0;
                if (key.rfind(outKey, 0) == 0) { key = path; ln = 0; col = 0; } // generated code
                if (!liveKey.empty() && key == liveKey) key = path;            // unsaved buffer
                if (!isUhcFile(key)) continue; // system / C++ headers
                std::string sev = m[4].str();
                int severity = sev == "warning" ? 2 : 1;

                auto flines = splitLines(docText(key));
                int c0 = col, c1 = col + 1;
                if ((size_t)ln < flines.size()) {
                    const std::string& fl = flines[ln];
                    size_t b0 = std::min((size_t)col, fl.size());
                    size_t b1 = b0;
                    while (b1 < fl.size() && isIdentChar(fl[b1])) b1++;
                    if (b1 == b0) b1 = std::min(fl.size(), b0 + 1);
                    c0 = byteToUtf16(fl, b0);
                    c1 = std::max(c0 + 1, byteToUtf16(fl, b1));
                }
                byFile[key].push(diag(ln, c0, c1, severity, m[5].str()));
            }
        }

        std::set<std::string> now;
        for (auto& kv : byFile) {
            if (kv.second.size() > 0) now.insert(kv.first);
            publish(kv.first, kv.second);
        }
        for (auto& f : published[path])
            if (!now.count(f) && !byFile.count(f)) publish(f, Json::array());
        published[path] = now;
    }

    // Check `path` once `delayMs` have passed without another request for it
    // (typing keeps pushing the deadline back).
    void queueCheck(const std::string& path, int delayMs = 0) {
        {
            std::lock_guard<std::mutex> lock(jobMutex);
            due[path] = std::chrono::steady_clock::now() + std::chrono::milliseconds(delayMs);
            if (std::find(jobs.begin(), jobs.end(), path) == jobs.end()) jobs.push_back(path);
        }
        jobCv.notify_one();
    }

    void workerLoop() {
        while (true) {
            std::string path;
            {
                std::unique_lock<std::mutex> lock(jobMutex);
                jobCv.wait(lock, [&] { return stopping || !jobs.empty(); });
                if (stopping) return;
                path = jobs.front();
                auto when = due[path];
                if (when > std::chrono::steady_clock::now()) {
                    jobCv.wait_until(lock, when);
                    continue; // re-evaluate: the deadline may have moved, or we are stopping
                }
                jobs.pop_front();
                due.erase(path);
            }
            try {
                check(path);
            } catch (const std::exception& e) {
                logLine(std::string("diagnostics failed: ") + e.what());
            }
        }
    }

    // ---- dispatch --------------------------------------------------------

    void onInitialize(const Json& id, const Json& params) {
        std::string rootUri = params["rootUri"].str();
        if (rootUri.empty() && params["workspaceFolders"].size() > 0)
            rootUri = params["workspaceFolders"][0]["uri"].str();
        if (!rootUri.empty()) root = normPath(uriToPath(rootUri));
        else if (!params["rootPath"].str().empty()) root = normPath(params["rootPath"].str());

        const Json& opts = params["initializationOptions"];
        if (!opts["cxx"].str().empty()) cxx = opts["cxx"].str();
        else if (const char* e = std::getenv("CXX"); e && *e) cxx = e;
        for (size_t k = 0; k < opts["compilerArgs"].size(); k++)
            compilerArgs.push_back(opts["compilerArgs"][k].str());

        stdlibPrefix = findStdlibPrefix(argv0.c_str());
        buildIndex();

        Json sync = Json::object();
        sync.set("openClose", true);
        sync.set("change", 1);
        Json save = Json::object();
        save.set("includeText", false);
        sync.set("save", save);

        Json triggers = Json::array();
        triggers.push(".");
        Json comp = Json::object();
        comp.set("triggerCharacters", triggers);
        comp.set("resolveProvider", false);

        Json caps = Json::object();
        caps.set("textDocumentSync", sync);
        caps.set("completionProvider", comp);
        caps.set("hoverProvider", true);
        caps.set("definitionProvider", true);

        Json info = Json::object();
        info.set("name", "unholyc");

        Json result = Json::object();
        result.set("capabilities", caps);
        result.set("serverInfo", info);
        reply(id, result);
    }

    void onDocument(const std::string& method, const Json& params) {
        const Json& td  = params["textDocument"];
        std::string uri = td["uri"].str();
        std::string path = normPath(uriToPath(uri));

        if (method == "textDocument/didOpen") {
            {
                std::lock_guard<std::mutex> lock(docMutex);
                docs[path] = { uri, td["text"].str() };
            }
            if (isUhcFile(path)) {
                indexText(path, td["text"].str(), false, false);
                queueCheck(path);
            }
        } else if (method == "textDocument/didChange") {
            const Json& changes = params["contentChanges"];
            if (changes.size() == 0) return;
            std::string text;
            {
                std::lock_guard<std::mutex> lock(docMutex);
                text = docs[path].text;
                for (size_t k = 0; k < changes.size(); k++) {
                    const Json& c = changes[k];
                    if (c["range"].isNull()) { text = c["text"].str(); continue; }
                    size_t a = offsetOf(text, c["range"]["start"]);
                    size_t b = offsetOf(text, c["range"]["end"]);
                    if (b < a) std::swap(a, b);
                    text.replace(a, b - a, c["text"].str());
                }
                docs[path] = { uri, text };
            }
            if (isUhcFile(path)) {
                indexText(path, text, false, false);
                queueCheck(path, 600);
            }
        } else if (method == "textDocument/didSave") {
            if (isUhcFile(path)) {
                std::string text = docText(path);
                indexText(path, text, false, false);
                queueCheck(path);
            }
        } else if (method == "textDocument/didClose") {
            std::lock_guard<std::mutex> lock(docMutex);
            docs.erase(path);
        }
    }

    // Returns false when the server should exit.
    bool handle(const Json& msg, int& exitCode) {
        std::string method = msg["method"].str();
        const Json& id     = msg["id"];
        const Json& params = msg["params"];
        bool isRequest     = !id.isNull();

        if (method == "initialize") { onInitialize(id, params); return true; }
        if (method == "initialized") return true;
        if (method == "shutdown") { shutdownRequested = true; reply(id, Json()); return true; }
        if (method == "exit") { exitCode = shutdownRequested ? 0 : 1; return false; }
        if (method.rfind("textDocument/did", 0) == 0) { onDocument(method, params); return true; }
        if (method == "textDocument/completion") { reply(id, completion(params)); return true; }
        if (method == "textDocument/hover")      { reply(id, hover(params)); return true; }
        if (method == "textDocument/definition") { reply(id, definition(params)); return true; }

        if (isRequest && !method.empty()) replyError(id, -32601, "method not found: " + method);
        return true;
    }

    int run() {
        tmpDir = fs::temp_directory_path() / ("unholyc-lsp-" + std::to_string((long long)UHC_GETPID()));
        worker = std::thread([this] { workerLoop(); });

        int exitCode = 1;
        std::string body;
        while (readMessage(body)) {
            Json msg;
            JsonParser parser(body);
            if (!parser.parse(msg)) {
                logLine("invalid JSON message");
                continue;
            }
            bool keepGoing = true;
            try {
                keepGoing = handle(msg, exitCode);
            } catch (const std::exception& e) {
                logLine(std::string("error: ") + e.what());
                if (!msg["id"].isNull()) replyError(msg["id"], -32603, e.what());
            }
            if (!keepGoing) break;
        }

        {
            std::lock_guard<std::mutex> lock(jobMutex);
            stopping = true;
        }
        jobCv.notify_all();
        worker.join();
        std::error_code ec;
        fs::remove_all(tmpDir, ec);
        return exitCode;
    }
};

} // namespace

int runLanguageServer(int argc, char* argv[]) {
    (void)argc;
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    Server server;
    server.argv0 = argv[0];
    return server.run();
}
