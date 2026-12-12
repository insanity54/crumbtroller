#pragma once

#include <atomic>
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

}  // namespace http
