#include "http.h"

#include <curl/curl.h>

#include <mutex>
#include <string>

#include "json.h"

namespace http {
namespace {

std::once_flag g_init;

size_t writeBody(char *ptr, size_t size, size_t nmemb, void *userdata) {
  auto *out = static_cast<std::string *>(userdata);
  out->append(ptr, size * nmemb);
  return size * nmemb;
}

int shouldCancel(void *userdata, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  const auto *flag = static_cast<const std::atomic<bool> *>(userdata);
  return flag && flag->load() ? 1 : 0;
}

}  // namespace

void globalInit() {
  std::call_once(g_init, [] {
    curl_global_init(CURL_GLOBAL_DEFAULT);
  });
}

std::string Response::errorText() const {
  if (!error.empty()) return error;
  if (status >= 200 && status < 300) return {};
  auto root = json::Value::parse(body);
  if (root) {
    const json::Value *err = root->find("error");
    if (err) {
      const json::Value *msg = err->find("message");
      if (msg && msg->isString()) return msg->string;
      const json::Value *errors = err->find("errors");
      if (errors && errors->isArray() && !errors->array.empty()) {
        const json::Value *reason = errors->array[0].find("reason");
        if (reason && reason->isString()) return reason->string;
      }
      if (err->isString()) return err->string;
    }
  }
  return "HTTP " + std::to_string(status);
}

Response request(const std::string &url, const std::vector<std::string> &headers,
                 const std::string &postBody, const std::atomic<bool> *cancel) {
  globalInit();
  Response res;
  CURL *curl = curl_easy_init();
  if (!curl) {
    res.error = "curl_easy_init failed";
    return res;
  }

  char errbuf[CURL_ERROR_SIZE]{};
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeBody);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &res.body);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "crumbtroller/0.1");
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
  if (cancel) {
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, shouldCancel);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, cancel);
  }

  curl_slist *list = nullptr;
  for (const auto &h : headers) list = curl_slist_append(list, h.c_str());
  if (list) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);

  if (!postBody.empty() || !headers.empty()) {
    // Callers must opt into POST by passing a Content-Type header.
    for (const auto &h : headers) {
      if (h.rfind("Content-Type:", 0) == 0) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postBody.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE,
                         static_cast<long>(postBody.size()));
        break;
      }
    }
  }

  CURLcode rc = curl_easy_perform(curl);
  if (rc != CURLE_OK) {
    res.error = errbuf[0] ? errbuf : curl_easy_strerror(rc);
  } else {
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status);
  }

  if (list) curl_slist_free_all(list);
  curl_easy_cleanup(curl);
  return res;
}

}  // namespace http
