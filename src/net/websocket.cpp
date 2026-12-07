#include "net/websocket.h"

#include <curl/curl.h>
#include <poll.h>

#include <chrono>
#include <mutex>

namespace mt::net {

namespace {

std::once_flag g_init;

int64_t nowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

int onProgress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return static_cast<std::atomic<bool>*>(user)->load() ? 1 : 0;
}

class CurlWebSocket : public WebSocket {
 public:
  CurlWebSocket() { std::call_once(g_init, [] { curl_global_init(CURL_GLOBAL_DEFAULT); }); }
  ~CurlWebSocket() override { close(); }

  bool open(const std::string& url, const std::vector<std::string>& headers, int timeoutMs,
            const std::shared_ptr<std::atomic<bool>>& cancel, std::string& error) override {
    close();
    curl_ = curl_easy_init();
    if (!curl_) {
      error = "curl init failed";
      return false;
    }
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl_, CURLOPT_CONNECT_ONLY, 2L);  // 2: the websocket upgrade, then hand over
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_QUICK_EXIT, 1L);
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT_MS, long(timeoutMs));
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT_MS, long(timeoutMs));
    for (auto& h : headers) headers_ = curl_slist_append(headers_, h.c_str());
    if (headers_) curl_easy_setopt(curl_, CURLOPT_HTTPHEADER, headers_);
    if (cancel) {
      curl_easy_setopt(curl_, CURLOPT_NOPROGRESS, 0L);
      curl_easy_setopt(curl_, CURLOPT_XFERINFOFUNCTION, onProgress);
      curl_easy_setopt(curl_, CURLOPT_XFERINFODATA, cancel.get());
    }
    CURLcode rc = curl_easy_perform(curl_);
    long status = 0;
    curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &status);
    if (rc != CURLE_OK || (status != 0 && status != 101)) {
      error = curl_easy_strerror(rc);
      if (status != 0 && status != 101) error = "HTTP " + std::to_string(status);
      close();
      return false;
    }
    curl_socket_t s = CURL_SOCKET_BAD;
    curl_easy_getinfo(curl_, CURLINFO_ACTIVESOCKET, &s);
    sock_ = s == CURL_SOCKET_BAD ? -1 : int(s);
    partial_.clear();
    return true;
  }

  Got receive(std::string& text, int waitMs) override {
    if (!curl_) return Got::Closed;
    int64_t end = nowMs() + waitMs;
    for (;;) {
      char buf[16384];
      size_t got = 0;
      const curl_ws_frame* meta = nullptr;
      CURLcode rc = curl_ws_recv(curl_, buf, sizeof buf, &got, &meta);
      if (rc == CURLE_OK && meta) {
        if (meta->flags & CURLWS_CLOSE) return Got::Closed;
        if (meta->flags & (CURLWS_TEXT | CURLWS_BINARY)) {
          partial_.append(buf, got);
          if (meta->bytesleft == 0 && !(meta->flags & CURLWS_CONT)) {
            text.swap(partial_);
            partial_.clear();
            return Got::Message;
          }
        }
        continue;  // pings (curl answers them), the rest of a frame
      }
      if (rc != CURLE_AGAIN) return Got::Closed;
      int64_t left = end - nowMs();
      if (left <= 0) return Got::Timeout;
      if (sock_ < 0) return Got::Closed;
      pollfd p{sock_, POLLIN, 0};
      int n = ::poll(&p, 1, int(left));
      if (n == 0) return Got::Timeout;
      if (n < 0) continue;  // a signal
      if (p.revents & (POLLERR | POLLNVAL)) return Got::Closed;
    }
  }

  bool send(const std::string& text) override {
    if (!curl_) return false;
    size_t off = 0;
    int64_t end = nowMs() + 5000;
    while (off < text.size() || text.empty()) {
      size_t sent = 0;
      CURLcode rc = curl_ws_send(curl_, text.data() + off, text.size() - off, &sent, 0, CURLWS_TEXT);
      off += sent;
      if (rc == CURLE_OK) {
        if (text.empty() || off >= text.size()) return true;
        continue;
      }
      if (rc != CURLE_AGAIN || nowMs() > end || sock_ < 0) return false;
      pollfd p{sock_, POLLOUT, 0};
      ::poll(&p, 1, 100);
    }
    return true;
  }

  void close() override {
    if (curl_) {
      size_t sent = 0;
      curl_ws_send(curl_, "", 0, &sent, 0, CURLWS_CLOSE);
      curl_easy_cleanup(curl_);
      curl_ = nullptr;
    }
    if (headers_) curl_slist_free_all(headers_);
    headers_ = nullptr;
    sock_ = -1;
    partial_.clear();
  }

 private:
  CURL* curl_ = nullptr;
  curl_slist* headers_ = nullptr;
  int sock_ = -1;
  std::string partial_;
};

}  // namespace

std::unique_ptr<WebSocket> makeCurlWebSocket() { return std::make_unique<CurlWebSocket>(); }

}  // namespace mt::net
