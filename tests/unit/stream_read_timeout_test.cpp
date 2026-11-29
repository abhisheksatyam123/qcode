// The socket read timeout for a stream must stay below the consumer's idle
// limit, so a dead connection is retried while the consumer still waits.
#include <gtest/gtest.h>

#include <chrono>

#include <qcode/providers/stream_timeout.h>

#include <httplib.h>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <atomic>
#include <functional>
#include <thread>

namespace {

using std::chrono::seconds;
using qcode::providers::stream_read_timeout_for_idle_limit;

TEST(StreamReadTimeoutTest, CapsAtReadCapWhenIdleLimitIsLarge) {
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(150)), seconds(120));
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(300)), seconds(120));
}

TEST(StreamReadTimeoutTest, LeavesMarginBelowDefaultIdleLimit) {
  // Default per-event idle limit is 120 s: the read timeout must be below it.
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(120)), seconds(105));
  EXPECT_LT(stream_read_timeout_for_idle_limit(seconds(120)), seconds(120));
}

TEST(StreamReadTimeoutTest, FloorAtThirtySeconds) {
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(45)), seconds(30));
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(30)), seconds(30));
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(1)), seconds(30));
}

TEST(StreamReadTimeoutTest, ExplicitCapIsRespected) {
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(200), seconds(60)),
            seconds(60));
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(80), seconds(60)),
            seconds(60));
  EXPECT_EQ(stream_read_timeout_for_idle_limit(seconds(70), seconds(60)),
            seconds(55));
}

// ---- Socket read-timeout regression tests (I4) ----

// Runs the wrapped action when it goes out of scope, so a failing ASSERT still
// tears down the server thread and sockets.
class Defer {
 public:
  explicit Defer(std::function<void()> fn) : fn_(std::move(fn)) {}
  ~Defer() { if (fn_) fn_(); }
  Defer(const Defer&) = delete;
  Defer& operator=(const Defer&) = delete;

 private:
  std::function<void()> fn_;
};

double elapsed_ms(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now() - start)
      .count();
}

// Self-signed P-256 certificate generated in memory (no files, no network).
bool make_self_signed(EVP_PKEY** key_out, X509** cert_out) {
  EVP_PKEY* key = EVP_EC_gen("P-256");
  if (!key) return false;
  X509* x = X509_new();
  if (!x) {
    EVP_PKEY_free(key);
    return false;
  }
  ASN1_INTEGER_set(X509_get_serialNumber(x), 1);
  X509_gmtime_adj(X509_getm_notBefore(x), -60);
  X509_gmtime_adj(X509_getm_notAfter(x), 3600);
  X509_set_pubkey(x, key);
  X509_NAME* name = X509_get_subject_name(x);
  X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                             reinterpret_cast<const unsigned char*>("localhost"),
                             -1, -1, 0);
  X509_set_issuer_name(x, name);
  if (!X509_sign(x, key, EVP_sha256())) {
    X509_free(x);
    EVP_PKEY_free(key);
    return false;
  }
  *key_out = key;
  *cert_out = x;
  return true;
}

// TLS 1.3 only, so the server emits post-handshake NewSessionTicket records.
SSL_CTX* make_tls13_server_ctx(EVP_PKEY* key, X509* cert) {
  SSL_CTX* ctx = SSL_CTX_new(TLS_server_method());
  if (!ctx) return nullptr;
  SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION);
  if (SSL_CTX_use_certificate(ctx, cert) != 1 ||
      SSL_CTX_use_PrivateKey(ctx, key) != 1) {
    SSL_CTX_free(ctx);
    return nullptr;
  }
  return ctx;
}

SSL_CTX* make_tls13_client_ctx() {
  SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
  if (!ctx) return nullptr;
  SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION);
  SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);  // self-signed test cert
  return ctx;
}

// Listening socket on 127.0.0.1 with an ephemeral port. Returns -1 on failure.
int listen_loopback(int* port_out) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  socklen_t len = sizeof(addr);
  if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
      listen(fd, 4) != 0 ||
      getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
    close(fd);
    return -1;
  }
  *port_out = ntohs(addr.sin_port);
  return fd;
}

int connect_loopback(int port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(static_cast<uint16_t>(port));
  if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    close(fd);
    return -1;
  }
  return fd;
}

// Bug A: SSLSocketStream::read used to restart a full read timeout on every
// SSL_ERROR_WANT_READ retry. A NewSessionTicket makes wait_readable() return
// early; SSL_read consumes it, blocks in recv() for SO_RCVTIMEO and reports
// WANT_READ. The read must now finish within one read timeout.
TEST(SSLSocketStreamReadTest, SessionTicketStallTimesOutInOneReadTimeout) {
  EVP_PKEY* key = nullptr;
  X509* cert = nullptr;
  ASSERT_TRUE(make_self_signed(&key, &cert));
  Defer free_cert([&] {
    X509_free(cert);
    EVP_PKEY_free(key);
  });

  SSL_CTX* server_ctx = make_tls13_server_ctx(key, cert);
  ASSERT_NE(server_ctx, nullptr);
  Defer free_server_ctx([&] { SSL_CTX_free(server_ctx); });
  SSL_CTX* client_ctx = make_tls13_client_ctx();
  ASSERT_NE(client_ctx, nullptr);
  Defer free_client_ctx([&] { SSL_CTX_free(client_ctx); });

  int port = 0;
  int listen_fd = listen_loopback(&port);
  ASSERT_GE(listen_fd, 0);
  Defer close_listen([&] { close(listen_fd); });

  // Server: complete the handshake (which queues NewSessionTicket), then stall.
  std::atomic<bool> release{false};
  std::thread server([&] {
    // Poll so the thread can exit even if the client never connects.
    int conn = -1;
    while (!release && conn < 0) {
      if (httplib::detail::select_read(listen_fd, 0, 10000) > 0) {
        conn = accept(listen_fd, nullptr, nullptr);
      }
    }
    if (conn < 0) return;
    SSL* ssl = SSL_new(server_ctx);
    SSL_set_fd(ssl, conn);
    SSL_accept(ssl);
    while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    SSL_free(ssl);
    close(conn);
  });
  Defer join_server([&] {
    release = true;
    server.join();
  });

  int fd = connect_loopback(port);
  ASSERT_GE(fd, 0);
  Defer close_fd([&] { close(fd); });
  // Same blocking-socket setup as create_and_connect_socket: SO_RCVTIMEO = read timeout.
  const time_t read_sec = 0;
  const time_t read_usec = 500000;
  ASSERT_TRUE(httplib::detail::set_socket_opt_time(
      fd, SOL_SOCKET, SO_RCVTIMEO, read_sec, read_usec));

  SSL* client_ssl = SSL_new(client_ctx);
  ASSERT_NE(client_ssl, nullptr);
  Defer free_ssl([&] { SSL_free(client_ssl); });
  SSL_set_fd(client_ssl, fd);
  ASSERT_EQ(SSL_connect(client_ssl), 1);

  // Precondition: the NewSessionTicket is on the socket, not yet consumed.
  ASSERT_GT(httplib::detail::select_read(fd, 2, 0), 0);
  char peek = 0;
  ASSERT_GT(recv(fd, &peek, 1, MSG_PEEK | MSG_DONTWAIT), 0);

  httplib::detail::SSLSocketStream stream(fd, client_ssl, read_sec, read_usec,
                                          1, 0);
  char buf[64];
  const auto start = std::chrono::steady_clock::now();
  const ssize_t n = stream.read(buf, sizeof(buf));
  const double elapsed = elapsed_ms(start);

  EXPECT_EQ(n, -1);
  EXPECT_GE(elapsed, 450.0);
  // The bug waited ~2x the read timeout (~1000 ms here).
  EXPECT_LT(elapsed, 900.0);
}

// Bug B: ClientImpl::set_read_timeout must update SO_RCVTIMEO on a pooled
// keep-alive socket, not only the stored timeout used for new sockets.
TEST(ClientReadTimeoutTest, LoweredTimeoutAppliesToPooledKeepAliveSocket) {
  httplib::Server svr;
  std::atomic<bool> release{false};
  svr.Get("/fast", [](const httplib::Request&, httplib::Response& res) {
    res.set_content("ok", "text/plain");
  });
  svr.Get("/stall", [&](const httplib::Request&, httplib::Response& res) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!release && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    res.set_content("late", "text/plain");
  });

  const int port = svr.bind_to_any_port("127.0.0.1");
  ASSERT_GT(port, 0);
  std::thread server_thread([&] { svr.listen_after_bind(); });
  Defer stop_server([&] {
    release = true;
    svr.stop();
    server_thread.join();
  });

  httplib::Client cli("127.0.0.1", port);
  cli.set_keep_alive(true);
  cli.set_connection_timeout(2, 0);
  cli.set_read_timeout(5, 0);

  auto first = cli.Get("/fast");
  ASSERT_TRUE(static_cast<bool>(first));
  EXPECT_EQ(first->status, 200);
  ASSERT_TRUE(cli.is_socket_open());  // the keep-alive socket is pooled

  cli.set_read_timeout(0, 300000);

  timeval tv{};
  socklen_t len = sizeof(tv);
  ASSERT_EQ(getsockopt(static_cast<int>(cli.socket()), SOL_SOCKET,
                       SO_RCVTIMEO, &tv, &len),
            0);
  EXPECT_EQ(tv.tv_sec, 0);
  EXPECT_EQ(tv.tv_usec, 300000);

  const auto start = std::chrono::steady_clock::now();
  auto second = cli.Get("/stall");
  const double elapsed = elapsed_ms(start);

  EXPECT_FALSE(static_cast<bool>(second));
  // Times out at ~300 ms, not the 5 s the socket was created with.
  EXPECT_LT(elapsed, 1500.0);
}

}  // namespace
