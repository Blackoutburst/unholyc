#include <catch2/catch_all.hpp>
#include <uhcstd.hh>
#include <uhcmath.hh>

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

TEST_CASE("List empty state", "[list]") {
    List<int> lst;
    CHECK(lst.size() == 0);
    CHECK(lst.isEmpty());
    CHECK(lst.begin() == lst.end());
    CHECK(lst.indexOf(1) == -1);
}

TEST_CASE("List::push and size", "[list]") {
    List<int> lst;
    lst.push(10).push(20).push(30); // push chains
    CHECK(lst.size() == 3);
    CHECK(lst.isEmpty() == 0);
}

TEST_CASE("List::first and last", "[list]") {
    auto lst = makeList({10, 20, 30});
    CHECK(lst.first() == 10);
    CHECK(lst.last()  == 30);
    lst.first() = 1;
    lst.last() = 3;
    CHECK(listIs(lst, {1, 20, 3}));
}

TEST_CASE("List::get and operator[]", "[list]") {
    auto lst = makeList({10, 20, 30});
    CHECK(lst.get(0) == 10);
    CHECK(lst.get(1) == 20);
    CHECK(lst[2] == 30);
    lst[1] = 21;
    CHECK(lst.get(1) == 21);
}

TEST_CASE("List::set", "[list]") {
    auto lst = makeList({10, 20});
    lst.set(1, 99);
    CHECK(lst.get(1) == 99);
}

TEST_CASE("List::insert in the middle", "[list]") {
    auto lst = makeList({10, 30});
    lst.insert(1, 20);
    CHECK(listIs(lst, {10, 20, 30}));
}

TEST_CASE("List::insert at front and at end", "[list]") {
    auto lst = makeList({10});
    lst.insert(0, 5);
    CHECK(lst.first() == 5);
    lst.insert(lst.size(), 15);
    CHECK(listIs(lst, {5, 10, 15}));
}

TEST_CASE("List::insert into a full list grows it", "[list]") {
    List<int> lst;
    for (int i = 0; i < 4; i++) lst.push(i); // initial capacity is 4
    lst.insert(2, 100);
    CHECK(listIs(lst, {0, 1, 100, 2, 3}));
    lst.insert(0, -1);
    CHECK(listIs(lst, {-1, 0, 1, 100, 2, 3}));
}

TEST_CASE("List::pushFront", "[list]") {
    auto lst = makeList({2, 3});
    lst.pushFront(1);
    CHECK(listIs(lst, {1, 2, 3}));
}

TEST_CASE("List::pop returns and removes the last element", "[list]") {
    auto lst = makeList({1, 2, 3});
    CHECK(lst.pop() == 3);
    CHECK(lst.pop() == 2);
    CHECK(lst.size() == 1);
    CHECK(lst.pop() == 1);
    CHECK(lst.isEmpty());
}

TEST_CASE("List::remove found", "[list]") {
    auto lst = makeList({10, 20, 30, 20});
    CHECK(lst.remove(20) != 0);
    CHECK(listIs(lst, {10, 30, 20})); // only the first match
}

TEST_CASE("List::remove not found", "[list]") {
    auto lst = makeList({10});
    CHECK(lst.remove(99) == 0);
    CHECK(lst.size() == 1);
}

TEST_CASE("List::removeAt", "[list]") {
    auto lst = makeList({10, 20, 30});
    lst.removeAt(1);
    CHECK(listIs(lst, {10, 30}));
    lst.removeAt(5); // out of range: no-op
    CHECK(lst.size() == 2);
    lst.removeAt(1);
    lst.removeAt(0);
    CHECK(lst.isEmpty());
}

TEST_CASE("List::indexOf and contains", "[list]") {
    auto lst = makeList({5, 6, 7, 6});
    CHECK(lst.indexOf(6) == 1);
    CHECK(lst.indexOf(7) == 2);
    CHECK(lst.indexOf(8) == -1);
    CHECK(lst.contains(5));
    CHECK(lst.contains(9) == 0);
}

TEST_CASE("List::clear", "[list]") {
    auto lst = makeList({1, 2});
    lst.clear();
    CHECK(lst.size() == 0);
    lst.push(3); // usable after clear
    CHECK(lst.first() == 3);
}

TEST_CASE("List::reserve keeps elements and avoids regrowth", "[list]") {
    auto lst = makeList({1, 2, 3});
    lst.reserve(100);
    CHECK(listIs(lst, {1, 2, 3}));
    int* before = lst.data();
    for (int i = 0; i < 97; i++) lst.push(i);
    CHECK(lst.data() == before);
    CHECK(lst.size() == 100);
}

TEST_CASE("List grows through many pushes", "[list]") {
    List<int> lst;
    for (int i = 0; i < 10000; i++) lst.push(i);
    REQUIRE(lst.size() == 10000);
    long long sum = 0;
    for (int v : lst) sum += v;
    CHECK(sum == 10000LL * 9999 / 2);
    CHECK(lst[9999] == 9999);
}

TEST_CASE("List push of its own element survives growth", "[list]") {
    auto lst = makeList({1, 2, 3, 4}); // full at capacity 4
    lst.push(lst[0]);
    CHECK(listIs(lst, {1, 2, 3, 4, 1}));
}

TEST_CASE("List range-for and data()", "[list]") {
    auto lst = makeList({1, 2, 3});
    for (int& v : lst) v *= 10;
    CHECK(listIs(lst, {10, 20, 30}));
    CHECK(lst.data()[1] == 20);
}

TEST_CASE("List copy is deep", "[list]") {
    auto a = makeList({1, 2, 3});
    List<int> b(a);
    b.push(4);
    b[0] = 100;
    CHECK(listIs(a, {1, 2, 3}));
    CHECK(listIs(b, {100, 2, 3, 4}));

    List<int> c = makeList({9});
    c = a;
    CHECK(listIs(c, {1, 2, 3}));
    c.push(5);
    CHECK(a.size() == 3);
}

TEST_CASE("List works with float elements", "[list]") {
    List<float> lst;
    lst.push(1.5f);
    lst.push(2.5f);
    CHECK(lst.size() == 2);
    CHECK(lst.first() == 1.5f);
    CHECK(lst.last()  == 2.5f);
}

TEST_CASE("List works with Vector3f elements", "[list]") {
    List<Vector3f> lst;
    lst.push(Vector3f(1.0f, 0.0f, 0.0f));
    lst.push(Vector3f(0.0f, 1.0f, 0.0f));
    CHECK(lst.size() == 2);
    CHECK(lst.get(0).x == 1.0f);
    CHECK(lst.get(1).y == 1.0f);
}

TEST_CASE("List works with String elements", "[list]") {
    List<String> lst;
    lst.push(String("a"));
    lst.push(String("b"));
    lst.insert(1, String("mid"));
    for (int i = 0; i < 20; i++) lst.push(String::format("s%d", i)); // forces moves on growth
    CHECK(lst.size() == 23);
    CHECK(lst[0] == String("a"));
    CHECK(lst[1] == String("mid"));
    CHECK(lst[2] == String("b"));
    CHECK(lst[22] == String("s19"));
    CHECK(lst.indexOf(String("s5")) == 8);
    CHECK(lst.remove(String("mid")));
    CHECK(lst[1] == String("b"));
    String popped = lst.pop();
    CHECK(popped == String("s19"));

    List<String> copy(lst);
    copy[0] += "!";
    CHECK(lst[0] == String("a"));
    CHECK(copy[0] == String("a!"));
}

TEST_CASE("List of Lists", "[list]") {
    List<List<int>> grid;
    for (int r = 0; r < 5; r++) {
        List<int> row;
        for (int c = 0; c < 5; c++) row.push(r * 10 + c);
        grid.push(row);
    }
    CHECK(grid.size() == 5);
    CHECK(grid[3][4] == 34);
}

struct Counted {
    static inline int copies = 0, live = 0;
    int v = 0;
    Counted(int x) : v(x) { live++; }
    Counted(const Counted& o) : v(o.v) { copies++; live++; }
    Counted(Counted&& o) noexcept : v(o.v) { o.v = -1; live++; }
    Counted& operator=(const Counted& o) { v = o.v; copies++; return *this; }
    Counted& operator=(Counted&& o) noexcept { v = o.v; o.v = -1; return *this; }
    ~Counted() { live--; }
};

TEST_CASE("List moves temporaries instead of copying them", "[list]") {
    Counted::copies = 0;
    {
        List<Counted> l;
        for (int i = 0; i < 100; i++) l.push(Counted(i));
        l.insert(1, Counted(500));
        l.pushFront(Counted(600));
        CHECK(Counted::copies == 0);
        Counted keep(7);
        l.push(keep);
        CHECK(Counted::copies == 1);
        CHECK(keep.v == 7);
        CHECK(l[0].v == 600);
        CHECK(l[1].v == 0);
        CHECK(l[2].v == 500);
        CHECK(l.size() == 103);
    }
    CHECK(Counted::live == 0);
}

TEST_CASE("List::push of its own element while growing", "[list]") {
    List<String> l;
    l.push(String("first"));
    for (int i = 0; i < 40; i++) l.push(l[0]);
    CHECK(l.size() == 41);
    CHECK(l[0] == String("first"));
    CHECK(l[40] == String("first"));
}

TEST_CASE("List::sort is stable and sorts any size", "[list]") {
    struct Item { int key, order; };
    unsigned seed = 1;
    for (int n : {0, 1, 2, 15, 16, 17, 31, 32, 33, 48, 100, 1000, 4097}) {
        for (int keys : {3, 1000000}) {
            List<Item> l;
            for (int i = 0; i < n; i++) {
                seed = seed * 1103515245u + 12345u;
                l.push(Item{(int)((seed >> 8) % keys), i});
            }
            l.sort([](Item a, Item b) { return a.key < b.key; });
            bool ok = l.size() == (unsigned long long)n;
            for (int i = 1; i < n; i++)
                if (l[i - 1].key > l[i].key ||
                    (l[i - 1].key == l[i].key && l[i - 1].order > l[i].order)) ok = false;
            INFO("n=" << n << " keys=" << keys);
            CHECK(ok);
        }
    }
    Counted::live = 0;
    {
        List<Counted> l;
        for (int i = 0; i < 500; i++) l.push(Counted((i * 7919) % 500));
        l.sort([](const Counted& a, const Counted& b) { return a.v < b.v; });
        bool ok = true;
        for (int i = 0; i < 500; i++) if (l[i].v != i) ok = false;
        CHECK(ok);
    }
    CHECK(Counted::live == 0);
}
