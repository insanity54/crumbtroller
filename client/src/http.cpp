#include "http.h"

#include <curl/curl.h>

#include <functional>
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

namespace {
struct StreamState {
  std::string *body = nullptr;
  const std::function<bool(const char *, size_t)> *onData = nullptr;
  bool sawData = false;
};

size_t writeStream(char *ptr, size_t size, size_t nmemb, void *userdata) {
  auto *st = static_cast<StreamState *>(userdata);
  const size_t n = size * nmemb;
  st->sawData = true;
  if (st->body && st->body->size() < 65536) {
    st->body->append(ptr, (std::min)(n, static_cast<size_t>(65536 - st->body->size())));
  }
  if (st->onData && !(*st->onData)(ptr, n)) return 0;  // abort transfer
  return n;
}
}  // namespace

Response streamRequest(const std::string &url,
                       const std::vector<std::string> &headers,
                       const std::atomic<bool> *cancel,
                       const std::function<bool(const char *, size_t)> &onData) {
  globalInit();
  Response res;
  CURL *curl = curl_easy_init();
  if (!curl) {
    res.error = "curl_easy_init failed";
    return res;
  }

  StreamState state;
  state.body = &res.body;
  state.onData = &onData;

  char errbuf[CURL_ERROR_SIZE]{};
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeStream);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &state);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
  // No CURLOPT_TIMEOUT: server-streaming connections are long-lived and are
  // closed by the server or by our cancel/progress callback.
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 90L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "crumbtroller/0.1");
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, shouldCancel);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool> *>(cancel));

  curl_slist *list = nullptr;
  for (const auto &h : headers) list = curl_slist_append(list, h.c_str());
  if (list) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);

  CURLcode rc = curl_easy_perform(curl);
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status);

  if (rc != CURLE_OK) {
    // If the callback aborted on purpose (we got a complete message / cancel),
    // don't surface curl's "aborted by callback" as an error.
    if (rc == CURLE_WRITE_ERROR && (cancel && cancel->load())) {
      res.error.clear();
    } else if (rc == CURLE_WRITE_ERROR) {
      // intentional abort by onData (e.g. got one message) ;  not an error
      res.error.clear();
    } else {
      res.error = errbuf[0] ? errbuf : curl_easy_strerror(rc);
    }
  }

  if (list) curl_slist_free_all(list);
  curl_easy_cleanup(curl);
  return res;
}

}  // namespace http
