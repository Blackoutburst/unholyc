#include <catch2/catch_all.hpp>
#include <uhcnet.hh>
#include <uhcstd.hh>
#include <atomic>
#include <string.h>

// Distinct ports per test to avoid TIME_WAIT conflicts on rapid re-runs.
static const unsigned short PORT_ECHO    = 54320;
static const unsigned short PORT_MULTI   = 54321;
static const unsigned short PORT_NOLIST  = 54329;  // nothing will listen here
static const unsigned short PORT_NOCONN  = 54322;  // bind + destroy only, no connections
static const unsigned short PORT_ACCEPT  = 54323;

static std::atomic<int> g_echo_count{0};
static char             g_echo_payload[8] = {0};

// listen() runs the handler on its own thread; the client is closed and freed after it returns
static void echo_handler(TcpClient* client) {
    char buf[8] = {0};
    if (client->readAll(buf, 4)) {
        client->write(buf, 4);
        memcpy(g_echo_payload, buf, 4);
    }
    g_echo_count++;
}

static void* listen_fn(void* arg) {
    ((TcpServer*)arg)->listen(echo_handler);
    return nullptr;
}

// stop() only takes effect after the current accept, so wake it with a throwaway connection
static void stopServer(TcpServer& srv, unsigned short port) {
    srv.stop();
    TcpClient wake(String("127.0.0.1"), port);
}

TEST_CASE("TcpServer bind / close no crash", "[network]") {
    TcpServer srv(PORT_NOCONN, 1);
    REQUIRE(srv.isOpen());
    CHECK(srv.sockfd >= 0);
    CHECK(srv.slots == 1);
    srv.close();
    CHECK(srv.isOpen() == 0);
    srv.close();
}

TEST_CASE("TcpClient connect to closed port fails", "[network]") {
    TcpClient c(String("127.0.0.1"), PORT_NOLIST);
    CHECK(c.isConnected() == 0);
    char b[4];
    CHECK(c.write(b, 4) == 0);
    CHECK(c.read(b, 4) == -1);
}

TEST_CASE("TcpClient with an invalid address fails", "[network]") {
    TcpClient c(String("not-an-ip"), PORT_NOLIST);
    CHECK(c.isConnected() == 0);
}

TEST_CASE("TcpServer::accept single-threaded exchange", "[network]") {
    TcpServer srv(PORT_ACCEPT, 4);
    REQUIRE(srv.isOpen());

    // connect completes through the backlog before accept is called
    TcpClient client(String("127.0.0.1"), PORT_ACCEPT);
    REQUIRE(client.isConnected());
    TcpClient peer = srv.accept();
    REQUIRE(peer.isConnected());

    CHECK(client.write(String("hello")));
    char buf[6] = {0};
    REQUIRE(peer.readAll(buf, 5));
    CHECK(strcmp(buf, "hello") == 0);

    CHECK(peer.write("ok", 2));
    char r[3] = {0};
    long long n = client.read(r, 2);
    REQUIRE(n > 0);
    if (n == 1) client.readAll(r + 1, 1);
    CHECK(strcmp(r, "ok") == 0);

    peer.close();
    CHECK(peer.isConnected() == 0);
    char x;
    CHECK(client.read(&x, 1) == 0); // peer closed
}

TEST_CASE("TcpClient is movable", "[network]") {
    TcpServer srv(PORT_ACCEPT + 10, 2);
    REQUIRE(srv.isOpen());
    TcpClient a(String("127.0.0.1"), PORT_ACCEPT + 10);
    REQUIRE(a.isConnected());
    TcpClient b = (TcpClient&&)a;
    CHECK(a.isConnected() == 0);
    CHECK(b.isConnected());
    TcpClient peer = srv.accept();
    CHECK(b.write(String("m")));
    char c = 0;
    CHECK(peer.readAll(&c, 1));
    CHECK(c == 'm');
}

TEST_CASE("TCP loopback echo single message", "[network]") {
    g_echo_count = 0;
    memset(g_echo_payload, 0, sizeof(g_echo_payload));

    TcpServer srv(PORT_ECHO, 4);
    REQUIRE(srv.isOpen());
    Thread srvThread(listen_fn, &srv);
    Time::sleep(50);  // let server reach accept()

    {
        TcpClient client(String("127.0.0.1"), PORT_ECHO);
        REQUIRE(client.isConnected());
        CHECK(client.write("PING", 4) != 0);

        char resp[5] = {0};
        REQUIRE(client.readAll(resp, 4) != 0);
        CHECK(strcmp(resp, "PING") == 0);
    }
    Time::sleep(100);  // let echo_handler finish

    CHECK(g_echo_count.load() == 1);
    CHECK(memcmp(g_echo_payload, "PING", 4) == 0);

    stopServer(srv, PORT_ECHO);
    srvThread.join();
}

TEST_CASE("TCP loopback echo multiple sequential clients", "[network]") {
    g_echo_count = 0;
    TcpServer srv(PORT_MULTI, 4);
    REQUIRE(srv.isOpen());
    Thread t(listen_fn, &srv);
    Time::sleep(50);

    for (int i = 0; i < 3; i++) {
        TcpClient c(String("127.0.0.1"), PORT_MULTI);
        REQUIRE(c.isConnected());
        c.write(String("DATA"));
        char r[5] = {0};
        REQUIRE(c.readAll(r, 4) != 0);
        CHECK(strcmp(r, "DATA") == 0);
        c.close();
        Time::sleep(20);
    }

    Time::sleep(100);
    CHECK(g_echo_count.load() == 3);

    stopServer(srv, PORT_MULTI);
    t.join();
}
