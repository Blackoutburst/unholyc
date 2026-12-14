#include <catch2/catch_all.hpp>
#include <uhcio.hh>
#include <uhcstd.hh>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <string>

static std::string testDir() {
    std::string p = __FILE__;
    auto slash = p.rfind('/');
    return (slash != std::string::npos) ? p.substr(0, slash) : ".";
}

static String dataPath() { return String((testDir() + "/test_data.txt").c_str()); }

static String tmpPath(const char* name) {
    return String::format("/tmp/uhc_test_%d_%s", (int)getpid(), name);
}

TEST_CASE("File on a non-existent path is not open", "[file]") {
    File f(String("/tmp/uhc_test_nonexistent_xyzzy_12345.txt"));
    CHECK(f.isOpen() == 0);
    CHECK(f.size() == -1);
    CHECK(f.read().isEmpty());
    unsigned long long n = 123;
    CHECK(f.readBytes(&n) == nullptr);
    CHECK(n == 0);
    CHECK(f.write(String("x")) == 0);
}

TEST_CASE("File opening an existing file", "[file]") {
    File f(dataPath());
    REQUIRE(f.isOpen());
    CHECK(f.size() > 0);
    f.close();
    CHECK(f.isOpen() == 0);
    f.close(); // closing twice is harmless
}

TEST_CASE("File::read returns full content", "[file]") {
    File f(dataPath());
    REQUIRE(f.isOpen());
    String content = f.read();
    CHECK(!content.isEmpty());
    CHECK(content.contains("Hello, UnholyC!"));
    CHECK(content.contains("Line 2"));
}

TEST_CASE("File::read content length matches size", "[file]") {
    File f(dataPath());
    REQUIRE(f.isOpen());
    long long expected = f.size();
    String content = f.read();
    CHECK((long long)content.length == expected);
    // read() always starts from the beginning
    String again = f.read();
    CHECK(again == content);
}

TEST_CASE("File::readBytes returns the raw bytes", "[file]") {
    File f(dataPath());
    REQUIRE(f.isOpen());
    unsigned long long n = 0;
    unsigned char* bytes = f.readBytes(&n);
    REQUIRE(bytes != nullptr);
    CHECK((long long)n == f.size());
    CHECK(memcmp(bytes, "Hello, UnholyC!", 15) == 0);
    free(bytes);
}

TEST_CASE("File write then read back", "[file]") {
    String path = tmpPath("write.txt");
    {
        File out(path, "wb");
        REQUIRE(out.isOpen());
        CHECK(out.write(String("abc")));
        CHECK(out.writeBytes("\x01\x02", 2));
        out.flush();
        CHECK(out.size() == 5);
    }
    {
        File in(path);
        unsigned long long n = 0;
        unsigned char* bytes = in.readBytes(&n);
        REQUIRE(bytes != nullptr);
        REQUIRE(n == 5);
        CHECK(memcmp(bytes, "abc\x01\x02", 5) == 0);
        free(bytes);
    }
    CHECK(File::remove(path));
}

TEST_CASE("File append mode", "[file]") {
    String path = tmpPath("append.txt");
    REQUIRE(File::writeText(path, String("one")));
    {
        File f(path, "ab");
        REQUIRE(f.isOpen());
        f.write(String("two"));
    }
    CHECK((File::readText(path) == String("onetwo")));
    File::remove(path);
}

TEST_CASE("File empty file", "[file]") {
    String path = tmpPath("empty.txt");
    REQUIRE(File::writeText(path, String("")));
    File f(path);
    REQUIRE(f.isOpen());
    CHECK(f.size() == 0);
    CHECK(f.read().isEmpty());
    unsigned long long n = 99;
    unsigned char* bytes = f.readBytes(&n);
    CHECK(bytes != nullptr);
    CHECK(n == 0);
    free(bytes);
    f.close();
    File::remove(path);
}

TEST_CASE("File::writeText / readText / exists / remove", "[file]") {
    String path = tmpPath("text.txt");
    File::remove(path);
    CHECK(File::exists(path) == 0);
    CHECK(File::writeText(path, String("hello\nworld")));
    CHECK(File::exists(path));
    CHECK((File::readText(path) == String("hello\nworld")));
    CHECK(File::writeText(path, String("over"))); // overwrites
    CHECK((File::readText(path) == String("over")));
    CHECK(File::remove(path));
    CHECK(File::exists(path) == 0);
    CHECK(File::remove(path) == 0);
    CHECK(File::readText(path).isEmpty());
}

TEST_CASE("File is movable", "[file]") {
    File a(dataPath());
    REQUIRE(a.isOpen());
    File b = (File&&)a;
    CHECK(b.isOpen());
    CHECK(a.isOpen() == 0);
    CHECK(b.read().contains("UnholyC"));
}
