// List's lambda-taking methods: forEach / filter / map / any / all / sort.
// In UHC they take trailing lambdas; from C++ any callable works.
#include <catch2/catch_all.hpp>
#include <uhcstd.hh>

static List<int> makeList(std::initializer_list<int> vals) {
    List<int> lst;
    for (int v : vals) lst.push(v);
    return lst;
}

static bool listIs(List<int>& l, std::initializer_list<int> vals) {
    if (l.size() != vals.size()) return false;
    unsigned long long i = 0;
    for (int v : vals) if (l[i++] != v) return false;
    return true;
}

TEST_CASE("forEach visits every element", "[lambda]") {
    auto nums = makeList({1, 2, 3, 4, 5});
    int count = 0;
    nums.forEach([&](int) { count++; });
    CHECK(count == 5);
}

TEST_CASE("forEach visits in order", "[lambda]") {
    auto nums = makeList({10, 20, 30});
    List<int> seen;
    nums.forEach([&](int n) { seen.push(n); });
    CHECK(listIs(seen, {10, 20, 30}));
}

TEST_CASE("forEach on empty list does not call block", "[lambda]") {
    List<int> empty;
    int count = 0;
    empty.forEach([&](int) { count++; });
    CHECK(count == 0);
}

TEST_CASE("forEach captures local variable", "[lambda]") {
    auto nums = makeList({1, 2, 3, 4, 5});
    int sum = 0;
    nums.forEach([&](int n) { sum += n; });
    CHECK(sum == 15);
}

TEST_CASE("forEach accepts a plain function pointer", "[lambda]") {
    static int total;
    total = 0;
    auto nums = makeList({4, 5});
    void (*fn)(int) = [](int n) { total += n; };
    nums.forEach(fn);
    CHECK(total == 9);
}

TEST_CASE("filter keeps matching elements", "[lambda]") {
    auto nums = makeList({1, 2, 3, 4, 5});
    auto evens = nums.filter([](int n) -> unsigned char { return n % 2 == 0; });
    CHECK(listIs(evens, {2, 4}));
    CHECK(nums.size() == 5); // source untouched
}

TEST_CASE("filter all match", "[lambda]") {
    auto nums = makeList({2, 4, 6});
    auto result = nums.filter([](int n) -> unsigned char { return n % 2 == 0; });
    CHECK(result.size() == 3);
}

TEST_CASE("filter none match returns empty", "[lambda]") {
    auto nums = makeList({1, 3, 5});
    auto result = nums.filter([](int n) -> unsigned char { return n % 2 == 0; });
    CHECK(result.size() == 0);
}

TEST_CASE("filter captures local variable (predicate)", "[lambda]") {
    auto nums = makeList({1, 2, 3, 4, 5, 6});
    int threshold = 3;
    auto big = nums.filter([&](int n) -> unsigned char { return n > threshold; });
    CHECK(listIs(big, {4, 5, 6}));
}

TEST_CASE("map transforms each element", "[lambda]") {
    auto nums = makeList({1, 2, 3, 4, 5});
    auto doubled = nums.map([](int n) -> int { return n * 2; });
    CHECK(listIs(doubled, {2, 4, 6, 8, 10}));
    CHECK(listIs(nums, {1, 2, 3, 4, 5}));
}

TEST_CASE("map preserves size", "[lambda]") {
    auto nums = makeList({10, 20, 30});
    auto result = nums.map([](int n) -> int { return n + 1; });
    CHECK(result.size() == 3);
}

TEST_CASE("map captures local variable", "[lambda]") {
    auto nums = makeList({1, 2, 3});
    int factor = 10;
    auto scaled = nums.map([&](int n) -> int { return n * factor; });
    CHECK(listIs(scaled, {10, 20, 30}));
}

TEST_CASE("map on empty returns empty", "[lambda]") {
    List<int> empty;
    auto result = empty.map([](int n) -> int { return n * 2; });
    CHECK(result.size() == 0);
}

TEST_CASE("map over Strings", "[lambda]") {
    List<String> words;
    words.push(String("a"));
    words.push(String("bc"));
    auto upper = words.map([](String s) -> String { return s.toUpperCase(); });
    REQUIRE(upper.size() == 2);
    CHECK(upper[0] == String("A"));
    CHECK(upper[1] == String("BC"));
}

TEST_CASE("chained filter then map", "[lambda]") {
    auto nums = makeList({1, 2, 3, 4, 5, 6});
    auto scaled = nums.filter([](int n) -> unsigned char { return n % 2 == 0; })
                      .map([](int n) -> int { return n * 10; });
    CHECK(listIs(scaled, {20, 40, 60}));
}

TEST_CASE("any", "[lambda]") {
    auto nums = makeList({1, 3, 5, 6});
    CHECK(nums.any([](int n) -> unsigned char { return n % 2 == 0; }));
    CHECK(nums.any([](int n) -> unsigned char { return n > 10; }) == 0);
    List<int> empty;
    CHECK(empty.any([](int) -> unsigned char { return 1; }) == 0);
}

TEST_CASE("any stops at the first match", "[lambda]") {
    auto nums = makeList({1, 2, 3, 4});
    int calls = 0;
    nums.any([&](int n) -> unsigned char { calls++; return n == 2; });
    CHECK(calls == 2);
}

TEST_CASE("all", "[lambda]") {
    auto nums = makeList({2, 4, 6});
    CHECK(nums.all([](int n) -> unsigned char { return n % 2 == 0; }));
    CHECK(nums.all([](int n) -> unsigned char { return n > 2; }) == 0);
    List<int> empty;
    CHECK(empty.all([](int) -> unsigned char { return 0; }) != 0); // vacuously true
}

TEST_CASE("sort ascending and descending", "[lambda]") {
    auto nums = makeList({5, 1, 4, 2, 3, 1});
    nums.sort([](int a, int b) -> unsigned char { return a < b; });
    CHECK(listIs(nums, {1, 1, 2, 3, 4, 5}));
    nums.sort([](int a, int b) -> unsigned char { return a > b; });
    CHECK(listIs(nums, {5, 4, 3, 2, 1, 1}));
}

TEST_CASE("sort on empty and single-element lists", "[lambda]") {
    List<int> empty;
    empty.sort([](int a, int b) -> unsigned char { return a < b; });
    CHECK(empty.isEmpty());
    auto one = makeList({7});
    one.sort([](int a, int b) -> unsigned char { return a < b; });
    CHECK(listIs(one, {7}));
}

TEST_CASE("sort is stable", "[lambda]") {
    // value = key * 100 + original position; sort by key only
    auto nums = makeList({301, 102, 203, 104, 305, 206, 107});
    nums.sort([](int a, int b) -> unsigned char { return a / 100 < b / 100; });
    CHECK(listIs(nums, {102, 104, 107, 203, 206, 301, 305}));
}

TEST_CASE("sort Strings", "[lambda]") {
    List<String> words = String("pear,apple,fig,banana").split(",");
    words.sort([](String a, String b) -> unsigned char { return a < b; });
    CHECK((String::join(words, ",") == String("apple,banana,fig,pear")));
}
