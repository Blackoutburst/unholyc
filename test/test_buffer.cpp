#include <catch2/catch_all.hpp>
#include <uhcstd.hh>

using Catch::Approx;

static Buffer makeBuffer(unsigned char order) {
    Buffer buf(256);
    buf.setOrder(order);
    return buf;
}

// ──────────────────────────────────────────────────────────────────────────────
// Construction
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Buffer(size) is zeroed, cursor 0, little-endian", "[buffer]") {
    Buffer buf(16);
    CHECK(buf.size == 16);
    CHECK(buf.cursor == 0);
    CHECK(buf.order == UHC_LITTLE_ENDIAN);
    CHECK(buf.remaining() == 16);
    for (int i = 0; i < 16; i++) CHECK(buf.data[i] == 0);
}

TEST_CASE("Buffer(bytes, n) copies the bytes", "[buffer]") {
    unsigned char src[4] = {1, 2, 3, 4};
    Buffer buf(src, 4);
    src[0] = 99;
    CHECK(buf.size == 4);
    CHECK(buf.data != src);
    CHECK(buf.getU8() == 1);
    CHECK(buf.getU8() == 2);
}

TEST_CASE("Buffer copy constructor is a deep copy keeping cursor and order", "[buffer]") {
    Buffer a(8);
    a.setOrder(UHC_BIG_ENDIAN);
    a.putU16(0x1234);
    Buffer b(a);
    CHECK(b.data != a.data);
    CHECK(b.cursor == 2);
    CHECK(b.order == UHC_BIG_ENDIAN);
    b.data[0] = 0xFF;
    CHECK(a.data[0] == 0x12);
}

TEST_CASE("Buffer::wrap views caller memory without copying", "[buffer]") {
    unsigned char mem[8] = {0};
    {
        Buffer view = Buffer::wrap(mem, sizeof(mem));
        CHECK(view.data == mem);
        CHECK(view.size == 8);
        view.putU32(0xAABBCCDD);
    } // must not free mem
    CHECK(mem[0] == 0xDD);
    CHECK(mem[3] == 0xAA);
}

TEST_CASE("Buffer copy of a wrapped buffer owns its own bytes", "[buffer]") {
    unsigned char mem[4] = {7, 8, 9, 10};
    Buffer view = Buffer::wrap(mem, 4);
    Buffer copy(view);
    CHECK(copy.data != mem);
    copy.data[0] = 0;
    CHECK(mem[0] == 7);
}

// ──────────────────────────────────────────────────────────────────────────────
// Byte layout
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Buffer big-endian writes most significant byte first", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putU32(0x01020304);
    CHECK(buf.data[0] == 0x01);
    CHECK(buf.data[1] == 0x02);
    CHECK(buf.data[2] == 0x03);
    CHECK(buf.data[3] == 0x04);
}

TEST_CASE("Buffer little-endian writes least significant byte first", "[buffer][le]") {
    auto buf = makeBuffer(UHC_LITTLE_ENDIAN);
    buf.putU32(0x01020304);
    CHECK(buf.data[0] == 0x04);
    CHECK(buf.data[1] == 0x03);
    CHECK(buf.data[2] == 0x02);
    CHECK(buf.data[3] == 0x01);
}

TEST_CASE("Buffer reading with the other byte order swaps bytes", "[buffer]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putU16(0x1234);
    buf.reset();
    buf.setOrder(UHC_LITTLE_ENDIAN);
    CHECK(buf.getU16() == 0x3412);
}

// ──────────────────────────────────────────────────────────────────────────────
// Big-endian round-trips
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Buffer big-endian U8 round-trip", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putU8(0xAB);
    buf.reset();
    CHECK(buf.getU8() == 0xAB);
}

TEST_CASE("Buffer big-endian I8 round-trip", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putI8(-42);
    buf.reset();
    CHECK((int)buf.getI8() == -42);
}

TEST_CASE("Buffer big-endian I16 round-trip", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putI16(-1000);
    buf.reset();
    CHECK(buf.getI16() == -1000);
}

TEST_CASE("Buffer big-endian U16 round-trip", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putU16(0xBEEF);
    buf.reset();
    CHECK(buf.getU16() == 0xBEEF);
}

TEST_CASE("Buffer big-endian I32 round-trip", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putI32(-123456789);
    buf.reset();
    CHECK(buf.getI32() == -123456789);
}

TEST_CASE("Buffer big-endian U32 round-trip", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putU32(0xDEADBEEF);
    buf.reset();
    CHECK(buf.getU32() == 0xDEADBEEFu);
}

TEST_CASE("Buffer big-endian I64 round-trip", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putI64(-9000000000000LL);
    buf.reset();
    CHECK(buf.getI64() == -9000000000000LL);
}

TEST_CASE("Buffer big-endian U64 round-trip", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putU64(0xCAFEBABEDEAD0123ULL);
    buf.reset();
    CHECK(buf.getU64() == 0xCAFEBABEDEAD0123ULL);
}

TEST_CASE("Buffer big-endian F32 round-trip", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putF32(3.14f);
    buf.reset();
    CHECK(buf.getF32() == 3.14f);
}

TEST_CASE("Buffer big-endian F64 round-trip", "[buffer][be]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putF64(2.718281828);
    buf.reset();
    CHECK(buf.getF64() == 2.718281828);
}

// ──────────────────────────────────────────────────────────────────────────────
// Little-endian round-trips
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Buffer little-endian U32 round-trip", "[buffer][le]") {
    auto buf = makeBuffer(UHC_LITTLE_ENDIAN);
    buf.putU32(0xDEADBEEF);
    buf.reset();
    CHECK(buf.getU32() == 0xDEADBEEFu);
}

TEST_CASE("Buffer little-endian I16 round-trip", "[buffer][le]") {
    auto buf = makeBuffer(UHC_LITTLE_ENDIAN);
    buf.putI16(-2);
    buf.reset();
    CHECK(buf.getI16() == -2);
}

TEST_CASE("Buffer little-endian I64 round-trip", "[buffer][le]") {
    auto buf = makeBuffer(UHC_LITTLE_ENDIAN);
    buf.putI64(-9000000000000LL);
    buf.reset();
    CHECK(buf.getI64() == -9000000000000LL);
}

TEST_CASE("Buffer little-endian F32 round-trip", "[buffer][le]") {
    auto buf = makeBuffer(UHC_LITTLE_ENDIAN);
    buf.putF32(-1.5f);
    buf.reset();
    CHECK(buf.getF32() == -1.5f);
}

TEST_CASE("Buffer little-endian F64 round-trip", "[buffer][le]") {
    auto buf = makeBuffer(UHC_LITTLE_ENDIAN);
    buf.putF64(-123.456);
    buf.reset();
    CHECK(buf.getF64() == -123.456);
}

// ──────────────────────────────────────────────────────────────────────────────
// Cursor management
// ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Buffer cursor advances on writes", "[buffer]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putU8(0x01);
    CHECK(buf.cursor == 1);
    buf.putI16(100);
    CHECK(buf.cursor == 3);
    buf.putU32(0);
    CHECK(buf.cursor == 7);
    buf.putF64(0.0);
    CHECK(buf.cursor == 15);
    CHECK(buf.remaining() == 256 - 15);
}

TEST_CASE("Buffer::reset rewinds cursor", "[buffer]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putU32(42);
    REQUIRE(buf.cursor == 4);
    buf.reset();
    CHECK(buf.cursor == 0);
}

TEST_CASE("Buffer::seek moves the cursor", "[buffer]") {
    Buffer buf(8);
    buf.putU8(1);
    buf.putU8(2);
    buf.putU8(3);
    buf.seek(1);
    CHECK(buf.cursor == 1);
    CHECK(buf.getU8() == 2);
    buf.seek(8);
    CHECK(buf.remaining() == 0);
}

TEST_CASE("Buffer sequential multi-type write/read", "[buffer]") {
    auto buf = makeBuffer(UHC_BIG_ENDIAN);
    buf.putU8(0xAB);
    buf.putI16(-1000);
    buf.putU32(123456789u);
    buf.putF32(3.14f);

    buf.reset();
    CHECK(buf.getU8()  == 0xAB);
    CHECK(buf.getI16() == -1000);
    CHECK(buf.getU32() == 123456789u);
    CHECK(buf.getF32() == Approx(3.14f).epsilon(0.0001f));
}
