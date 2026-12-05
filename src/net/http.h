// Blocking HTTP over libcurl, called from worker threads only. Behind a
// small interface so tests can answer requests without a network.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mt::net {

struct Request {
  std::string method = "GET";
  std::string url;
  std::vector<std::string> headers;  // "Name: value"
  std::string body;
  int connectTimeoutMs = 3000;
  int timeoutMs = 15000;
  // Set to true from another thread to abort a transfer in progress.
  std::shared_ptr<std::atomic<bool>> cancel;
  // Streaming: when set, body bytes go here instead of Response::body, but
  // only for 2xx answers. Returning false aborts the transfer.
  std::function<bool(const char* data, size_t n)> onData;
  // Streaming: called once before the first body bytes of a 2xx answer,
  // with its status and headers. Returning false aborts.
  std::function<bool(int status, const std::string& contentRange, int64_t contentLength)> onStart;
  // Abort when slower than `lowSpeedBytes` per second for `lowSpeedSeconds`
  // (0: off). Downloads use this instead of a total timeout.
  int lowSpeedBytes = 0, lowSpeedSeconds = 0;
};

struct Response {
  int status = 0;          // HTTP status, 0 if no response
  std::string body;
  std::string error;       // transport error, empty if a response came back
  std::string contentType;
  std::string effectiveUrl;  // after redirects
  std::string contentRange;  // "bytes 100-199/1000" on partial answers
  std::vector<std::string> cookies;  // Set-Cookie values of the last answer
  int64_t contentLength = -1;
  bool aborted = false;      // onData or the cancel flag stopped it
  bool ok() const { return error.empty() && status >= 200 && status < 300; }
};

class Transport {
 public:
  virtual ~Transport() = default;
  virtual Response send(const Request& r) = 0;
};

// libcurl. Each calling thread keeps its own handle, so connections to the
// server stay open between requests.
class CurlTransport : public Transport {
 public:
  CurlTransport();
  ~CurlTransport() override;
  Response send(const Request& r) override;
};

// Refuses every request without touching the network (--offline). Counts
// what it refused, so a run can prove nothing tried to go out.
class BlockedTransport : public Transport {
 public:
  Response send(const Request& r) override;
  int refused() const { return refused_; }

 private:
  std::atomic<int> refused_{0};
};

std::string urlEncode(const std::string& s);

}  // namespace mt::net
