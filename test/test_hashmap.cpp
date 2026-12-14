#include <catch2/catch_all.hpp>
#include <uhcstd.hh>

// Key whose hash is chosen by the test, to force collisions and probe runs
struct ForcedKey {
    int id;
    unsigned long long h;
    unsigned long long hash() { return h; }
    bool operator==(const ForcedKey& o) const { return id == o.id; }
};

TEST_CASE("HashMap empty state", "[hashmap]") {
    HashMap<String, int> m;
    CHECK(m.size() == 0);
    CHECK(m.isEmpty() != 0);
    CHECK(m.get(String("x")) == nullptr);
    CHECK(m.containsKey(String("x")) == 0);
    CHECK(m.remove(String("x")) == 0);
    CHECK(m.keys().size() == 0);
    int visited = 0;
    for (auto& e : m) { (void)e; visited++; }
    CHECK(visited == 0);
}

TEST_CASE("HashMap::put and size", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("a"), 1);
    m.put(String("b"), 2);
    m.put(String("c"), 3);
    CHECK(m.size() == 3);
    CHECK(m.isEmpty() == 0);
}

TEST_CASE("HashMap::put overwrites existing key", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("key"), 10);
    m.put(String("key"), 99);
    CHECK(m.size() == 1);
    REQUIRE(m.get(String("key")) != nullptr);
    CHECK(*m.get(String("key")) == 99);
}

TEST_CASE("HashMap::get found returns a pointer into the map", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("x"), 42);
    int* v = m.get(String("x"));
    REQUIRE(v != nullptr);
    CHECK(*v == 42);
    *v = 7;
    CHECK(*m.get(String("x")) == 7);
}

TEST_CASE("HashMap::get not found returns nullptr", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("present"), 1);
    CHECK(m.get(String("missing")) == nullptr);
}

TEST_CASE("HashMap::getOrDefault", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("k"), 7);
    CHECK(m.getOrDefault(String("k"), 0) == 7);
    CHECK(m.getOrDefault(String("missing"), -1) == -1);
    CHECK(m.size() == 1);
}

TEST_CASE("HashMap::operator[] inserts default and returns a reference", "[hashmap]") {
    HashMap<String, int> m;
    CHECK(m[String("n")] == 0);
    CHECK(m.size() == 1);
    m[String("n")] += 5;
    m[String("n")]++;
    CHECK(*m.get(String("n")) == 6);
    m[String("o")] = 3;
    CHECK(m.size() == 2);
}

TEST_CASE("HashMap::remove present", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("del"), 5);
    m.put(String("keep"), 6);
    CHECK(m.remove(String("del")) != 0);
    CHECK(m.size() == 1);
    CHECK(m.containsKey(String("del")) == 0);
    CHECK(*m.get(String("keep")) == 6);
}

TEST_CASE("HashMap::remove absent", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("a"), 1);
    CHECK(m.remove(String("nope")) == 0);
    CHECK(m.size() == 1);
}

TEST_CASE("HashMap::containsKey", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("yes"), 1);
    CHECK(m.containsKey(String("yes")) != 0);
    CHECK(m.containsKey(String("no"))  == 0);
}

TEST_CASE("HashMap::containsValue", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("a"), 100);
    m.put(String("b"), 200);
    CHECK(m.containsValue(100) != 0);
    CHECK(m.containsValue(999) == 0);
}

TEST_CASE("HashMap::clear", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("a"), 1);
    m.put(String("b"), 2);
    m.clear();
    CHECK(m.size() == 0);
    CHECK(m.isEmpty() != 0);
    CHECK(m.containsKey(String("a")) == 0);
    m.put(String("c"), 3); // usable after clear
    CHECK(*m.get(String("c")) == 3);
}

TEST_CASE("HashMap::keys", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("x"), 1);
    m.put(String("y"), 2);
    List<String> ks = m.keys();
    REQUIRE(ks.size() == 2);
    CHECK(ks.contains(String("x")));
    CHECK(ks.contains(String("y")));
}

TEST_CASE("HashMap::values", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("a"), 10);
    m.put(String("b"), 20);
    List<int> vs = m.values();
    REQUIRE(vs.size() == 2);
    CHECK(vs.contains(10));
    CHECK(vs.contains(20));
}

TEST_CASE("HashMap::putAll merges entries", "[hashmap]") {
    HashMap<String, int> m1;
    m1.put(String("a"), 1);
    m1.put(String("b"), 2);

    HashMap<String, int> m2;
    m2.put(String("c"), 3);
    m2.put(String("d"), 4);

    m1.putAll(m2);
    CHECK(m1.size() == 4);
    CHECK(*m1.get(String("c")) == 3);
    CHECK(*m1.get(String("d")) == 4);
    CHECK(m2.size() == 2);
}

TEST_CASE("HashMap::putAll overwrites on collision", "[hashmap]") {
    HashMap<String, int> m1;
    m1.put(String("k"), 1);

    HashMap<String, int> m2;
    m2.put(String("k"), 99);

    m1.putAll(m2);
    CHECK(m1.size() == 1);
    CHECK(*m1.get(String("k")) == 99);
}

TEST_CASE("HashMap::putIfAbsent inserts when absent", "[hashmap]") {
    HashMap<String, int> m;
    CHECK(m.putIfAbsent(String("new"), 42) != 0);
    CHECK(*m.get(String("new")) == 42);
}

TEST_CASE("HashMap::putIfAbsent skips when present", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("k"), 1);
    CHECK(m.putIfAbsent(String("k"), 99) == 0);
    CHECK(*m.get(String("k")) == 1);
}

TEST_CASE("HashMap::forEach visits all entries", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("a"), 1);
    m.put(String("b"), 2);
    m.put(String("c"), 3);

    int sum = 0;
    String keys;
    m.forEach([&](String k, int v) {
        sum += v;
        keys += k;
    });
    CHECK(sum == 6);
    CHECK(keys.length == 3);
    CHECK(keys.contains("a"));
    CHECK(keys.contains("b"));
    CHECK(keys.contains("c"));
}

TEST_CASE("HashMap range-for yields key/value entries", "[hashmap]") {
    HashMap<int, int> m;
    for (int i = 1; i <= 10; i++) m.put(i, i * i);
    int count = 0;
    for (auto& e : m) {
        CHECK(e.value == e.key * e.key);
        e.value = -e.key; // entries are mutable through the iterator
        count++;
    }
    CHECK(count == 10);
    CHECK(*m.get(4) == -4);
}

TEST_CASE("HashMap works with int keys", "[hashmap]") {
    HashMap<int, String> m;
    m.put(1, String("one"));
    m.put(2, String("two"));
    CHECK(m.size() == 2);
    CHECK(*m.get(1) == String("one"));
    CHECK(*m.get(2) == String("two"));
    CHECK(m.containsKey(99) == 0);
    CHECK(m.containsValue(String("two")));
}

TEST_CASE("HashMap works with String keys", "[hashmap]") {
    HashMap<String, int> m;
    m.put(String("hello"), 1);
    m.put(String("world"), 2);
    CHECK(m.size() == 2);
    CHECK(*m.get(String("hello")) == 1);
    CHECK(*m.get(String("world")) == 2);
    CHECK(m.containsKey(String("missing")) == 0);
    // a key built differently but equal must be found
    CHECK(m.containsKey(String("hel") + "lo"));
}

TEST_CASE("HashMap grows and keeps every entry", "[hashmap]") {
    HashMap<int, int> m;
    for (int i = 0; i < 1000; i++) m.put(i, i * 2);
    CHECK(m.size() == 1000);
    for (int i = 0; i < 1000; i++) {
        int* v = m.get(i);
        REQUIRE(v != nullptr);
        CHECK(*v == i * 2);
    }
    CHECK(m.get(1000) == nullptr);
}

TEST_CASE("HashMap remove half of many keys", "[hashmap]") {
    HashMap<int, int> m;
    for (int i = 0; i < 500; i++) m.put(i, i);
    for (int i = 0; i < 500; i += 2) CHECK(m.remove(i));
    CHECK(m.size() == 250);
    for (int i = 0; i < 500; i++) {
        if (i % 2 == 0) CHECK(m.containsKey(i) == 0);
        else            CHECK(m.getOrDefault(i, -1) == i);
    }
    for (int i = 0; i < 500; i += 2) m.put(i, -i);
    CHECK(m.size() == 500);
    CHECK(*m.get(10) == -10);
}

TEST_CASE("HashMap all keys colliding", "[hashmap][collision]") {
    HashMap<ForcedKey, int> m;
    for (int i = 0; i < 10; i++) m.put(ForcedKey{i, 42}, i * 10);
    CHECK(m.size() == 10);
    for (int i = 0; i < 10; i++) CHECK(*m.get(ForcedKey{i, 42}) == i * 10);

    // remove from the middle of the probe run: later entries must stay reachable
    CHECK(m.remove(ForcedKey{3, 42}));
    CHECK(m.remove(ForcedKey{0, 42}));
    CHECK(m.size() == 8);
    for (int i = 0; i < 10; i++) {
        if (i == 0 || i == 3) CHECK(m.get(ForcedKey{i, 42}) == nullptr);
        else                  CHECK(m.getOrDefault(ForcedKey{i, 42}, -1) == i * 10);
    }
    m.put(ForcedKey{3, 42}, 333);
    CHECK(*m.get(ForcedKey{3, 42}) == 333);
    CHECK(m.size() == 9);
}

TEST_CASE("HashMap collisions wrapping around the table end", "[hashmap][collision]") {
    // initial capacity 16: hash 15 lands in the last slot, the run wraps to slots 0, 1, ...
    HashMap<ForcedKey, int> m;
    m.put(ForcedKey{1, 15}, 1);
    m.put(ForcedKey{2, 15}, 2);  // slot 0
    m.put(ForcedKey{3, 15}, 3);  // slot 1
    m.put(ForcedKey{4, 1}, 4);   // home 1, pushed to slot 2
    m.put(ForcedKey{5, 0}, 5);   // hash 0 is stored as 1: home 1, slot 3
    REQUIRE(m.size() == 5);

    CHECK(m.remove(ForcedKey{1, 15}));
    CHECK(m.size() == 4);
    CHECK(*m.get(ForcedKey{2, 15}) == 2);
    CHECK(*m.get(ForcedKey{3, 15}) == 3);
    CHECK(*m.get(ForcedKey{4, 1}) == 4);
    CHECK(*m.get(ForcedKey{5, 0}) == 5);

    CHECK(m.remove(ForcedKey{3, 15}));
    CHECK(*m.get(ForcedKey{2, 15}) == 2);
    CHECK(*m.get(ForcedKey{4, 1}) == 4);
    CHECK(*m.get(ForcedKey{5, 0}) == 5);
    CHECK(m.size() == 3);
}

TEST_CASE("HashMap copy is independent", "[hashmap]") {
    HashMap<String, int> a;
    a.put(String("x"), 1);
    HashMap<String, int> b(a);
    b.put(String("x"), 2);
    b.put(String("y"), 3);
    CHECK(*a.get(String("x")) == 1);
    CHECK(a.size() == 1);
    CHECK(b.size() == 2);

    HashMap<String, int> c;
    c.put(String("z"), 9);
    c = a;
    CHECK(c.size() == 1);
    CHECK(c.containsKey(String("z")) == 0);
    CHECK(*c.get(String("x")) == 1);
}
