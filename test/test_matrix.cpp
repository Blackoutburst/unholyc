#include <catch2/catch_all.hpp>
#include <uhcmath.hh>
#include <math.h>

using Catch::Approx;

static void checkMatrix(Matrix& m, const float (&expected)[16], float margin = 1e-5f) {
    for (int i = 0; i < 16; i++) {
        INFO("index " << i);
        CHECK(m.values[i] == Approx(expected[i]).margin(margin));
    }
}

static void checkIdentity(Matrix m, float margin = 1e-5f) {
    static const float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    checkMatrix(m, id, margin);
}

TEST_CASE("Matrix default is identity", "[matrix]") {
    Matrix m;
    CHECK(m.values[M00] == 1.0f);
    CHECK(m.values[M11] == 1.0f);
    CHECK(m.values[M22] == 1.0f);
    CHECK(m.values[M33] == 1.0f);
    CHECK(m.values[M01] == 0.0f);
    CHECK(m.values[M10] == 0.0f);
    CHECK(m.values[M30] == 0.0f);
    CHECK((Matrix::identity() == m));
}

TEST_CASE("Matrix element indices are row-major", "[matrix]") {
    CHECK(M00 == 0);
    CHECK(M03 == 3);
    CHECK(M10 == 4);
    CHECK(M23 == 11);
    CHECK(M30 == 12);
    CHECK(M33 == 15);
}

TEST_CASE("Matrix::operator[] reads and writes values", "[matrix]") {
    Matrix m;
    m[M12] = 7.0f;
    CHECK(m.values[M12] == 7.0f);
    CHECK(m[M00] == 1.0f);
}

TEST_CASE("Matrix::setIdentity", "[matrix]") {
    Matrix m;
    m.scale(2.0f, 2.0f, 2.0f, 2.0f);
    m[M31] = 5.0f;
    Matrix& r = m.setIdentity();
    CHECK(&r == &m);
    checkIdentity(m);
}

TEST_CASE("Matrix copy is a value copy", "[matrix]") {
    Matrix src;
    src.scale(3.0f, 5.0f, 1.0f, 1.0f);
    Matrix dst = src;
    for (int i = 0; i < 16; i++) CHECK(dst.values[i] == src.values[i]);
    dst[M00] = 0.0f;
    CHECK(src[M00] == 3.0f);
}

TEST_CASE("Matrix::scale on identity", "[matrix]") {
    Matrix m;
    m.scale(2.0f, 3.0f, 4.0f, 1.0f);
    CHECK(m.values[M00] == Approx(2.0f));
    CHECK(m.values[M11] == Approx(3.0f));
    CHECK(m.values[M22] == Approx(4.0f));
    CHECK(m.values[M33] == Approx(1.0f));
    CHECK(m.values[M01] == 0.0f);

    Matrix d;
    d.scale(2.0f, 3.0f, 4.0f); // w defaults to 1
    CHECK(d == m);
}

TEST_CASE("Matrix::scale multiplies each row", "[matrix]") {
    Matrix m;
    for (int i = 0; i < 16; i++) m[i] = (float)(i + 1);
    m.scale(2.0f, 3.0f, 4.0f, 5.0f);
    const float expected[16] = {2, 4, 6, 8, 15, 18, 21, 24, 36, 40, 44, 48, 65, 70, 75, 80};
    checkMatrix(m, expected);
}

TEST_CASE("Matrix::translate on identity", "[matrix]") {
    Matrix m;
    m.translate(5.0f, 10.0f, 0.0f, 0.0f);
    CHECK(m.values[M30] == Approx(5.0f));
    CHECK(m.values[M31] == Approx(10.0f));
    CHECK(m.values[M32] == Approx(0.0f));
    CHECK(m.values[M33] == Approx(1.0f));
    CHECK(m.values[M00] == 1.0f);
    CHECK(m.values[M11] == 1.0f);
}

TEST_CASE("Matrix::translate with the default w is a pure translation", "[matrix]") {
    // Bug: translate() adds row3 * w to row 3, so the default w = 1 doubles M33.
    Matrix m;
    m.translate(5.0f, 10.0f, 0.0f);
    CHECK(m.values[M30] == Approx(5.0f));
    CHECK(m.values[M31] == Approx(10.0f));
    CHECK(m.values[M33] == Approx(1.0f));
}

TEST_CASE("Matrix::translate after scale uses the scaled axes", "[matrix]") {
    Matrix m;
    m.scale(2.0f, 3.0f, 4.0f, 1.0f).translate(1.0f, 1.0f, 1.0f, 0.0f);
    CHECK(m[M30] == Approx(2.0f));
    CHECK(m[M31] == Approx(3.0f));
    CHECK(m[M32] == Approx(4.0f));
    CHECK(m[M33] == Approx(1.0f));
    CHECK(m[M00] == Approx(2.0f));
}

TEST_CASE("Matrix::translate accumulates", "[matrix]") {
    Matrix m;
    m.translate(1.0f, 2.0f, 3.0f, 0.0f).translate(1.0f, 2.0f, 3.0f, 0.0f);
    CHECK(m[M30] == Approx(2.0f));
    CHECK(m[M31] == Approx(4.0f));
    CHECK(m[M32] == Approx(6.0f));
}

TEST_CASE("Matrix::multiply identity * A = A and A * identity = A", "[matrix]") {
    Matrix identity, a;
    a.scale(2.0f, 3.0f, 1.0f, 1.0f).translate(4.0f, 5.0f, 6.0f, 0.0f);
    Matrix l = Matrix::multiply(identity, a);
    Matrix r = Matrix::multiply(a, identity);
    for (int i = 0; i < 16; i++) {
        CHECK(l.values[i] == Approx(a.values[i]));
        CHECK(r.values[i] == Approx(a.values[i]));
    }
}

TEST_CASE("Matrix::multiply general product", "[matrix]") {
    Matrix a, b;
    for (int i = 0; i < 16; i++) {
        a[i] = (float)(i + 1);       // rows 1..4, 5..8, 9..12, 13..16
        b[i] = (float)(16 - i);      // rows 16..13, 12..9, 8..5, 4..1
    }
    Matrix r = Matrix::multiply(a, b);
    // r[row][col] = sum_k a[row][k] * b[k][col]
    const float expected[16] = {
         80,  70,  60,  50,
        240, 214, 188, 162,
        400, 358, 316, 274,
        560, 502, 444, 386,
    };
    checkMatrix(r, expected);
}

TEST_CASE("Matrix::multiply scale * translate", "[matrix]") {
    Matrix a, b;
    a.scale(2.0f, 1.0f, 1.0f, 1.0f);
    b.translate(3.0f, 0.0f, 0.0f, 0.0f);
    Matrix r = Matrix::multiply(a, b);
    CHECK(r[M00] == Approx(2.0f));
    CHECK(r[M30] == Approx(3.0f));
    Matrix r2 = Matrix::multiply(b, a);
    CHECK(r2[M30] == Approx(6.0f));
}

TEST_CASE("Matrix operator* and mul match multiply", "[matrix]") {
    Matrix a, b;
    a.scale(2.0f, 1.0f, 1.0f, 1.0f);
    b.translate(3.0f, 0.0f, 0.0f, 0.0f);
    b.rotate(0.3f, 0.0f, 0.0f, 1.0f);
    Matrix r1 = Matrix::multiply(a, b);
    Matrix r2 = a * b;
    Matrix r3 = a;
    Matrix& self = r3.mul(b);
    CHECK(&self == &r3);
    for (int i = 0; i < 16; i++) {
        CHECK(r1.values[i] == r2.values[i]);
        CHECK(r1.values[i] == r3.values[i]);
    }
}

TEST_CASE("Matrix operator+ element-wise", "[matrix]") {
    Matrix a;
    Matrix result = a + a;
    CHECK(result.values[M00] == Approx(2.0f));
    CHECK(result.values[M11] == Approx(2.0f));
    CHECK(result.values[M01] == Approx(0.0f));
}

TEST_CASE("Matrix operator- element-wise", "[matrix]") {
    Matrix a;
    Matrix result = a - a;
    for (int i = 0; i < 16; i++) CHECK(result.values[i] == 0.0f);
}

TEST_CASE("Matrix operator* scalar and equality", "[matrix]") {
    Matrix a;
    Matrix scaled = a * 2.0f;
    CHECK(scaled.values[M00] == Approx(2.0f));
    CHECK(scaled.values[M01] == Approx(0.0f));
    CHECK(a == a);
    CHECK(scaled != a);
    CHECK(scaled == a + a);
}

TEST_CASE("Matrix::rotate zero angle leaves identity", "[matrix]") {
    Matrix m;
    m.rotate(0.0f, 0.0f, 0.0f, 1.0f);
    checkIdentity(m);
}

TEST_CASE("Matrix::rotate 90 degrees around Z", "[matrix]") {
    Matrix m;
    m.rotate((float)M_PI / 2.0f, 0.0f, 0.0f, 1.0f);
    CHECK(m.values[M00] == Approx(0.0f).margin(0.001f));
    CHECK(m.values[M01] == Approx(1.0f).epsilon(0.001f));
    CHECK(m.values[M10] == Approx(-1.0f).epsilon(0.001f));
    CHECK(m.values[M11] == Approx(0.0f).margin(0.001f));
    CHECK(m.values[M22] == Approx(1.0f).epsilon(0.001f));
    CHECK(m.values[M33] == 1.0f);
}

TEST_CASE("Matrix::rotate 90 degrees around X", "[matrix]") {
    Matrix m;
    m.rotate((float)M_PI / 2.0f, 1.0f, 0.0f, 0.0f);
    CHECK(m[M00] == Approx(1.0f));
    CHECK(m[M11] == Approx(0.0f).margin(0.001f));
    CHECK(m[M12] == Approx(1.0f));
    CHECK(m[M21] == Approx(-1.0f));
    CHECK(m[M22] == Approx(0.0f).margin(0.001f));
}

TEST_CASE("Matrix::rotate composes (90 + 90 = 180 around Z)", "[matrix]") {
    Matrix m;
    m.rotate((float)M_PI / 2.0f, 0.0f, 0.0f, 1.0f).rotate((float)M_PI / 2.0f, 0.0f, 0.0f, 1.0f);
    CHECK(m[M00] == Approx(-1.0f));
    CHECK(m[M11] == Approx(-1.0f));
    CHECK(m[M01] == Approx(0.0f).margin(0.001f));
    CHECK(m[M10] == Approx(0.0f).margin(0.001f));
    CHECK(m[M22] == Approx(1.0f));
}

TEST_CASE("Matrix::rotate keeps translation row", "[matrix]") {
    Matrix m;
    m.translate(1.0f, 2.0f, 3.0f, 0.0f).rotate(1.0f, 0.0f, 1.0f, 0.0f);
    CHECK(m[M30] == 1.0f);
    CHECK(m[M31] == 2.0f);
    CHECK(m[M32] == 3.0f);
}

TEST_CASE("Matrix::transposed", "[matrix]") {
    Matrix m;
    for (int i = 0; i < 16; i++) m[i] = (float)i;
    Matrix t = m.transposed();
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) CHECK(t[c * 4 + r] == m[r * 4 + c]);
    CHECK(m[1] == 1.0f); // source untouched
    CHECK((t.transposed() == m));
}

TEST_CASE("Matrix::ortho spot-check", "[matrix]") {
    Matrix m = Matrix::ortho(0.0f, 800.0f, 0.0f, 600.0f, -1.0f, 1.0f);
    CHECK(m.values[M00] == Approx(2.0f / 800.0f));
    CHECK(m.values[M11] == Approx(2.0f / 600.0f));
    CHECK(m.values[M22] == Approx(-1.0f));
    CHECK(m.values[M30] == Approx(-1.0f));
    CHECK(m.values[M31] == Approx(-1.0f));
    CHECK(m.values[M32] == Approx(0.0f));
    CHECK(m.values[M33] == Approx(1.0f));
}

TEST_CASE("Matrix::ortho maps near/far to -1/1", "[matrix]") {
    float n = 0.5f, f = 10.0f;
    Matrix m = Matrix::ortho(-2.0f, 2.0f, -1.0f, 1.0f, n, f);
    CHECK(m[M22] == Approx(-2.0f / (f - n)));
    CHECK(m[M32] == Approx(-(f + n) / (f - n)));
    // view-space z = -near -> -1, z = -far -> 1
    CHECK(-n * m[M22] + m[M32] == Approx(-1.0f));
    CHECK(-f * m[M22] + m[M32] == Approx(1.0f));
}

TEST_CASE("Matrix::orthoVk maps near/far to 0/1", "[matrix]") {
    float n = 0.5f, f = 10.0f;
    Matrix m = Matrix::orthoVk(0.0f, 800.0f, 0.0f, 600.0f, n, f);
    CHECK(m[M00] == Approx(2.0f / 800.0f));
    CHECK(m[M11] == Approx(2.0f / 600.0f));
    CHECK(m[M30] == Approx(-1.0f));
    CHECK(m[M31] == Approx(-1.0f));
    CHECK(m[M22] == Approx(-1.0f / (f - n)));
    CHECK(m[M32] == Approx(-n / (f - n)));
    CHECK(-n * m[M22] + m[M32] == Approx(0.0f).margin(1e-6));
    CHECK(-f * m[M22] + m[M32] == Approx(1.0f));
}

TEST_CASE("Matrix::perspective values", "[matrix]") {
    Matrix m = Matrix::perspective(800.0f, 600.0f, 60.0f, 0.1f, 1000.0f);
    float yScale = 1.0f / tanf((float)(30.0 * M_PI / 180.0));
    CHECK(m[M00] == Approx(yScale / (800.0f / 600.0f)));   // 1.299038
    CHECK(m[M11] == Approx(yScale));                       // 1.732051
    CHECK(m[M22] == Approx(-(1000.1f / 999.9f)));
    CHECK(m[M23] == Approx(-1.0f));
    CHECK(m[M32] == Approx(-(2.0f * 0.1f * 1000.0f) / 999.9f));
    CHECK(m[M33] == 0.0f);
    CHECK(m[M01] == 0.0f);
    CHECK(m[M30] == 0.0f);
    CHECK(m[M31] == 0.0f);
}

TEST_CASE("Matrix::lookAt from +Z toward origin", "[matrix]") {
    Matrix view = Matrix::lookAt(Vector3f(0.0f, 0.0f, 5.0f), Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 1.0f, 0.0f));
    // f = (0,0,-1), s = f x up = (1,0,0), u = s x f = (0,1,0)
    const float expected[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, -5, 1,
    };
    checkMatrix(view, expected);
}

TEST_CASE("Matrix::lookAt with offset eye translates by -eye", "[matrix]") {
    Matrix view = Matrix::lookAt(Vector3f(1.0f, 2.0f, 3.0f), Vector3f(1.0f, 2.0f, 0.0f), Vector3f(0.0f, 1.0f, 0.0f));
    CHECK(view[M00] == Approx(1.0f));
    CHECK(view[M11] == Approx(1.0f));
    CHECK(view[M22] == Approx(1.0f));
    CHECK(view[M30] == Approx(-1.0f));
    CHECK(view[M31] == Approx(-2.0f));
    CHECK(view[M32] == Approx(-3.0f));
}

TEST_CASE("Matrix::lookAt from +X toward origin", "[matrix]") {
    Matrix view = Matrix::lookAt(Vector3f(5.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 1.0f, 0.0f));
    // f = (-1,0,0), s = (0,0,-1), u = (0,1,0)
    const float expected[16] = {
         0, 0, 1, 0,
         0, 1, 0, 0,
        -1, 0, 0, 0,
         0, 0, -5, 1,
    };
    checkMatrix(view, expected);
    // the eye maps to the origin (row vector * matrix)
    float x = 5.0f * view[M00] + view[M30];
    float z = 5.0f * view[M02] + view[M32];
    CHECK(x == Approx(0.0f).margin(1e-6));
    CHECK(z == Approx(0.0f).margin(1e-6));
}

TEST_CASE("Matrix::inverse identity", "[matrix]") {
    Matrix src, result;
    REQUIRE(src.inverse(result) == 1);
    checkIdentity(result);
}

TEST_CASE("Matrix::inverse diagonal matrix", "[matrix]") {
    Matrix src, result;
    src.scale(2.0f, 4.0f, 5.0f, 1.0f);
    REQUIRE(src.inverse(result) == 1);
    CHECK(result.values[M00] == Approx(0.5f).epsilon(0.001f));
    CHECK(result.values[M11] == Approx(0.25f).epsilon(0.001f));
    CHECK(result.values[M22] == Approx(0.2f).epsilon(0.001f));
    CHECK(result.values[M33] == Approx(1.0f).epsilon(0.001f));
}

TEST_CASE("Matrix::inverse of a translation negates it", "[matrix]") {
    Matrix src, result;
    src.translate(1.0f, -2.0f, 3.0f, 0.0f);
    REQUIRE(src.inverse(result) == 1);
    const float expected[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -1, 2, -3, 1};
    checkMatrix(result, expected);
}

TEST_CASE("Matrix::inverse of a rotation is its transpose", "[matrix]") {
    Matrix src, result;
    src.rotate(0.7f, 0.0f, 1.0f, 0.0f);
    REQUIRE(src.inverse(result) == 1);
    Matrix t = src.transposed();
    for (int i = 0; i < 16; i++) CHECK(result[i] == Approx(t[i]).margin(1e-5));
}

TEST_CASE("Matrix::inverse of a general matrix", "[matrix]") {
    Matrix src, inv;
    src.scale(2.0f, 3.0f, 0.5f, 1.0f).rotate(0.4f, 0.0f, 0.0f, 1.0f).translate(4.0f, -1.0f, 2.0f, 0.0f);
    src[M13] = 0.1f; // not affine either (det ~3.3, well conditioned)
    REQUIRE(src.inverse(inv) == 1);
    checkIdentity(src * inv, 1e-4f);
    checkIdentity(inv * src, 1e-4f);
}

TEST_CASE("Matrix::inverse of a lookAt view", "[matrix]") {
    Matrix view = Matrix::lookAt(Vector3f(3.0f, 4.0f, 5.0f), Vector3f(0.0f, 1.0f, 0.0f), Vector3f(0.0f, 1.0f, 0.0f));
    Matrix inv;
    REQUIRE(view.inverse(inv) == 1);
    // the camera-to-world matrix puts the eye back in row 3
    CHECK(inv[M30] == Approx(3.0f));
    CHECK(inv[M31] == Approx(4.0f));
    CHECK(inv[M32] == Approx(5.0f));
    checkIdentity(view * inv, 1e-4f);
}

TEST_CASE("Matrix::inverse singular returns 0 and leaves result untouched", "[matrix]") {
    Matrix src, result;
    for (int i = 0; i < 16; i++) src.values[i] = 0.0f;
    result[M01] = 42.0f;
    CHECK(src.inverse(result) == 0);
    CHECK(result[M01] == 42.0f);
    CHECK(result[M00] == 1.0f);

    Matrix rankDeficient;
    for (int i = 0; i < 4; i++) rankDeficient[M10 + i] = rankDeficient[M00 + i] = (float)(i + 1);
    CHECK(rankDeficient.inverse(result) == 0);
}
