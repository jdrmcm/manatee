// A websocket client for text messages, over libcurl's websocket support
// (ws:// and wss://). One thread owns a socket at a time: open, then
// receive and send from that thread. Behind a small interface so tests can
// stand in for the server.
#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace mt::net {

class WebSocket {
 public:
  virtual ~WebSocket() = default;
  // Connects and upgrades. `headers` are "Name: value" lines. On failure
  // `error` says why (with the HTTP status when the server refused).
  // Setting `cancel` from another thread gives up on the way.
  virtual bool open(const std::string& url, const std::vector<std::string>& headers, int timeoutMs,
                    const std::shared_ptr<std::atomic<bool>>& cancel, std::string& error) = 0;
  enum class Got { Message, Timeout, Closed };
  // Waits up to `waitMs` for one whole text message.
  virtual Got receive(std::string& text, int waitMs) = 0;
  virtual bool send(const std::string& text) = 0;
  // Sends a close frame (when open) and drops the connection.
  virtual void close() = 0;
};

std::unique_ptr<WebSocket> makeCurlWebSocket();

}  // namespace mt::net
