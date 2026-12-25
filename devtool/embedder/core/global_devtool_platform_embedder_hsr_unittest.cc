// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/embedder/core/global_devtool_platform_embedder_hsr.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <future>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <direct.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace devtool {
namespace testing {
namespace {

class ScopedTempDir {
 public:
  ScopedTempDir() {
#if defined(_WIN32)
    char base[MAX_PATH] = {0};
    DWORD len = GetTempPathA(MAX_PATH, base);
    std::string prefix =
        (len > 0 ? std::string(base, len) : std::string(".")) +
        "\\lynx_hsr_source_test_" +
        std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count());
    _mkdir(prefix.c_str());
    dir_ = std::move(prefix);
#else
    std::string tmpl = "/tmp/lynx_hsr_source_test_XXXXXX";
    char* created = ::mkdtemp(tmpl.data());
    if (created) {
      dir_ = created;
    }
#endif
  }

  ~ScopedTempDir() {
    for (const auto& file : files_) {
      std::remove(file.c_str());
    }
    if (!dir_.empty()) {
#if defined(_WIN32)
      _rmdir(dir_.c_str());
#else
      ::rmdir(dir_.c_str());
#endif
    }
  }

  std::string WriteFile(const std::string& leaf, const std::string& content) {
    std::string full = dir_ + "/" + leaf;
    std::ofstream out(full, std::ios::binary);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    files_.push_back(full);
    return full;
  }

  std::string FileUrl(const std::string& encoded_leaf) const {
    std::string normalized = dir_;
    for (char& ch : normalized) {
      if (ch == '\\') ch = '/';
    }
    if (!normalized.empty() && normalized.front() != '/') {
      normalized.insert(normalized.begin(), '/');
    }
    return "file://" + normalized + "/" + encoded_leaf;
  }

 private:
  std::string dir_;
  std::vector<std::string> files_;
};

#if !defined(_WIN32)
class LoopbackHttpTestServer {
 public:
  LoopbackHttpTestServer() {
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) return;
    int opt = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) !=
            0 ||
        ::listen(listen_fd_, 8) != 0) {
      ::close(listen_fd_);
      listen_fd_ = -1;
      return;
    }
    socklen_t len = sizeof(addr);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len) !=
        0) {
      ::close(listen_fd_);
      listen_fd_ = -1;
      return;
    }
    port_ = ntohs(addr.sin_port);
    worker_ = std::thread([this] { Serve(); });
  }

  ~LoopbackHttpTestServer() { Stop(); }

  int port() const { return port_; }

  void Stop() {
    if (stopped_.exchange(true)) return;
    if (listen_fd_ >= 0) {
      ::shutdown(listen_fd_, SHUT_RDWR);
      ::close(listen_fd_);
      listen_fd_ = -1;
    }
    if (worker_.joinable()) worker_.join();
  }

 private:
  void Serve() {
    while (!stopped_.load()) {
      sockaddr_in client_addr{};
      socklen_t client_len = sizeof(client_addr);
      int conn = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&client_addr),
                          &client_len);
      if (conn < 0) break;
      std::string req;
      char buf[1024];
      while (req.find("\r\n\r\n") == std::string::npos) {
        ssize_t n = ::recv(conn, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
      }
      std::string response;
      if (req.find("GET /ok.js?q=1 ") == 0) {
        const std::string body = "globalThis.httpLoaded = true;";
        response =
            "HTTP/1.1 200 OK\r\nContent-Type: application/javascript\r\n"
            "Content-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" +
            body;
      } else if (req.find("GET /large.js ") == 0) {
        const std::string body(512, 'z');
        response =
            "HTTP/1.1 200 OK\r\nContent-Type: application/javascript\r\n"
            "Content-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" +
            body;
      } else {
        response =
            "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n"
            "Connection: close\r\n\r\n";
      }
      size_t sent = 0;
      while (sent < response.size()) {
        ssize_t n =
            ::send(conn, response.data() + sent, response.size() - sent, 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
      }
      ::close(conn);
    }
  }

  int listen_fd_ = -1;
  int port_ = -1;
  std::atomic<bool> stopped_{false};
  std::thread worker_;
};
#endif

TEST(EmbedderHSRSourceTest, ReadsPercentEncodedAndEmptyLocalFileUrls) {
  ScopedTempDir temp;
  const std::string payload = "globalThis.greeting = 'hello';\n";
  temp.WriteFile("a b.js", payload);
  temp.WriteFile("empty.js", "");

  std::string source;
  std::string error;
  ASSERT_TRUE(LoadEmbedderHSRScriptSourceSync(temp.FileUrl("a%20b.js"), 1024,
                                              source, error))
      << error;
  EXPECT_EQ(source, payload);
  EXPECT_TRUE(error.empty());

  std::string localhost_url =
      "file://localhost" +
      temp.FileUrl("empty.js").substr(std::string("file://").size());
  ASSERT_TRUE(
      LoadEmbedderHSRScriptSourceSync(localhost_url, 1024, source, error))
      << error;
  EXPECT_TRUE(source.empty());
  EXPECT_TRUE(error.empty());
}

TEST(EmbedderHSRSourceTest, RejectsInvalidAndOversizedFileUrls) {
  ScopedTempDir temp;
  temp.WriteFile("big.js", std::string(128, 'x'));

  std::string source;
  std::string error;
  EXPECT_FALSE(LoadEmbedderHSRScriptSourceSync(temp.FileUrl("big.js"), 64,
                                               source, error));
  EXPECT_EQ(error, "INVALID_SCRIPT_SOURCE");

  EXPECT_FALSE(LoadEmbedderHSRScriptSourceSync(temp.FileUrl("bad%00.js"), 1024,
                                               source, error));
  EXPECT_FALSE(error.empty());

  EXPECT_FALSE(LoadEmbedderHSRScriptSourceSync("file://remote.host/tmp/a.js",
                                               1024, source, error));
  EXPECT_FALSE(error.empty());

  EXPECT_FALSE(
      LoadEmbedderHSRScriptSourceSync(temp.FileUrl(""), 1024, source, error));
  EXPECT_FALSE(error.empty());

  EXPECT_FALSE(LoadEmbedderHSRScriptSourceSync("custom://script.js", 1024,
                                               source, error));
  EXPECT_FALSE(error.empty());
}

#if !defined(_WIN32)
TEST(EmbedderHSRSourceTest, FetchesLoopbackHttpAndCapsResponseSize) {
  LoopbackHttpTestServer server;
  if (server.port() <= 0) {
    GTEST_SKIP() << "Loopback socket bind is unavailable in this sandbox";
  }

  const std::string base = "http://127.0.0.1:" + std::to_string(server.port());
  auto promise =
      std::make_shared<std::promise<std::pair<std::string, std::string>>>();
  auto future = promise->get_future();
  FetchEmbedderHSRScriptSource(
      base + "/ok.js?q=1", 1024, [promise](std::string src, std::string err) {
        promise->set_value({std::move(src), std::move(err)});
      });
  ASSERT_EQ(future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  auto [async_src, async_err] = future.get();
  EXPECT_TRUE(async_err.empty()) << async_err;
  EXPECT_EQ(async_src, "globalThis.httpLoaded = true;");

  std::string source;
  std::string error;
  EXPECT_FALSE(LoadEmbedderHSRScriptSourceSync(base + "/missing.js", 1024,
                                               source, error));
  EXPECT_NE(error.find("404"), std::string::npos);

  EXPECT_FALSE(
      LoadEmbedderHSRScriptSourceSync(base + "/large.js", 128, source, error));
  EXPECT_EQ(error, "INVALID_SCRIPT_SOURCE");

  server.Stop();
}
#endif

}  // namespace
}  // namespace testing
}  // namespace devtool
}  // namespace lynx
