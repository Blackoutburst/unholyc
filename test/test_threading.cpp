#include <catch2/catch_all.hpp>
#include <uhcstd.hh>

// ──────────────────────────────────────────────────────────────────────────────
// Mutex
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Mutex construct/lock/unlock/destroy", "[mutex]") {
    {
        Mutex m;
        m.lock();
        m.unlock();
    }
    SUCCEED("no crash");
}

TEST_CASE("Mutex::tryLock", "[mutex]") {
    Mutex m;
    CHECK(m.tryLock() != 0);
    CHECK(m.tryLock() == 0); // already held (non-recursive)
    m.unlock();
    m.lock();
    CHECK(m.tryLock() == 0);
    m.unlock();
    CHECK(m.tryLock() != 0);
    m.unlock();
}

static unsigned char g_otherGot = 1;

static void* tryLockFromOtherThread(void* arg) {
    Mutex* m = (Mutex*)arg;
    g_otherGot = m->tryLock();
    if (g_otherGot) m->unlock();
    return nullptr;
}

TEST_CASE("Mutex held by one thread blocks tryLock from another", "[mutex]") {
    Mutex m;
    m.lock();
    Thread held(tryLockFromOtherThread, &m);
    held.join();
    CHECK(g_otherGot == 0);
    m.unlock();

    Thread freeT(tryLockFromOtherThread, &m);
    freeT.join();
    CHECK(g_otherGot != 0);
}

// ──────────────────────────────────────────────────────────────────────────────
// Thread
// ──────────────────────────────────────────────────────────────────────────────

static void* setFlag(void* arg) {
    *(int*)arg = 123;
    return nullptr;
}

TEST_CASE("Thread runs fn(arg) and join waits for it", "[thread]") {
    int flag = 0;
    Thread t(setFlag, &flag);
    CHECK(t.isJoinable());
    t.join();
    CHECK(flag == 123);
    CHECK(t.isJoinable() == 0);
    t.join(); // second join is a no-op
}

TEST_CASE("Thread default-constructed is not joinable", "[thread]") {
    Thread t;
    CHECK(t.isJoinable() == 0);
}

TEST_CASE("Thread is movable", "[thread]") {
    int flag = 0;
    Thread a(setFlag, &flag);
    Thread b = (Thread&&)a;
    CHECK(a.isJoinable() == 0);
    CHECK(b.isJoinable());
    b.join();
    CHECK(flag == 123);
}

// ──────────────────────────────────────────────────────────────────────────────
// Thread + Mutex — shared counter
// ──────────────────────────────────────────────────────────────────────────────

static Mutex* g_mutex = nullptr;
static int    g_counter = 0;
static int    g_iterations = 0;

static void* workerFn(void* arg) {
    (void)arg;
    for (int i = 0; i < g_iterations; i++) {
        g_mutex->lock();
        g_counter++;
        g_mutex->unlock();
    }
    return nullptr;
}

TEST_CASE("Thread two workers increment shared counter", "[thread]") {
    Mutex m;
    g_mutex      = &m;
    g_counter    = 0;
    g_iterations = 5;

    int id1 = 1, id2 = 2;
    Thread t1(workerFn, &id1);
    Thread t2(workerFn, &id2);
    t1.join();
    t2.join();

    CHECK(g_counter == 10);
    g_mutex = nullptr;
}

TEST_CASE("Thread four workers increment shared counter", "[thread]") {
    Mutex m;
    g_mutex      = &m;
    g_counter    = 0;
    g_iterations = 10000;

    int ids[4] = {0, 1, 2, 3};
    Thread threads[4];
    for (int i = 0; i < 4; i++)
        threads[i] = Thread(workerFn, &ids[i]); // move assignment
    for (int i = 0; i < 4; i++)
        threads[i].join();

    CHECK(g_counter == 40000);
    g_mutex = nullptr;
}
