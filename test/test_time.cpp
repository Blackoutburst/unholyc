#include <catch2/catch_all.hpp>
#include <uhcstd.hh>

TEST_CASE("Time::millis returns increasing value", "[time]") {
    unsigned long long t1 = Time::millis();
    Time::sleep(20);
    unsigned long long t2 = Time::millis();
    CHECK(t2 > t1);
}

TEST_CASE("Time::sleep(100) takes at least 90ms", "[time]") {
    unsigned long long before = Time::millis();
    Time::sleep(100);
    unsigned long long after = Time::millis();
    CHECK(after - before >= 90);
}

TEST_CASE("Time::sleep(100) takes less than 1000ms", "[time]") {
    unsigned long long before = Time::millis();
    Time::sleep(100);
    unsigned long long after = Time::millis();
    CHECK(after - before < 1000);
}

TEST_CASE("Time::millis resolution is millisecond-level", "[time]") {
    unsigned long long t1 = Time::millis();
    Time::sleep(50);
    unsigned long long t2 = Time::millis();
    unsigned long long elapsed = t2 - t1;
    CHECK(elapsed >= 40);
    CHECK(elapsed < 500);
}

TEST_CASE("Time::sleep over one second boundary", "[time]") {
    // exercises the seconds part of the timespec
    unsigned long long before = Time::millis();
    Time::sleep(1005);
    unsigned long long elapsed = Time::millis() - before;
    CHECK(elapsed >= 1000);
    CHECK(elapsed < 2000);
}

TEST_CASE("Time::nanos is monotonic and agrees with millis", "[time]") {
    unsigned long long n1 = Time::nanos();
    unsigned long long n2 = Time::nanos();
    CHECK(n2 >= n1);

    unsigned long long m1 = Time::millis();
    n1 = Time::nanos();
    Time::sleep(30);
    unsigned long long dn = Time::nanos() - n1;
    unsigned long long dm = Time::millis() - m1;
    CHECK(dn >= 25ULL * 1000000ULL);
    CHECK(dn < 500ULL * 1000000ULL);
    // millis is nanos / 1e6 of the same clock
    CHECK((long long)(dn / 1000000ULL) - (long long)dm <= 2);
    CHECK((long long)dm - (long long)(dn / 1000000ULL) <= 2);
}
