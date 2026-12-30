#include <catch2/catch_all.hpp>
#include <uhcstd.hh>
#include <math.h>
#include <string.h>
#include <stdlib.h>

using Catch::Approx;

static bool is(String& s, const char* expected) {
    return s.length == strlen(expected) && strcmp(s.cstr(), expected) == 0;
}
static bool is(String&& s, const char* expected) { return is(s, expected); }

// ──────────────────────────────────────────────────────────────────────────────
// Construction / copy
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("String default is empty", "[string]") {
    String s;
    CHECK(s.length == 0);
    CHECK(s.isEmpty());
    REQUIRE(s.cstr() != nullptr);
    CHECK(strcmp(s.cstr(), "") == 0);
}

TEST_CASE("String from C string", "[string]") {
    String s("hello");
    CHECK(s.length == 5);
    CHECK(s.isEmpty() == 0);
    CHECK(strcmp(s.cstr(), "hello") == 0);

    String n((const char*)nullptr);
    CHECK(n.isEmpty());
    CHECK(strcmp(n.cstr(), "") == 0);
}

TEST_CASE("String from first n bytes, including embedded zeros", "[string]") {
    String s("hello world", 5);
    CHECK(is(s, "hello"));
    String z("a\0b", 3);
    CHECK(z.length == 3);
    CHECK(z.charAt(2) == 'b');
}

TEST_CASE("String copy is independent", "[string]") {
    String a("abc");
    String b(a);
    b[0] = 'X';
    CHECK(is(a, "abc"));
    CHECK(is(b, "Xbc"));

    String c("zzz");
    c = a;
    CHECK(is(c, "abc"));
    c += "d";
    CHECK(is(a, "abc"));
}

TEST_CASE("String move leaves the source empty", "[string]") {
    String a("moved");
    String b = (String&&)a;
    CHECK(is(b, "moved"));
    CHECK(a.length == 0);
    CHECK(strcmp(a.cstr(), "") == 0);
}

TEST_CASE("String::dup returns a malloc'd copy", "[string]") {
    String s("dup me");
    char* p = s.dup();
    CHECK(p != s.cstr());
    CHECK(strcmp(p, "dup me") == 0);
    free(p);
}

// ──────────────────────────────────────────────────────────────────────────────
// Access / comparison
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("String::charAt and operator[]", "[string]") {
    String s("abc");
    CHECK(s.charAt(0) == 'a');
    CHECK(s.charAt(2) == 'c');
    CHECK(s[1] == 'b');
    s[1] = 'B';
    CHECK(is(s, "aBc"));
}

TEST_CASE("String equality", "[string]") {
    String a("abc"), b("abc"), c("abd"), d("ab");
    CHECK(a.equals(b));
    CHECK(a == b);
    CHECK_FALSE(a == c);
    CHECK(a != c);
    CHECK(a != d);
    CHECK(a == "abc");          // implicit conversion from C string
    CHECK((String() == String("")));
}

TEST_CASE("String::compareTo and operator<", "[string]") {
    String a("apple"), b("banana");
    CHECK(a.compareTo(b) < 0);
    CHECK(b.compareTo(a) > 0);
    CHECK(a.compareTo(String("apple")) == 0);
    CHECK(a < b);
    CHECK_FALSE(b < a);
    CHECK((String("ab") < String("abc")));
}

TEST_CASE("String::hash", "[string]") {
    String a("key"), b("key"), c("kez");
    CHECK(a.hash() == b.hash());
    CHECK(a.hash() != c.hash());
    CHECK(String().hash() == 1469598103934665603ULL); // FNV-1a offset basis
    CHECK(uhcHash(a) == a.hash());
}

// ──────────────────────────────────────────────────────────────────────────────
// Concatenation
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("String operator+ with Strings, C strings and chars", "[string]") {
    String a("foo"), b("bar");
    CHECK(is(a + b, "foobar"));
    CHECK(is(a + "baz", "foobaz"));
    CHECK(is("pre" + a, "prefoo"));
    CHECK(is(a + '!', "foo!"));
    CHECK(is(a, "foo")); // operands untouched
}

TEST_CASE("String operator+ with numbers", "[string]") {
    String s("n=");
    CHECK(is(s + 42, "n=42"));
    CHECK(is(s + -7, "n=-7"));
    CHECK(is(s + 42u, "n=42"));
    CHECK(is(s + (long long)-9000000000LL, "n=-9000000000"));
    CHECK(is(s + 18446744073709551615ULL, "n=18446744073709551615"));
    CHECK(is(s + (short)-3, "n=-3"));
    CHECK(is(s + (unsigned short)65535, "n=65535"));
    CHECK(is(s + (unsigned char)200, "n=200"));
    CHECK(is(s + 2.5, "n=2.5"));
    CHECK(is(s + 0.25f, "n=0.25"));
}

struct Point {
    int x, y;
    char buf[32];
    const char* toString() { snprintf(buf, sizeof(buf), "(%d,%d)", x, y); return buf; }
};

TEST_CASE("String operator+ with a toString() type", "[string]") {
    Point p{1, 2, {0}};
    String s("p=");
    CHECK(is(s + p, "p=(1,2)"));
}

TEST_CASE("String operator+= and concat change in place", "[string]") {
    String s("a");
    s += String("b");
    s += "c";
    s += 1;
    s += 'd';
    CHECK(is(s, "abc1d"));
    s.concat(String("ef"));
    CHECK(is(s, "abc1def"));
    String e;
    e.concat(String(""));
    CHECK(e.isEmpty());
}

TEST_CASE("String self-concatenation", "[string]") {
    String s("ab");
    s.concat(s);
    CHECK(is(s, "abab"));
    s += s;
    CHECK(is(s, "abababab"));
}

// ──────────────────────────────────────────────────────────────────────────────
// In-place edits
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("String::insert", "[string]") {
    String s("ac");
    s.insert(1, 'b');
    CHECK(is(s, "abc"));
    s.insert(0, '>');
    CHECK(is(s, ">abc"));
    s.insert(s.length, '<');
    CHECK(is(s, ">abc<"));
    s.insert(1000, '!'); // clamped to length
    CHECK(is(s, ">abc<!"));
    String e;
    e.insert(0, 'x');
    CHECK(is(e, "x"));
}

TEST_CASE("String::removeAt", "[string]") {
    String s("abcd");
    s.removeAt(1);
    CHECK(is(s, "acd"));
    s.removeAt(2);
    CHECK(is(s, "ac"));
    s.removeAt(10); // out of range: no-op
    CHECK(is(s, "ac"));
    s.removeAt(0);
    s.removeAt(0);
    CHECK(s.isEmpty());
    CHECK(strcmp(s.cstr(), "") == 0);
}

// ──────────────────────────────────────────────────────────────────────────────
// Search
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("String::contains / startsWith / endsWith", "[string]") {
    String s("hello world");
    CHECK(s.contains("lo w"));
    CHECK(s.contains(""));
    CHECK(s.contains("xyz") == 0);
    CHECK(s.startsWith("hello"));
    CHECK(s.startsWith(""));
    CHECK(s.startsWith("world") == 0);
    CHECK(s.endsWith("world"));
    CHECK(s.endsWith("hello") == 0);
    CHECK(String("hi").startsWith("high") == 0);
    CHECK(String("hi").endsWith("ohi") == 0);
}

TEST_CASE("String::indexOf", "[string]") {
    String s("abcabc");
    CHECK(s.indexOf("bc") == 1);
    CHECK(s.indexOf("bc", 2) == 4);
    CHECK(s.indexOf("bc", 5) == -1);
    CHECK(s.indexOf("x") == -1);
    CHECK(s.indexOf("") == 0);
    CHECK(s.indexOf("", 3) == 3);
    CHECK(s.indexOf("a", 100) == -1);
    CHECK(s.indexOf("abcabcd") == -1);
}

TEST_CASE("String::lastIndexOf", "[string]") {
    String s("abcabc");
    CHECK(s.lastIndexOf("bc") == 4);
    CHECK(s.lastIndexOf("abc") == 3);
    CHECK(s.lastIndexOf("a") == 3);
    CHECK(s.lastIndexOf("x") == -1);
    CHECK(s.lastIndexOf("abcabcabc") == -1);
    CHECK(s.lastIndexOf("abcabc") == 0);
}

// ──────────────────────────────────────────────────────────────────────────────
// Transformations
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("String::substring", "[string]") {
    String s("hello world");
    CHECK(is(s.substring(6), "world"));
    CHECK(is(s.substring(0, 5), "hello"));
    CHECK(is(s.substring(3, 3), ""));
    CHECK(is(s.substring(6, 1000), "world"));
    CHECK(is(s.substring(1000), ""));
    CHECK(is(s.substring(5, 2), "")); // begin > end
}

TEST_CASE("String::toUpperCase / toLowerCase", "[string]") {
    String s("Hello, World 42!");
    CHECK(is(s.toUpperCase(), "HELLO, WORLD 42!"));
    CHECK(is(s.toLowerCase(), "hello, world 42!"));
    CHECK(is(s, "Hello, World 42!"));
    CHECK(String().toUpperCase().isEmpty());
}

TEST_CASE("String::trim / trimStart / trimEnd", "[string]") {
    String s(" \t hi there \n ");
    CHECK(is(s.trim(), "hi there"));
    CHECK(is(s.trimStart(), "hi there \n "));
    CHECK(is(s.trimEnd(), " \t hi there"));
    CHECK(is(String("   ").trim(), ""));
    CHECK(is(String("x").trim(), "x"));
    CHECK(is(String().trim(), ""));
}

TEST_CASE("String::replace", "[string]") {
    String s("a-b-c");
    CHECK(is(s.replace("-", "+"), "a+b+c"));
    CHECK(is(s.replace("-", ""), "abc"));
    CHECK(is(s.replace("-", "--"), "a--b--c"));
    CHECK(is(s.replace("x", "y"), "a-b-c"));
    CHECK(is(s.replace("", "y"), "a-b-c")); // empty from: unchanged
    CHECK(is(String("aaa").replace("aa", "b"), "ba"));
    CHECK(is(String("abab").replace("ab", "ab"), "abab"));
}

TEST_CASE("String::repeat", "[string]") {
    CHECK(is(String("ab").repeat(3), "ababab"));
    CHECK(is(String("ab").repeat(1), "ab"));
    CHECK(is(String("ab").repeat(0), ""));
    CHECK(is(String().repeat(5), ""));
}

TEST_CASE("String::reverse", "[string]") {
    CHECK(is(String("abc").reverse(), "cba"));
    CHECK(is(String("ab").reverse(), "ba"));
    CHECK(is(String("x").reverse(), "x"));
    CHECK(is(String().reverse(), ""));
}

TEST_CASE("String::split", "[string]") {
    List<String> parts = String("a,b,,c").split(",");
    REQUIRE(parts.size() == 4);
    CHECK(is(parts[0], "a"));
    CHECK(is(parts[1], "b"));
    CHECK(is(parts[2], ""));
    CHECK(is(parts[3], "c"));

    List<String> multi = String("one::two::three").split("::");
    REQUIRE(multi.size() == 3);
    CHECK(is(multi[2], "three"));

    List<String> none = String("abc").split(",");
    REQUIRE(none.size() == 1);
    CHECK(is(none[0], "abc"));

    List<String> empty = String("").split(",");
    REQUIRE(empty.size() == 1);
    CHECK(empty[0].isEmpty());

    List<String> edges = String(",x,").split(",");
    REQUIRE(edges.size() == 3);
    CHECK(edges[0].isEmpty());
    CHECK(is(edges[1], "x"));
    CHECK(edges[2].isEmpty());

    List<String> whole = String("a,b").split("");
    REQUIRE(whole.size() == 1);
    CHECK(is(whole[0], "a,b"));
}

TEST_CASE("String::join", "[string]") {
    List<String> parts;
    CHECK(String::join(parts, ", ").isEmpty());
    parts.push(String("a"));
    CHECK(is(String::join(parts, ", "), "a"));
    parts.push(String("b"));
    parts.push(String("c"));
    CHECK(is(String::join(parts, ", "), "a, b, c"));
    CHECK(is(String::join(parts, ""), "abc"));
}

TEST_CASE("String split then join round-trips", "[string]") {
    String s("x|y||z");
    CHECK((String::join(s.split("|"), "|") == s));
}

// ──────────────────────────────────────────────────────────────────────────────
// Parsing / formatting
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("String number parsing", "[string]") {
    CHECK(String("42").toI32() == 42);
    CHECK(String("-17xyz").toI32() == -17);
    CHECK(String("abc").toI32() == 0);
    CHECK(String("").toI32() == 0);
    CHECK(String("9000000000").toI64() == 9000000000LL);
    CHECK(String("-9000000000").toI64() == -9000000000LL);
    CHECK(String("3.5").toF32() == 3.5f);
    CHECK(String("-0.125").toF64() == -0.125);
    CHECK(String("1e3").toF64() == 1000.0);
    CHECK(String("nope").toF64() == 0.0);
}

TEST_CASE("String::format", "[string]") {
    CHECK(is(String::format("%d-%s-%.2f", 7, "x", 1.5), "7-x-1.50"));
    CHECK(is(String::format("plain"), "plain"));
    CHECK(is(String::format("%s", ""), ""));
    String big = String::format("%0500d", 1);
    CHECK(big.length == 500);
    CHECK(big.charAt(499) == '1');
    CHECK(big.charAt(0) == '0');
}

TEST_CASE("String::toString returns the C string", "[string]") {
    String s("tostr");
    CHECK(s.toString() == s.cstr());
    CHECK(strcmp(uhc_tostring(s), "tostr") == 0);
}

// ──────────────────────────────────────────────────────────────────────────────
// Growth
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("String += in a loop", "[string]") {
    String s, x("ab");
    for (int i = 0; i < 1000; i++) { s += x; s += 'c'; s += "de"; }
    REQUIRE(s.length == 5000);
    CHECK(strlen(s.cstr()) == 5000);
    CHECK(s.startsWith("abcdeabcde"));
    CHECK(s.endsWith("abcde"));
    String n;
    n += 42; n += ','; n += -7LL; n += ','; n += 2.5;
    CHECK(is(n, "42,-7,2.5"));
}

TEST_CASE("String appended to itself", "[string]") {
    String s("abc");
    for (int i = 0; i < 6; i++) s += s;
    CHECK(s.length == 192);
    CHECK(s == String("abc").repeat(64));
    String t("hello");
    t += t.cstr() + 3;          // points into t
    CHECK(is(t, "hellolo"));
    String e;
    e += e;
    CHECK(is(e, ""));
    e += (const char*)nullptr;
    CHECK(is(e, ""));
}

TEST_CASE("String append keeps embedded zeros", "[string]") {
    String z("a\0b", 3), s("x");
    s += z;
    s += '\0';
    CHECK(s.length == 5);
    CHECK(s.charAt(3) == 'b');
    CHECK((s + z).length == 8);
}

TEST_CASE("String::reserve", "[string]") {
    String s("abc");
    s.reserve(100);
    CHECK(is(s, "abc"));
    const char* p = s.cstr();
    for (int i = 0; i < 97; i++) s += 'x';
    CHECK(s.cstr() == p);       // no reallocation
    CHECK(s.length == 100);
    s.reserve(1);               // never shrinks
    CHECK(s.length == 100);
    String e;
    e.reserve(10);
    CHECK(is(e, ""));
}

TEST_CASE("String moved from can be used again", "[string]") {
    String a("some text");
    String b = (String&&)a;
    a += "new";
    a.insert(0, '>');
    CHECK(is(a, ">new"));
    CHECK(is(b, "some text"));
}

// ──────────────────────────────────────────────────────────────────────────────
// itoa / utoa / ftoa / atoi / atou / atof
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("itoa and utoa", "[string]") {
    CHECK(is(itoa(0), "0"));
    CHECK(is(itoa(42), "42"));
    CHECK(is(itoa(-7), "-7"));
    CHECK(is(itoa(9223372036854775807LL), "9223372036854775807"));
    CHECK(is(itoa(-9223372036854775807LL - 1), "-9223372036854775808"));
    CHECK(is(utoa(0), "0"));
    CHECK(is(utoa(18446744073709551615ULL), "18446744073709551615"));
}

TEST_CASE("ftoa", "[string]") {
    CHECK(is(ftoa(3.14159), "3.14"));
    CHECK(is(ftoa(-2.5, 1), "-2.5"));
    CHECK(is(ftoa(0.0), "0.00"));
    CHECK(is(ftoa(-0.001), "0.00"));
    CHECK(is(ftoa(-0.001, 3), "-0.001"));
    CHECK(is(ftoa(1.999), "2.00"));
    CHECK(is(ftoa(42.0, 0), "42"));
    CHECK(is(ftoa(1e20, 0), "100000000000000000000"));
    CHECK(is(ftoa(0.5f, 3), "0.500"));
    CHECK(is(ftoa(NAN), "nan"));
    CHECK(is(ftoa(INFINITY), "inf"));
    CHECK(is(ftoa(-INFINITY), "-inf"));
    CHECK(atof(ftoa(-12.75)) == -12.75);
}

TEST_CASE("atoi, atou and atof on a String", "[string]") {
    CHECK(atoi(String("42")) == 42);
    CHECK(atoi(String("  -17abc")) == -17);
    CHECK(atoi(String("abc")) == 0);
    CHECK(atoi(String()) == 0);
    CHECK(atoi(String("99999999999")) == 2147483647);
    CHECK(atoi(String("-99999999999999999999999")) == -2147483647 - 1);
    CHECK(atou(String("18446744073709551615")) == 18446744073709551615ULL);
    CHECK(atou(String("99999999999999999999999")) == 18446744073709551615ULL);
    CHECK(atou(String(" +12")) == 12);
    CHECK(atou(String("-5")) == 0);
    CHECK(atou(String()) == 0);
    CHECK(atof(String("-2.5e2xyz")) == -250.0);
    CHECK(atof(String("nope")) == 0.0);
    CHECK(atoi("12") == 12);    // libc's, on a C string
    CHECK(atof("1.5") == 1.5);
}
