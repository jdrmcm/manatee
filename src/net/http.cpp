#include "net/http.h"

#include <curl/curl.h>

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <mutex>

namespace mt::net {

namespace {

std::once_flag g_init;

struct Handle {
  CURL* curl = nullptr;
  Handle() { curl = curl_easy_init(); }
  ~Handle() {
    if (curl) curl_easy_cleanup(curl);
  }
};

struct Sink {
  CURL* curl = nullptr;
  Response* out = nullptr;
  const Request* req = nullptr;
  bool started = false;
};

size_t onBody(char* data, size_t size, size_t n, void* user) {
  auto* sink = static_cast<Sink*>(user);
  size_t len = size * n;
  if (sink->req->onData) {
    long status = 0;
    curl_easy_getinfo(sink->curl, CURLINFO_RESPONSE_CODE, &status);
    if (status >= 200 && status < 300) {
      if (!sink->started) {
        sink->started = true;
        if (sink->req->onStart &&
            !sink->req->onStart(int(status), sink->out->contentRange, sink->out->contentLength)) {
          sink->out->aborted = true;
          return 0;
        }
      }
      if (!sink->req->onData(data, len)) {
        sink->out->aborted = true;
        return 0;
      }
      return len;
    }
  }
  sink->out->body.append(data, len);
  return len;
}

// Value of a header line if its name matches `name` (lower case, with the
// colon), trimmed.
bool headerValue(const char* data, size_t len, const char* name, std::string& out) {
  size_t k = std::strlen(name);
  if (len <= k) return false;
  for (size_t i = 0; i < k; ++i)
    if (std::tolower(static_cast<unsigned char>(data[i])) != name[i]) return false;
  std::string v(data + k, len - k);
  while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front()))) v.erase(v.begin());
  while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
  out = v;
  return true;
}

size_t onHeader(char* data, size_t size, size_t n, void* user) {
  size_t len = size * n;
  auto* out = static_cast<Response*>(user);
  std::string v;
  // A new status line (after a redirect) starts a new set of headers.
  if (len > 5 && std::strncmp(data, "HTTP/", 5) == 0) {
    out->contentRange.clear();
    out->contentLength = -1;
    out->cookies.clear();
  } else if (headerValue(data, len, "set-cookie:", v)) {
    out->cookies.push_back(v);
  } else if (headerValue(data, len, "content-type:", v)) {
    out->contentType = v;
  } else if (headerValue(data, len, "content-range:", v)) {
    out->contentRange = v;
  } else if (headerValue(data, len, "content-length:", v)) {
    out->contentLength = std::strtoll(v.c_str(), nullptr, 10);
  }
  return len;
}

int onProgress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  auto* cancel = static_cast<std::atomic<bool>*>(user);
  return cancel && cancel->load() ? 1 : 0;
}

}  // namespace

CurlTransport::CurlTransport() {
  std::call_once(g_init, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

CurlTransport::~CurlTransport() = default;

Response CurlTransport::send(const Request& r) {
  thread_local Handle h;
  Response out;
  if (!h.curl) {
    out.error = "curl init failed";
    return out;
  }
  CURL* c = h.curl;
  curl_easy_reset(c);
  curl_easy_setopt(c, CURLOPT_URL, r.url.c_str());
  curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
  // A name lookup that hangs (a dead network) must not hold up the next
  // request or quitting: after a timeout, leave its thread behind.
  curl_easy_setopt(c, CURLOPT_QUICK_EXIT, 1L);
  curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(c, CURLOPT_MAXREDIRS, 4L);
  curl_easy_setopt(c, CURLOPT_POSTREDIR, long(CURL_REDIR_POST_ALL));
  curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, long(r.connectTimeoutMs));
  curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, long(r.timeoutMs));
  // Streams are already compressed; asking for gzip would also hide the
  // real length.
  if (!r.onData) curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
  if (r.lowSpeedBytes > 0 && r.lowSpeedSeconds > 0) {
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, long(r.lowSpeedBytes));
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, long(r.lowSpeedSeconds));
  }
  Sink sink{c, &out, &r};
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onBody);
  curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
  curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, onHeader);
  curl_easy_setopt(c, CURLOPT_HEADERDATA, &out);
  if (r.cancel) {
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, onProgress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, r.cancel.get());
  }
  curl_slist* headers = nullptr;
  bool hasType = false;
  for (auto& hd : r.headers) {
    headers = curl_slist_append(headers, hd.c_str());
    hasType |= hd.size() >= 13 && strncasecmp(hd.c_str(), "Content-Type:", 13) == 0;
  }
  // libcurl labels POST bodies as form data unless told otherwise; some
  // servers reject an empty "form".
  if (r.method != "GET" && !hasType) headers = curl_slist_append(headers, "Content-Type:");
  if (r.method == "POST") {
    curl_easy_setopt(c, CURLOPT_POST, 1L);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, r.body.c_str());
    curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, long(r.body.size()));
  } else if (r.method != "GET") {
    curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, r.method.c_str());
    if (!r.body.empty()) {
      curl_easy_setopt(c, CURLOPT_POSTFIELDS, r.body.c_str());
      curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, long(r.body.size()));
    }
  }
  if (headers) curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
  CURLcode rc = curl_easy_perform(c);
  if (rc == CURLE_ABORTED_BY_CALLBACK) out.aborted = true;
  if (rc != CURLE_OK) {
    out.error = curl_easy_strerror(rc);
  } else {
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    out.status = int(status);
    char* eff = nullptr;
    if (curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &eff) == CURLE_OK && eff) out.effectiveUrl = eff;
  }
  curl_easy_setopt(c, CURLOPT_HTTPHEADER, nullptr);
  if (headers) curl_slist_free_all(headers);
  return out;
}

Response BlockedTransport::send(const Request& r) {
  ++refused_;
  Response out;
  out.error = "offline";
  return out;
}

std::string urlEncode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char ch : s) {
    if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
      out += char(ch);
    } else {
      out += '%';
      out += hex[ch >> 4];
      out += hex[ch & 15];
    }
  }
  return out;
}

}  // namespace mt::net
