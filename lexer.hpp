// Shared by transpiler.cpp and lsp.cpp: the UnholyC lexer and the UHC -> C++
// primitive type table. Header-only so both translation units see one definition.
#pragma once

#include <cctype>
#include <string>
#include <unordered_map>
#include <vector>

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

inline const std::unordered_map<std::string, std::string> TYPE_MAP = {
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
