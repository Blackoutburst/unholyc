#include <catch2/catch_all.hpp>
#include <uhcmath.hh>
#include <string.h>

using Catch::Approx;

// ──────────────────────────────────────────────────────────────────────────────
// Math scalar
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Math::rad", "[math]") {
    CHECK(Math::rad(0.0f)   == Approx(0.0f));
    CHECK(Math::rad(90.0f)  == Approx((float)M_PI / 2.0f).epsilon(0.001));
    CHECK(Math::rad(180.0f) == Approx((float)M_PI).epsilon(0.001));
    CHECK(Math::rad(360.0f) == Approx(2.0f * (float)M_PI).epsilon(0.001));
}

TEST_CASE("Math::deg", "[math]") {
    CHECK(Math::deg(0.0f) == Approx(0.0f));
    CHECK(Math::deg((float)M_PI) == Approx(180.0f).epsilon(0.0001));
    CHECK(Math::deg(Math::rad(37.5f)) == Approx(37.5f).epsilon(0.0001));
}

TEST_CASE("Math::sign", "[math]") {
    CHECK(Math::sign(-42) == -1);
    CHECK(Math::sign(0)   ==  0);
    CHECK(Math::sign(7)   ==  1);
    CHECK(Math::sign(-1.5f) == -1.0f);
    CHECK(Math::sign(0.0f)  ==  0.0f);
    CHECK(Math::sign(3.7f)  ==  1.0f);
    CHECK(Math::sign(-2.0)  == -1.0);
}

TEST_CASE("Math::clamp", "[math]") {
    CHECK(Math::clamp(-5,  0, 100) ==   0);
    CHECK(Math::clamp(50,  0, 100) ==  50);
    CHECK(Math::clamp(150, 0, 100) == 100);
    CHECK(Math::clamp(0,   0, 100) ==   0);
    CHECK(Math::clamp(100, 0, 100) == 100);

    CHECK(Math::clamp(-0.5f, 0.0f, 1.0f) == 0.0f);
    CHECK(Math::clamp(0.5f,  0.0f, 1.0f) == 0.5f);
    CHECK(Math::clamp(1.8f,  0.0f, 1.0f) == 1.0f);
}

TEST_CASE("Math::min / max / abs", "[math]") {
    CHECK(Math::min(3, 7) == 3);
    CHECK(Math::min(-2.5f, 1.0f) == -2.5f);
    CHECK(Math::max(3, 7) == 7);
    CHECK(Math::max(-2.5f, 1.0f) == 1.0f);
    CHECK(Math::abs(-9) == 9);
    CHECK(Math::abs(9) == 9);
    CHECK(Math::abs(-0.25f) == 0.25f);
    CHECK(Math::abs(-5LL) == 5LL);
}

TEST_CASE("Math::lerp", "[math]") {
    CHECK(Math::lerp(0.0f, 10.0f, 0.0f)  == Approx(0.0f));
    CHECK(Math::lerp(0.0f, 10.0f, 0.5f)  == Approx(5.0f));
    CHECK(Math::lerp(0.0f, 10.0f, 1.0f)  == Approx(10.0f));
    CHECK(Math::lerp(2.0f, -2.0f, 0.25f) == Approx(1.0f));
    CHECK(Math::lerp(0.0f, 10.0f, 2.0f)  == Approx(20.0f)); // not clamped
}

// ──────────────────────────────────────────────────────────────────────────────
// Vector3f
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Vector3f default init is zero, scalar and component constructors", "[vector]") {
    Vector3f v;
    CHECK(v.x == 0.0f);
    CHECK(v.y == 0.0f);
    CHECK(v.z == 0.0f);

    Vector3f s(2.5f);
    CHECK(s.x == 2.5f);
    CHECK(s.y == 2.5f);
    CHECK(s.z == 2.5f);

    Vector3f c(1.0f, 2.0f, 3.0f);
    CHECK(c.x == 1.0f);
    CHECK(c.y == 2.0f);
    CHECK(c.z == 3.0f);
}

TEST_CASE("Vector3f::set returns itself", "[vector]") {
    Vector3f v;
    Vector3f& r = v.set(1.0f, 2.0f, 3.0f);
    CHECK((&r == &v));
    CHECK((v == Vector3f(1.0f, 2.0f, 3.0f)));
}

TEST_CASE("Vector3f::equals", "[vector]") {
    Vector3f a(1.0f, 2.0f, 3.0f), b(1.0f, 2.0f, 3.0f), c(1.0f, 2.0f, 4.0f);
    CHECK(a.equals(b));
    CHECK_FALSE(a.equals(c));
    CHECK((a == b));
    CHECK((a != c));
}

TEST_CASE("Vector3f::length", "[vector]") {
    CHECK(Vector3f(3.0f, 4.0f, 0.0f).length() == Approx(5.0f));
    CHECK(Vector3f(1.0f, 0.0f, 0.0f).length() == Approx(1.0f));
    CHECK(Vector3f(2.0f, 3.0f, 6.0f).length() == Approx(7.0f));
}

TEST_CASE("Vector3f::normalize", "[vector]") {
    Vector3f v(3.0f, 4.0f, 0.0f);
    v.normalize();
    CHECK(v.length() == Approx(1.0f).epsilon(0.001f));
    CHECK(v.x == Approx(0.6f).epsilon(0.001f));
    CHECK(v.y == Approx(0.8f).epsilon(0.001f));

    // zero vector: unchanged, no NaN
    Vector3f z;
    z.normalize();
    CHECK(z.x == 0.0f);
    CHECK(z.y == 0.0f);
    CHECK(z.z == 0.0f);
}

TEST_CASE("Vector3f::dot", "[vector]") {
    Vector3f right(1.0f, 0.0f, 0.0f), up(0.0f, 1.0f, 0.0f), fwd(0.0f, 0.0f, 1.0f);
    CHECK(right.dot(up)    == Approx(0.0f));
    CHECK(right.dot(right) == Approx(1.0f));
    CHECK(right.dot(fwd)   == Approx(0.0f));
    CHECK(Vector3f(1.0f, 2.0f, 3.0f).dot(Vector3f(4.0f, 5.0f, 6.0f)) == Approx(32.0f));
}

TEST_CASE("Vector3f::cross", "[vector]") {
    Vector3f right(1.0f, 0.0f, 0.0f), up(0.0f, 1.0f, 0.0f);
    Vector3f r = right.cross(up);
    CHECK((r == Vector3f(0.0f, 0.0f, 1.0f)));
    CHECK((up.cross(right) == Vector3f(0.0f, 0.0f, -1.0f)));
    // (1,2,3) x (4,5,6) = (2*6-3*5, 3*4-1*6, 1*5-2*4) = (-3, 6, -3)
    CHECK((Vector3f(1.0f, 2.0f, 3.0f).cross(Vector3f(4.0f, 5.0f, 6.0f)) == Vector3f(-3.0f, 6.0f, -3.0f)));
}

TEST_CASE("Vector3f in-place arithmetic", "[vector]") {
    Vector3f p(1.0f, 2.0f, 3.0f), q(4.0f, 5.0f, 6.0f);

    Vector3f r = p;
    r.add(q);
    CHECK((r == Vector3f(5.0f, 7.0f, 9.0f)));

    r = q;
    r.sub(p);
    CHECK((r == Vector3f(3.0f, 3.0f, 3.0f)));

    r = p;
    r.mul(q);
    CHECK((r == Vector3f(4.0f, 10.0f, 18.0f)));

    r = q;
    r.div(Vector3f(2.0f, 5.0f, 3.0f));
    CHECK((r == Vector3f(2.0f, 1.0f, 2.0f)));

    r = p;
    r.scale(2.0f);
    CHECK((r == Vector3f(2.0f, 4.0f, 6.0f)));

    r = p;
    r.invert();
    CHECK((r == Vector3f(-1.0f, -2.0f, -3.0f)));

    // chaining
    r = p;
    r.add(q).scale(2.0f);
    CHECK((r == Vector3f(10.0f, 14.0f, 18.0f)));
    CHECK((p == Vector3f(1.0f, 2.0f, 3.0f)));
}

TEST_CASE("Vector3f operators", "[vector]") {
    Vector3f p(1.0f, 2.0f, 3.0f), q(4.0f, 5.0f, 6.0f);

    CHECK((p + q == Vector3f(5.0f, 7.0f, 9.0f)));
    CHECK((q - p == Vector3f(3.0f, 3.0f, 3.0f)));
    CHECK((-p == Vector3f(-1.0f, -2.0f, -3.0f)));
    CHECK((p * 3.0f == Vector3f(3.0f, 6.0f, 9.0f)));
    CHECK((q / 2.0f == Vector3f(2.0f, 2.5f, 3.0f)));
    CHECK((p * q == Vector3f(4.0f, 10.0f, 18.0f)));
    CHECK((q / p == Vector3f(4.0f, 2.5f, 2.0f)));

    Vector3f r = p;
    r += q;
    CHECK((r == Vector3f(5.0f, 7.0f, 9.0f)));
    r -= q;
    CHECK((r == p));
    r *= q;
    CHECK((r == Vector3f(4.0f, 10.0f, 18.0f)));
    r /= q;
    CHECK((r == p));
}

TEST_CASE("Vector3f::toString", "[vector]") {
    Vector3f v(1.0f, -2.5f, 3.0f);
    CHECK(strcmp(v.toString(), "[1, -2.5, 3]") == 0);
}

// ──────────────────────────────────────────────────────────────────────────────
// Vector2 / Vector4
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Vector2f basics", "[vector]") {
    Vector2f v;
    CHECK(v.x == 0.0f);
    CHECK(v.y == 0.0f);
    Vector2f a(3.0f, 4.0f);
    CHECK(a.length() == Approx(5.0f));
    CHECK(a.dot(Vector2f(1.0f, 2.0f)) == Approx(11.0f));
    CHECK((a + Vector2f(1.0f) == Vector2f(4.0f, 5.0f)));
    CHECK((-a == Vector2f(-3.0f, -4.0f)));
    a.normalize();
    CHECK(a.x == Approx(0.6f));
    CHECK(a.y == Approx(0.8f));
    CHECK(strcmp(Vector2f(1.5f, 2.0f).toString(), "[1.5, 2]") == 0);
}

TEST_CASE("Vector4f basics", "[vector]") {
    Vector4f v;
    CHECK(v.x == 0.0f);
    CHECK(v.w == 0.0f);
    Vector4f a(1.0f, 2.0f, 3.0f, 4.0f), b(1.0f, 2.0f, 3.0f, 4.0f), c(1.0f, 2.0f, 3.0f, 5.0f);
    CHECK((a == b));
    CHECK((a != c));
    CHECK(a.dot(b) == Approx(30.0f));
    CHECK(a.length() == Approx(sqrtf(30.0f)));
    CHECK((a * 2.0f == Vector4f(2.0f, 4.0f, 6.0f, 8.0f)));
    CHECK((a - b == Vector4f(0.0f)));
    Vector4f n(0.0f, 0.0f, 0.0f, 2.0f);
    n.normalize();
    CHECK((n == Vector4f(0.0f, 0.0f, 0.0f, 1.0f)));
    CHECK(strcmp(a.toString(), "[1, 2, 3, 4]") == 0);
}

// ──────────────────────────────────────────────────────────────────────────────
// Integer vectors
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Vector3i default init is zero", "[vector][int]") {
    Vector3i v;
    CHECK(v.x == 0);
    CHECK(v.y == 0);
    CHECK(v.z == 0);
}

TEST_CASE("Vector3i set / equals", "[vector][int]") {
    Vector3i a, b(1, 2, 3);
    a.set(1, 2, 3);
    CHECK(a.x == 1);
    CHECK(a.y == 2);
    CHECK(a.z == 3);
    CHECK(a.equals(b));
    a.set(0, 0, 0);
    CHECK_FALSE(a.equals(b));
}

TEST_CASE("Vector3i::length", "[vector][int]") {
    CHECK(Vector3i(3, 4, 0).length() == Approx(5.0f));
}

TEST_CASE("Vector3i::dot", "[vector][int]") {
    Vector3i a(1, 0, 0);
    CHECK(a.dot(Vector3i(0, 1, 0)) == 0);
    CHECK(a.dot(Vector3i(2, 0, 0)) == 2);
}

TEST_CASE("Vector3i::cross", "[vector][int]") {
    Vector3i r = Vector3i(1, 0, 0).cross(Vector3i(0, 1, 0));
    CHECK((r == Vector3i(0, 0, 1)));
}

TEST_CASE("Vector3i arithmetic", "[vector][int]") {
    Vector3i p(1, 2, 3), q(4, 5, 6);
    CHECK((p + q == Vector3i(5, 7, 9)));
    CHECK((q - p == Vector3i(3, 3, 3)));
    CHECK((p * q == Vector3i(4, 10, 18)));
    CHECK((p * 2 == Vector3i(2, 4, 6)));
    CHECK((p / 2 == Vector3i(0, 1, 1))); // integer division
    CHECK((-p == Vector3i(-1, -2, -3)));
    Vector3i r = p;
    r.scale(3);
    CHECK((r == Vector3i(3, 6, 9)));
}

TEST_CASE("Vector2i / Vector4i", "[vector][int]") {
    Vector2i a(7, 9);
    CHECK((a / Vector2i(2, 3) == Vector2i(3, 3)));
    Vector4i b(1, 2, 3, 4);
    CHECK((b + Vector4i(1) == Vector4i(2, 3, 4, 5)));
    CHECK(b.dot(b) == 30);
}
