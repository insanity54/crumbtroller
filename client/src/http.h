#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace http {

struct Response {
  long status = 0;
  std::string body;
  std::string error;

  bool ok() const { return error.empty() && status >= 200 && status < 300; }
  std::string errorText() const;
};

void globalInit();
// Pass `cancel` to abort an in-flight transfer when the flag becomes true
// (used to keep Disconnect/quit responsive).
Response request(const std::string &url,
                 const std::vector<std::string> &headers = {},
                 const std::string &postBody = {},
                 const std::atomic<bool> *cancel = nullptr);

// Streaming GET: delivers body bytes incrementally to `onData`. The callback
// should return false to abort the transfer. Used for server-streaming APIs
// (e.g. YouTube liveChatMessages.streamList) where responses arrive as one or
// more JSON objects over a long-lived HTTP connection.
Response streamRequest(const std::string &url,
                       const std::vector<std::string> &headers,
                       const std::atomic<bool> *cancel,
                       const std::function<bool(const char *, size_t)> &onData);

}  // namespace http
