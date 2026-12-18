#include "youtube.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iomanip>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string_view>
#include <unordered_set>

#include "common.h"
#include "http.h"
#include "json.h"
#include "logo_asset.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yt {

void Quota::resetIfExpired(int64_t nowSec) {
  if (windowStart <= 0 || nowSec - windowStart >= 24 * 60 * 60) {
    windowStart = nowSec;
    used = 0;
  }
}

int Quota::remaining() const {
  return (std::max)(0, kBudget - used);
}

bool Quota::canSpend(int cost, int64_t nowSec) {
  Quota q = *this;
  q.resetIfExpired(nowSec);
  return q.used + cost <= kBudget;
}

void Quota::spend(int cost) {
  resetIfExpired(static_cast<int64_t>(std::time(nullptr)));
  used += cost;
}

namespace {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket kInvalidSocket = INVALID_SOCKET;
void closeSocket(Socket s) { closesocket(s); }
void ensureSocketRuntime() {
  static std::once_flag once;
  std::call_once(once, [] {
    WSADATA data{};
    WSAStartup(MAKEWORD(2, 2), &data);
  });
}
#else
using Socket = int;
constexpr Socket kInvalidSocket = -1;
void closeSocket(Socket s) { ::close(s); }
void ensureSocketRuntime() {}
#endif

std::string randomState() {
  std::random_device rd;
  std::mt19937_64 gen(rd());
  uint64_t a = gen();
  uint64_t b = gen();
  char buf[40];
  std::snprintf(buf, sizeof(buf), "%016llx%016llx",
                static_cast<unsigned long long>(a),
                static_cast<unsigned long long>(b));
  return buf;
}

bool parseLoopbackRedirect(const std::string &uri, uint16_t &port, std::string &error) {
  std::string s = util::trim(uri);
  if (s.rfind("http://", 0) != 0) {
    error = "Redirect URI must start with http://127.0.0.1 or http://localhost";
    return false;
  }
  s = s.substr(7);
  size_t slash = s.find('/');
  std::string hostport = s.substr(0, slash == std::string::npos ? s.size() : slash);
  size_t colon = hostport.rfind(':');
  std::string host = colon == std::string::npos ? hostport : hostport.substr(0, colon);
  std::string portText = colon == std::string::npos ? "80" : hostport.substr(colon + 1);
  if (host != "127.0.0.1" && host != "localhost") {
    error = "Redirect URI host must be 127.0.0.1 or localhost";
    return false;
  }
  if (portText.empty()) {
    error = "Redirect URI has an empty port";
    return false;
  }
  int p = std::atoi(portText.c_str());
  if (p < 1 || p > 65535) {
    error = "Redirect URI port is invalid";
    return false;
  }
  port = static_cast<uint16_t>(p);
  return true;
}

std::string formatLocalTime(int64_t epoch) {
  if (epoch <= 0) return "?";
  std::time_t t = static_cast<std::time_t>(epoch);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  char buf[32];
  if (std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M %Z", &tm) == 0) return "?";
  return buf;
}

std::string quotaBlockedMessage(const Quota &q) {
  const int64_t now = static_cast<int64_t>(std::time(nullptr));
  int64_t resetAt = q.windowStart + 24 * 60 * 60;
  if (q.windowStart <= 0 || resetAt <= now) resetAt = now + 24 * 60 * 60;
  return "YouTube quota budget reached (" + std::to_string(q.used) + "/" +
         std::to_string(Quota::kBudget) + " units used). " +
         "API fallback disabled until " + formatLocalTime(resetAt) +
         " to avoid exceeding the 10,000/day project limit.";
}

std::map<std::string, std::string> parseQuery(std::string_view query) {
  std::map<std::string, std::string> out;
  size_t start = 0;
  while (start <= query.size()) {
    size_t amp = query.find('&', start);
    std::string_view pair = query.substr(start, amp == std::string_view::npos
                                                    ? std::string_view::npos
                                                    : amp - start);
    size_t eq = pair.find('=');
    std::string key = util::decodeFormComponent(
        eq == std::string_view::npos ? pair : pair.substr(0, eq));
    std::string val = util::decodeFormComponent(
        eq == std::string_view::npos ? std::string_view{} : pair.substr(eq + 1));
    if (!key.empty()) out[key] = val;
    if (amp == std::string_view::npos) break;
    start = amp + 1;
  }
  return out;
}

void sendAll(Socket s, std::string_view data) {
  size_t off = 0;
  while (off < data.size()) {
#ifdef _WIN32
    int n = ::send(s, data.data() + off, static_cast<int>(data.size() - off), 0);
#else
    ssize_t n = ::send(s, data.data() + off, data.size() - off, 0);
#endif
    if (n <= 0) return;
    off += static_cast<size_t>(n);
  }
}

std::string base64Encode(const unsigned char *data, size_t size) {
  static const char kTable[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((size + 2) / 3) * 4);
  for (size_t i = 0; i < size; i += 3) {
    const size_t rem = size - i;
    uint32_t v = static_cast<uint32_t>(data[i]) << 16;
    if (rem > 1) v |= static_cast<uint32_t>(data[i + 1]) << 8;
    if (rem > 2) v |= data[i + 2];
    out += kTable[(v >> 18) & 63];
    out += kTable[(v >> 12) & 63];
    out += rem > 1 ? kTable[(v >> 6) & 63] : '=';
    out += rem > 2 ? kTable[v & 63] : '=';
  }
  return out;
}

void httpReply(Socket s, const std::string &title, const std::string &message) {
  // Show the app icon (embedded logo.png) in the browser tab.
  std::string iconLink;
  if (kLogoPngSize > 0) {
    const char *mime = "image/png";
    if (kLogoPngSize < 4 || kLogoPng[0] != 0x89 ||
        std::memcmp(kLogoPng + 1, "PNG", 3) != 0)
      mime = "image/x-icon";
    iconLink = std::string("<link rel=\"icon\" type=\"") + mime +
               "\" href=\"data:" + mime + ";base64," +
               base64Encode(kLogoPng, kLogoPngSize) + "\">";
  }
  std::string body =
      "<!doctype html><meta charset=\"utf-8\">" + iconLink + "<title>" + title +
      "</title><body style=\"font:16px system-ui;background:#15171c;color:#e6e8ee;"
      "display:grid;place-items:center;height:100vh;margin:0\"><main style=\"max-width:32rem;"
      "padding:2rem;border:1px solid #343946;border-radius:10px;background:#1c2029\">"
      "<h2 style=\"margin-top:0\">" + title + "</h2><p>" + message +
      "</p><p style=\"color:#8b93a7\">You can close this tab and return to crumbtroller.</p>"
      "</main></body>";
  std::string head =
      "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
      "Content-Length: " + std::to_string(body.size()) +
      "\r\nConnection: close\r\n\r\n";
  sendAll(s, head);
  sendAll(s, body);
}

class LoopbackServer {
 public:
  ~LoopbackServer() { close(); }

  bool start(uint16_t port, std::string &error) {
    ensureSocketRuntime();
    fd_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd_ == kInvalidSocket) {
      error = "socket() failed";
      return false;
    }
    int yes = 1;
    ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes),
                 sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (::bind(fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
      error = "Cannot listen on 127.0.0.1:" + std::to_string(port);
      close();
      return false;
    }
    if (::listen(fd_, 4) != 0) {
      error = "listen() failed";
      close();
      return false;
    }
#ifdef _WIN32
    u_long nonblocking = 1;
    ioctlsocket(fd_, FIONBIO, &nonblocking);
#else
    int flags = fcntl(fd_, F_GETFL, 0);
    if (flags >= 0) fcntl(fd_, F_SETFL, flags | O_NONBLOCK);
#endif
    return true;
  }

  void close() {
    if (fd_ != kInvalidSocket) {
      closeSocket(fd_);
      fd_ = kInvalidSocket;
    }
  }

  bool waitForCode(const std::atomic<bool> &stop, const std::string &state,
                   std::string &code, std::string &error, int timeoutMs) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!stop.load()) {
      if (std::chrono::steady_clock::now() > deadline) {
        error = "Timed out waiting for the browser redirect";
        close();
        return false;
      }
      if (!waitReadable(fd_, 150)) continue;
      sockaddr_in peer{};
#ifdef _WIN32
      int peerLen = sizeof(peer);
#else
      socklen_t peerLen = sizeof(peer);
#endif
      Socket conn = ::accept(fd_, reinterpret_cast<sockaddr *>(&peer), &peerLen);
      if (conn == kInvalidSocket) continue;

      std::string request;
      char buf[2048];
      auto readDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (request.find("\r\n\r\n") == std::string::npos &&
             std::chrono::steady_clock::now() < readDeadline) {
        if (!waitReadable(conn, 200)) continue;
#ifdef _WIN32
        int n = ::recv(conn, buf, sizeof(buf), 0);
#else
        ssize_t n = ::recv(conn, buf, sizeof(buf), 0);
#endif
        if (n <= 0) break;
        request.append(buf, static_cast<size_t>(n));
        if (request.size() > 16384) break;
      }

      size_t lineEnd = request.find("\r\n");
      std::string firstLine = request.substr(0, lineEnd);
      size_t sp1 = firstLine.find(' ');
      size_t sp2 = sp1 == std::string::npos ? std::string::npos : firstLine.find(' ', sp1 + 1);
      std::string target = (sp1 != std::string::npos && sp2 != std::string::npos)
                               ? firstLine.substr(sp1 + 1, sp2 - sp1 - 1)
                               : std::string();
      size_t q = target.find('?');

      if (q == std::string::npos) {
        httpReply(conn, "crumbtroller", "Waiting for the OAuth redirect...");
        closeSocket(conn);
        continue;
      }

      auto params = parseQuery(std::string_view(target).substr(q + 1));
      if (params.count("error")) {
        error = "Authorization denied: " + params["error"];
        httpReply(conn, "Authorization failed", error);
        closeSocket(conn);
        close();
        return false;
      }
      auto stateIt = params.find("state");
      if (stateIt == params.end() || stateIt->second != state) {
        error = "OAuth state mismatch; authorization rejected";
        httpReply(conn, "Authorization failed", error);
        closeSocket(conn);
        close();
        return false;
      }
      auto codeIt = params.find("code");
      if (codeIt == params.end() || codeIt->second.empty()) {
        httpReply(conn, "crumbtroller", "No authorization code in this request.");
        closeSocket(conn);
        continue;
      }
      code = codeIt->second;
      httpReply(conn, "Authorized", "Google returned an authorization code.");
      closeSocket(conn);
      close();
      return true;
    }
    error = "Authorization cancelled";
    close();
    return false;
  }

 private:
  static bool waitReadable(Socket s, int ms) {
    if (s == kInvalidSocket) return false;
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv{};
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
#ifdef _WIN32
    int rc = ::select(0, &set, nullptr, nullptr, &tv);
#else
    int rc = ::select(s + 1, &set, nullptr, nullptr, &tv);
#endif
    return rc > 0;
  }

  Socket fd_ = kInvalidSocket;
};

std::string tokenError(const http::Response &res) {
  if (!res.error.empty()) return res.error;
  auto root = json::Value::parse(res.body);
  if (root) {
    const json::Value *err = root->find("error");
    const json::Value *desc = root->find("error_description");
    if (err && err->isString()) {
      std::string out = err->string;
      if (desc && desc->isString()) out += ": " + desc->string;
      return out;
    }
    if (err && err->isObject()) {
      const json::Value *msg = err->find("message");
      if (msg && msg->isString()) return msg->string;
    }
  }
  return "HTTP " + std::to_string(res.status);
}

std::string apiReason(const json::Value *root) {
  const json::Value *err = root ? root->find("error") : nullptr;
  if (!err) return {};
  const json::Value *errors = err->find("errors");
  if (errors && errors->isArray() && !errors->array.empty()) {
    const json::Value *reason = errors->array[0].find("reason");
    if (reason && reason->isString()) return reason->string;
  }
  return {};
}

void sleepInterruptible(std::atomic<bool> &stop, std::condition_variable &cv,
                        std::mutex &mu, int ms) {
  std::unique_lock<std::mutex> lock(mu);
  cv.wait_for(lock, std::chrono::milliseconds((std::max)(0, ms)),
              [&] { return stop.load(); });
}

// --- InnerTube web live chat helpers ---
// Public YouTube live chat is available through the same undocumented web
// endpoint youtube.com uses. It needs no OAuth or Data API quota and refreshes
// quickly; private/members-only chats still use the official Data API fallback.

std::string extractJsonStringField(const std::string &text, std::string_view key) {
  std::string needle = "\"" + std::string(key) + "\"";
  size_t pos = text.find(needle);
  if (pos == std::string::npos) return {};
  pos = text.find(':', pos + needle.size());
  if (pos == std::string::npos) return {};
  pos++;
  while (pos < text.size() &&
         (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' ||
          text[pos] == '\r')) {
    pos++;
  }
  if (pos >= text.size() || text[pos] != '"') return {};
  pos++;
  std::string out;
  while (pos < text.size()) {
    char c = text[pos++];
    if (c == '"') break;
    if (c == '\\' && pos < text.size()) {
      char e = text[pos++];
      switch (e) {
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        default: out += e; break;
      }
    } else {
      out += c;
    }
  }
  return out;
}

std::string extractBalancedJsonObject(const std::string &text, size_t start) {
  if (start >= text.size() || text[start] != '{') return {};
  int depth = 0;
  bool inString = false;
  bool escape = false;
  for (size_t i = start; i < text.size(); i++) {
    char c = text[i];
    if (inString) {
      if (escape) escape = false;
      else if (c == '\\') escape = true;
      else if (c == '"') inString = false;
      continue;
    }
    if (c == '"') inString = true;
    else if (c == '{') depth++;
    else if (c == '}') {
      depth--;
      if (depth == 0) return text.substr(start, i - start + 1);
    }
  }
  return {};
}

bool findLiveChatContinuationIn(const json::Value &value, std::string &out) {
  if (value.isObject()) {
    for (const auto &entry : value.object) {
      if (entry.first == "liveChatRenderer" && entry.second.isObject()) {
        const json::Value *conts = entry.second.find("continuations");
        if (conts && conts->isArray()) {
          for (const auto &c : conts->array) {
            for (const char *key :
                 {"invalidationContinuationData", "reloadContinuationData",
                  "timedContinuationData"}) {
              const json::Value *data = c.find(key);
              if (!data) continue;
              const json::Value *token = data->find("continuation");
              if (token && token->isString() && !token->string.empty()) {
                out = token->string;
                return true;
              }
            }
          }
        }
      }
      if (findLiveChatContinuationIn(entry.second, out)) return true;
    }
  } else if (value.isArray()) {
    for (const auto &item : value.array) {
      if (findLiveChatContinuationIn(item, out)) return true;
    }
  }
  return false;
}

bool findLiveChatContinuationFromHtml(const std::string &html,
                                      std::string &continuation) {
  size_t pos = 0;
  const std::string marker = "ytInitialData";
  while ((pos = html.find(marker, pos)) != std::string::npos) {
    size_t eq = html.find('=', pos + marker.size());
    if (eq != std::string::npos && eq - pos < 128) {
      size_t brace = html.find('{', eq);
      if (brace != std::string::npos && brace - eq < 32) {
        std::string obj = extractBalancedJsonObject(html, brace);
        if (!obj.empty()) {
          auto root = json::Value::parse(obj);
          if (root && findLiveChatContinuationIn(*root, continuation)) return true;
        }
      }
    }
    pos += marker.size();
  }
  return false;
}

std::string jsonEscape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x",
                        static_cast<unsigned char>(c));
          out += buf;
        } else {
          out += c;
        }
        break;
    }
  }
  return out;
}

std::string jsonTextRuns(const json::Value *value) {
  if (!value) return {};
  const json::Value *simple = value->find("simpleText");
  if (simple && simple->isString()) return simple->string;
  const json::Value *runs = value->find("runs");
  if (runs && runs->isArray()) {
    std::string out;
    for (const auto &run : runs->array) {
      const json::Value *text = run.find("text");
      if (text && text->isString()) out += text->string;
    }
    return out;
  }
  if (value->isString()) return value->string;
  return {};
}

bool parseInnerTubeChatAction(const json::Value &action, Message &msg) {
  const json::Value *add = action.find("addChatItemAction");
  if (!add) return false;
  const json::Value *item = add->find("item");
  if (!item || !item->isObject()) return false;
  for (const auto &entry : item->object) {
    const json::Value &renderer = entry.second;
    if (!renderer.isObject()) continue;
    std::string text = jsonTextRuns(renderer.find("message"));
    if (text.empty()) continue;
    msg = {};
    const json::Value *id = renderer.find("id");
    if (id && id->isString()) msg.id = id->string;
    msg.author = jsonTextRuns(renderer.find("authorName"));
    if (msg.author.empty()) msg.author = "viewer";
    msg.text = std::move(text);
    return true;
  }
  return false;
}

bool nextInnerTubeContinuation(const json::Value &liveChatContinuation,
                               std::string &continuation, int &timeoutMs) {
  const json::Value *conts = liveChatContinuation.find("continuations");
  if (!conts || !conts->isArray()) return false;
  for (const auto &entry : conts->array) {
    for (const char *key :
         {"invalidationContinuationData", "timedContinuationData",
          "reloadContinuationData"}) {
      const json::Value *data = entry.find(key);
      if (!data) continue;
      const json::Value *token = data->find("continuation");
      if (!token || !token->isString() || token->string.empty()) continue;
      continuation = token->string;
      const json::Value *timeout = data->find("timeoutMs");
      if (!timeout) timeout = data->find("timeoutDurationMs");
      timeoutMs = timeout ? static_cast<int>(timeout->integer(1000)) : 1000;
      return true;
    }
  }
  return false;
}

}  // namespace

Client::Client() = default;

Client::~Client() {
  authStop_ = true;
  chatStop_ = true;
  chatWake_.notify_all();
  if (authThread_.joinable()) authThread_.join();
  if (chatThread_.joinable()) chatThread_.join();
}

void Client::setToken(const Token &token) {
  std::lock_guard<std::mutex> lock(mu_);
  token_ = token;
}

Token Client::token() const {
  std::lock_guard<std::mutex> lock(mu_);
  return token_;
}

void Client::clearToken() {
  std::lock_guard<std::mutex> lock(mu_);
  token_ = Token{};
  authStatus_ = "Signed out.";
}

void Client::saveToken(const Token &token) {
  std::lock_guard<std::mutex> lock(mu_);
  Token merged = token;
  if (merged.refreshToken.empty()) merged.refreshToken = token_.refreshToken;
  token_ = std::move(merged);
}

void Client::setAuthStatus(const std::string &status) {
  std::lock_guard<std::mutex> lock(mu_);
  authStatus_ = status;
}

void Client::setChatStatus(const std::string &status) {
  std::lock_guard<std::mutex> lock(mu_);
  chatStatus_ = status;
}

std::string Client::authStatus() const {
  std::lock_guard<std::mutex> lock(mu_);
  return authStatus_;
}

void Client::setQuota(const Quota &q) {
  std::lock_guard<std::mutex> lock(mu_);
  quota_ = q;
}

Quota Client::quota() const {
  std::lock_guard<std::mutex> lock(mu_);
  return quota_;
}

std::string Client::authUrl() const {
  std::lock_guard<std::mutex> lock(mu_);
  return authUrl_;
}

std::string Client::chatStatus() const {
  std::lock_guard<std::mutex> lock(mu_);
  return chatStatus_;
}

bool Client::beginAuth(const Credentials &creds, std::string &url, std::string &error) {
  cancelAuth();
  error.clear();
  url.clear();
  if (creds.clientId.empty()) {
    error = "OAuth Client ID is required";
    setAuthStatus(error);
    return false;
  }
  std::string redirect = creds.redirectUri.empty()
                             ? std::string("http://127.0.0.1:8765")
                             : creds.redirectUri;
  std::string state = randomState();
  url = "https://accounts.google.com/o/oauth2/v2/auth?client_id=" +
        util::percentEncode(creds.clientId) +
        "&redirect_uri=" + util::percentEncode(redirect) +
        "&response_type=code&scope=" +
        util::percentEncode("https://www.googleapis.com/auth/youtube.force-ssl") +
        "&access_type=offline&prompt=consent&include_granted_scopes=true&state=" + state;
  {
    std::lock_guard<std::mutex> lock(mu_);
    authUrl_ = url;
  }

  uint16_t port = 0;
  std::string parseError;
  if (!parseLoopbackRedirect(redirect, port, parseError)) {
    setAuthStatus("Open the URL, then paste the authorization code below.");
    return true;
  }

  auto server = std::make_shared<LoopbackServer>();
  std::string listenError;
  if (!server->start(port, listenError)) {
    setAuthStatus(listenError + ". Open the URL, then paste the code below.");
    return true;
  }

  authStop_ = false;
  authBusy_ = true;
  setAuthStatus("Waiting for browser authorization on 127.0.0.1:" + std::to_string(port) + "...");
  authThread_ = std::thread([this, creds, redirect, state, server] {
    std::string code;
    std::string err;
    if (server->waitForCode(authStop_, state, code, err, 300000)) {
      std::string exchangeError;
      if (exchangeCodeBlocking(creds, code, redirect, exchangeError, &authStop_)) {
        setAuthStatus("Authorized. OAuth token saved.");
      } else {
        setAuthStatus("OAuth exchange failed: " + exchangeError);
      }
    } else if (!authStop_.load()) {
      setAuthStatus(err);
    }
    authBusy_ = false;
  });
  return true;
}

void Client::exchangeCode(const Credentials &creds, const std::string &code) {
  cancelAuth();
  if (util::trim(code).empty()) {
    setAuthStatus("Paste the authorization code first.");
    return;
  }
  authStop_ = false;
  authBusy_ = true;
  setAuthStatus("Exchanging authorization code...");
  authThread_ = std::thread([this, creds, c = util::trim(code)] {
    std::string err;
    std::string redirect = creds.redirectUri.empty()
                               ? std::string("http://127.0.0.1:8765")
                               : creds.redirectUri;
    if (exchangeCodeBlocking(creds, c, redirect, err, &authStop_)) {
      setAuthStatus("Authorized. OAuth token saved.");
    } else {
      setAuthStatus("OAuth exchange failed: " + err);
    }
    authBusy_ = false;
  });
}

void Client::cancelAuth() {
  bool wasBusy = authBusy_.exchange(false);
  authStop_ = true;
  if (authThread_.joinable()) authThread_.join();
  authStop_ = false;
  if (wasBusy) setAuthStatus("Authorization cancelled.");
}

bool Client::exchangeCodeBlocking(const Credentials &creds, const std::string &code,
                                  const std::string &redirectUri, std::string &error,
                                  const std::atomic<bool> *cancel) {
  std::string body = "code=" + util::percentEncode(code) +
                     "&client_id=" + util::percentEncode(creds.clientId) +
                     "&redirect_uri=" + util::percentEncode(redirectUri) +
                     "&grant_type=authorization_code";
  if (!creds.clientSecret.empty()) {
    body += "&client_secret=" + util::percentEncode(creds.clientSecret);
  }
  auto res = http::request("https://oauth2.googleapis.com/token",
                           {"Content-Type: application/x-www-form-urlencoded",
                            "Accept: application/json"},
                           body, cancel);
  if (!res.error.empty() || (res.status < 200 || res.status >= 300)) {
    error = tokenError(res);
    return false;
  }
  auto root = json::Value::parse(res.body);
  if (!root) {
    error = "Could not parse token response";
    return false;
  }
  const json::Value *access = root->find("access_token");
  if (!access || !access->isString() || access->string.empty()) {
    error = "Token response did not contain an access token";
    return false;
  }
  Token token;
  token.accessToken = access->string;
  const json::Value *refresh = root->find("refresh_token");
  if (refresh && refresh->isString()) token.refreshToken = refresh->string;
  const json::Value *expires = root->find("expires_in");
  token.expiresAt = static_cast<int64_t>(std::time(nullptr)) +
                    (expires ? expires->integer(3600) : 3600);
  saveToken(token);
  return true;
}

bool Client::refreshTokenBlocking(const Credentials &creds, Token &token,
                                  std::string &error,
                                  const std::atomic<bool> *cancel) const {
  if (token.refreshToken.empty()) {
    error = "No refresh token saved; authorize again.";
    return false;
  }
  std::string body = "client_id=" + util::percentEncode(creds.clientId) +
                     "&refresh_token=" + util::percentEncode(token.refreshToken) +
                     "&grant_type=refresh_token";
  if (!creds.clientSecret.empty()) {
    body += "&client_secret=" + util::percentEncode(creds.clientSecret);
  }
  auto res = http::request("https://oauth2.googleapis.com/token",
                           {"Content-Type: application/x-www-form-urlencoded",
                            "Accept: application/json"},
                           body, cancel);
  if (!res.error.empty() || (res.status < 200 || res.status >= 300)) {
    error = tokenError(res);
    return false;
  }
  auto root = json::Value::parse(res.body);
  if (!root) {
    error = "Could not parse refresh response";
    return false;
  }
  const json::Value *access = root->find("access_token");
  if (!access || !access->isString() || access->string.empty()) {
    error = "Refresh response did not contain an access token";
    return false;
  }
  token.accessToken = access->string;
  const json::Value *refresh = root->find("refresh_token");
  if (refresh && refresh->isString() && !refresh->string.empty()) {
    token.refreshToken = refresh->string;
  }
  const json::Value *expires = root->find("expires_in");
  token.expiresAt = static_cast<int64_t>(std::time(nullptr)) +
                    (expires ? expires->integer(3600) : 3600);
  return true;
}

void Client::connect(const std::string &videoId, const Credentials &creds) {
  disconnect();
  std::string id = util::normalizeVideoId(videoId);
  if (id.empty()) {
    setChatStatus("Enter a YouTube video ID or URL");
    return;
  }
  Token current = this->token();
  {
    std::lock_guard<std::mutex> lock(mu_);
    inbox_.clear();
    chatStatus_ = "Connecting to YouTube...";
  }
  chatTransport_.store(static_cast<int>(Transport::None));
  chatStop_ = false;
  chatRunning_ = true;
  chatThread_ = std::thread(&Client::chatWorker, this, id, creds, current);
}

void Client::disconnect(const std::string &status) {
  chatStop_ = true;
  chatWake_.notify_all();
  if (chatThread_.joinable()) chatThread_.join();
  chatRunning_ = false;
  chatTransport_.store(static_cast<int>(Transport::None));
  setChatStatus(status);
}

yt::Transport Client::chatTransport() const {
  return static_cast<Transport>(chatTransport_.load());
}

void Client::pushMessage(Message msg) {
  std::lock_guard<std::mutex> lock(mu_);
  inbox_.push_back(std::move(msg));
  if (inbox_.size() > 1000) inbox_.erase(inbox_.begin(), inbox_.begin() + 500);
}

std::vector<Message> Client::drainMessages() {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<Message> out = std::move(inbox_);
  inbox_.clear();
  return out;
}

bool Client::tryInnerTubeChat(const std::string &videoId, std::string &error) {
  constexpr const char *kWebUserAgent =
      "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
      "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

  auto page = http::request(
      "https://www.youtube.com/live_chat?v=" + util::percentEncode(videoId) +
          "&is_popout=1",
      {"User-Agent: " + std::string(kWebUserAgent),
       "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
       "Accept-Language: en-US,en;q=0.9",
       "Cookie: CONSENT=YES+1; SOCS=CAI"},
      {}, &chatStop_);
  if (chatStop_.load()) return true;
  if (!page.ok()) {
    error = "web chat page HTTP " + std::to_string(page.status);
    return false;
  }

  std::string continuation;
  if (!findLiveChatContinuationFromHtml(page.body, continuation)) {
    error = "no public web chat found";
    return false;
  }

  // Read the web client key and version from the page at runtime; never
  // embed API keys in source.
  std::string apiKey = extractJsonStringField(page.body, "INNERTUBE_API_KEY");
  std::string clientVersion =
      extractJsonStringField(page.body, "INNERTUBE_CLIENT_VERSION");
  if (apiKey.empty()) {
    error = "web chat API key missing from page";
    return false;
  }
  if (clientVersion.empty()) {
    error = "web chat client version missing";
    return false;
  }

  const std::string url =
      "https://www.youtube.com/youtubei/v1/live_chat/get_live_chat?key=" +
      util::percentEncode(apiKey) + "&prettyPrint=false";
  std::vector<std::string> headers = {
      "Content-Type: application/json",
      "Accept: application/json",
      "User-Agent: " + std::string(kWebUserAgent),
      "Accept-Language: en-US,en;q=0.9",
      "Origin: https://www.youtube.com",
      "Referer: https://www.youtube.com/watch?v=" + videoId,
      "X-YouTube-Client-Name: 1",
      "X-YouTube-Client-Version: " + clientVersion,
      "Cookie: CONSENT=YES+1; SOCS=CAI"};
  auto requestBody = [&](const std::string &token) {
    return std::string(
               "{\"context\":{\"client\":{\"clientName\":\"WEB\","
               "\"clientVersion\":\"") +
           jsonEscape(clientVersion) +
           "\",\"hl\":\"en\",\"gl\":\"US\"}},\"continuation\":\"" +
           jsonEscape(token) + "\"}";
  };

  std::unordered_set<std::string> seenIds;
  int consecutiveFailures = 0;
  while (!chatStop_.load()) {
    auto res = http::request(url, headers, requestBody(continuation), &chatStop_);
    if (chatStop_.load()) return true;

    if (!res.ok()) {
      error = "web chat HTTP " + std::to_string(res.status);
      if (++consecutiveFailures < 3) {
        setChatStatus("Web chat retrying (" + error + ")...");
        sleepInterruptible(chatStop_, chatWake_, chatWakeMu_, 1500);
        continue;
      }
      return false;
    }

    auto root = json::Value::parse(res.body);
    if (!root) {
      error = "web chat response parse failed";
      if (++consecutiveFailures < 3) {
        sleepInterruptible(chatStop_, chatWake_, chatWakeMu_, 1500);
        continue;
      }
      return false;
    }

    const json::Value *contents = root->find("continuationContents");
    const json::Value *chat =
        contents ? contents->find("liveChatContinuation") : nullptr;
    if (!chat) {
      const json::Value *err = root->find("error");
      const json::Value *msg = err ? err->find("message") : nullptr;
      error = (msg && msg->isString() && !msg->string.empty())
                  ? msg->string
                  : "web chat response missing continuation";
      if (++consecutiveFailures < 3) {
        sleepInterruptible(chatStop_, chatWake_, chatWakeMu_, 1500);
        continue;
      }
      return false;
    }
    consecutiveFailures = 0;

    int batchCount = 0;
    const json::Value *actions = chat->find("actions");
    if (actions && actions->isArray()) {
      for (const auto &action : actions->array) {
        Message msg;
        if (!parseInnerTubeChatAction(action, msg)) continue;
        if (!msg.id.empty() && !seenIds.insert(msg.id).second) continue;
        pushMessage(std::move(msg));
        batchCount++;
      }
    }

    std::string next;
    int timeoutMs = 1000;
    if (!nextInnerTubeContinuation(*chat, next, timeoutMs)) {
      setChatStatus("Live chat ended.");
      return true;
    }
    continuation = std::move(next);

    std::string status = "Live chat connected (web · no API quota)";
    if (batchCount > 0) status += " · " + std::to_string(batchCount) + " new";
    else status += " · waiting";
    setChatStatus(status);

    // The web continuation advertises a keep-alive timeout (often 10s), but
    // polling once a second keeps chat latency low at zero API quota.
    const int waitMs = (std::max)(500, (std::min)(timeoutMs, 1000));
    sleepInterruptible(chatStop_, chatWake_, chatWakeMu_, waitMs);
  }
  return true;
}

bool Client::tryOfficialApiChat(const std::string &videoId, Credentials creds,
                                Token token, std::string &error) {
  if (token.accessToken.empty() && token.refreshToken.empty()) {
    error = "not authorized";
    return false;
  }

  auto refresh = [&]() -> bool {
    std::string err;
    if (!refreshTokenBlocking(creds, token, err, &chatStop_)) {
      if (!chatStop_.load()) error = "OAuth refresh failed: " + err;
      return false;
    }
    saveToken(token);
    return true;
  };

  if (token.accessToken.empty() ||
      (token.expiresAt > 0 && std::time(nullptr) >= token.expiresAt - 120)) {
    if (!refresh()) return false;
  }

  // Quota gate before the resolve call (videos.list = 1 unit).
  {
    Quota q;
    {
      std::lock_guard<std::mutex> lock(mu_);
      quota_.resetIfExpired(static_cast<int64_t>(std::time(nullptr)));
      q = quota_;
    }
    if (q.remaining() < Quota::kCostVideosList + Quota::kCostLiveChatList) {
      error = quotaBlockedMessage(q);
      return false;
    }
  }

  setChatStatus("Resolving live chat for " + videoId + "...");
  auto videos = http::request(
      "https://www.googleapis.com/youtube/v3/videos?part=liveStreamingDetails&id=" +
          util::percentEncode(videoId),
      {"Authorization: Bearer " + token.accessToken, "Accept: application/json"},
      {}, &chatStop_);
  if (chatStop_.load()) return true;
  {
    std::lock_guard<std::mutex> lock(mu_);
    quota_.spend(Quota::kCostVideosList);
  }
  if (!videos.ok()) {
    auto vj = json::Value::parse(videos.body);
    std::string reason = apiReason(vj ? &*vj : nullptr);
    if (reason == "quotaExceeded" || reason == "dailyLimitExceeded") {
      std::lock_guard<std::mutex> lock(mu_);
      quota_.used = Quota::kBudget;
      error = "YouTube API quota exceeded for this project. " + quotaBlockedMessage(quota_);
      return false;
    }
    error = "YouTube: " + videos.errorText();
    return false;
  }
  auto videosJson = json::Value::parse(videos.body);
  const json::Value *videoItem = videosJson ? videosJson->find("items") : nullptr;
  if (!videoItem || !videoItem->isArray() || videoItem->array.empty()) {
    error = "Video not found or not live: " + videoId;
    return false;
  }
  const json::Value *chatId =
      json::path(&videoItem->array[0], {"liveStreamingDetails", "activeLiveChatId"});
  if (!chatId || !chatId->isString() || chatId->string.empty()) {
    error = "No active live chat. Is the stream live and chat enabled?";
    return false;
  }

  const std::string liveChatId = chatId->string;
  std::string pageToken;
  bool firstPage = true;
  bool forceRefresh = false;
  int consecutive401 = 0;
  // streamList pushes messages over a ~10s server-held connection (see
  // liveChatMessages.streamList docs). Each open/reconnect is one API call
  // (5 units). Reconnect promptly after a normal server close so new chat
  // messages show up with low latency; the hard quota gate below stops before
  // the rolling 24h budget can ever be exceeded.
  constexpr int kHealthyReconnectMs = 500;
  constexpr int kUnhealthyReconnectMs = 5000;

  auto budgetStatus = [&]() -> std::string {
    Quota q;
    {
      std::lock_guard<std::mutex> lock(mu_);
      q = quota_;
    }
    return " · quota " + std::to_string(q.remaining()) + "/" +
           std::to_string(Quota::kBudget) + " left";
  };

  while (!chatStop_.load()) {
    if (forceRefresh ||
        (token.expiresAt > 0 && std::time(nullptr) >= token.expiresAt - 120)) {
      forceRefresh = false;
      if (!refresh()) return false;
    }

    // --- quota gate (hard stop, never exceed) ---
    Quota qSnap;
    {
      std::lock_guard<std::mutex> lock(mu_);
      quota_.resetIfExpired(static_cast<int64_t>(std::time(nullptr)));
      qSnap = quota_;
    }
    if (qSnap.remaining() < Quota::kCostLiveChatList) {
      error = quotaBlockedMessage(qSnap);
      return false;
    }

    std::string url =
        "https://www.googleapis.com/youtube/v3/liveChat/messages/stream"
        "?part=snippet,authorDetails&maxResults=200&liveChatId=" +
        util::percentEncode(liveChatId);
    if (!pageToken.empty()) url += "&pageToken=" + util::percentEncode(pageToken);

    std::string buffer;
    bool gotMessage = false;
    bool gotOffline = false;
    std::string offlineStatus;
    int batchCount = 0;

    auto processBuffer = [&]() -> bool {
      // streamList delivers one or more JSON objects over the connection.
      // Parse complete top-level objects incrementally as they arrive.
      for (;;) {
        size_t start = buffer.find('{');
        if (start == std::string::npos) {
          buffer.clear();
          return true;
        }
        if (start > 0) buffer.erase(0, start);
        int depth = 0;
        bool inString = false;
        bool escape = false;
        size_t end = std::string::npos;
        for (size_t i = 0; i < buffer.size(); i++) {
          char c = buffer[i];
          if (inString) {
            if (escape) { escape = false; continue; }
            if (c == '\\') { escape = true; continue; }
            if (c == '"') inString = false;
            continue;
          }
          if (c == '"') { inString = true; continue; }
          if (c == '{') depth++;
          else if (c == '}') {
            depth--;
            if (depth == 0) { end = i; break; }
          }
        }
        if (end == std::string::npos) {
          if (buffer.size() > 2 * 1024 * 1024) buffer.clear(); // safety cap
          return true; // need more data
        }
        std::string obj = buffer.substr(0, end + 1);
        buffer.erase(0, end + 1);

        auto root = json::Value::parse(obj);
        if (!root) continue;
        gotMessage = true;

        const json::Value *offline = root->find("offlineAt");
        if (offline && offline->isString() && !offline->string.empty()) {
          gotOffline = true;
          offlineStatus = "Live chat ended." + budgetStatus();
          return false; // abort stream
        }

        const json::Value *next = root->find("nextPageToken");
        if (next && next->isString() && !next->string.empty()) pageToken = next->string;

        const json::Value *items = root->find("items");
        if (items && items->isArray()) {
          if (!firstPage) {
            for (const auto &item : items->array) {
              const json::Value *snippet = item.find("snippet");
              if (!snippet) continue;
              const json::Value *text = snippet->find("displayMessage");
              if (!text || !text->isString() || text->string.empty()) continue;
              Message msg;
              const json::Value *id = item.find("id");
              if (id && id->isString()) msg.id = id->string;
              const json::Value *author = json::path(&item, {"authorDetails", "displayName"});
              if (author && author->isString()) msg.author = author->string;
              msg.text = text->string;
              pushMessage(std::move(msg));
              batchCount++;
            }
          }
          firstPage = false;
        }

        std::string status = "Live chat connected (official API)";
        if (batchCount > 0) status += " · " + std::to_string(batchCount) + " new";
        else status += " · waiting";
        status += budgetStatus();
        setChatStatus(status);
      }
    };

    const auto streamStart = std::chrono::steady_clock::now();
    auto res = http::streamRequest(
        url,
        {"Authorization: Bearer " + token.accessToken, "Accept: application/json"},
        &chatStop_,
        [&](const char *data, size_t n) -> bool {
          if (chatStop_.load()) return false;
          buffer.append(data, n);
          return processBuffer();
        });
    const int64_t streamMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - streamStart)
                                 .count();

    if (chatStop_.load()) return true;

    // Count the request against the local budget regardless of outcome.
    {
      std::lock_guard<std::mutex> lock(mu_);
      quota_.spend(Quota::kCostLiveChatList);
    }

    if (gotOffline) {
      setChatStatus(offlineStatus);
      return true;
    }

    if (res.status == 401) {
      consecutive401++;
      if (consecutive401 > 10) {
        error = "Repeated 401 Unauthorized from YouTube; check OAuth credentials.";
        return false;
      }
      forceRefresh = true;
      setChatStatus("Access token expired; refreshing..." + budgetStatus());
      sleepInterruptible(chatStop_, chatWake_, chatWakeMu_, 2000);
      continue;
    }
    consecutive401 = 0;

    if (!res.ok()) {
      auto root = json::Value::parse(buffer.empty() ? res.body : buffer);
      std::string reason = apiReason(root ? &*root : nullptr);
      if (reason == "quotaExceeded" || reason == "dailyLimitExceeded" ||
          reason == "quotaExceededDaily") {
        Quota q;
        {
          std::lock_guard<std::mutex> lock(mu_);
          quota_.used = Quota::kBudget;
          q = quota_;
        }
        error = "YouTube API quota exceeded for this project. " + quotaBlockedMessage(q);
        return false;
      }
      if (reason == "rateLimitExceeded" || reason == "userRateLimitExceeded" ||
          res.status == 403) {
        setChatStatus("YouTube rate/permission limit (HTTP " +
                      std::to_string(res.status) + "); backing off..." + budgetStatus());
        sleepInterruptible(chatStop_, chatWake_, chatWakeMu_, 60000);
        continue;
      }
      // A clean server-side close after ~10s is normal for streamList. If we
      // already received a valid payload (got pageToken/items), treat as a
      // normal rotation and reconnect below. Only back off on real errors with
      // no usable payload.
      if (!gotMessage) {
        if (res.status >= 500) {
          setChatStatus("YouTube temporarily unavailable; retrying..." + budgetStatus());
          sleepInterruptible(chatStop_, chatWake_, chatWakeMu_, 15000);
          continue;
        }
        // No payload at all: could be a hard error. Back off a bit but don't
        // spin; the quota gate below still applies.
        std::string msg = res.errorText();
        if (msg.empty()) msg = "stream ended without data (HTTP " + std::to_string(res.status) + ")";
        setChatStatus("Live chat: " + msg + budgetStatus());
        sleepInterruptible(chatStop_, chatWake_, chatWakeMu_, kUnhealthyReconnectMs);
        continue;
      }
    }

    Quota qAfter;
    {
      std::lock_guard<std::mutex> lock(mu_);
      qAfter = quota_;
    }
    if (qAfter.remaining() < Quota::kCostLiveChatList) {
      error = quotaBlockedMessage(qAfter);
      return false;
    }

    // A healthy stream runs for several seconds and/or returned a payload.
    // Reconnect promptly; back off on instant closes/errors so they cannot
    // drain the quota budget in a tight loop.
    const bool healthy = streamMs >= 2000 && (gotMessage || res.ok());
    const int waitMs = healthy ? kHealthyReconnectMs : kUnhealthyReconnectMs;
    if (gotMessage || res.ok()) {
      setChatStatus(std::string("Live chat connected (official API)") +
                    " · reconnecting in " + std::to_string((waitMs + 500) / 1000) + "s" +
                    budgetStatus());
    }
    sleepInterruptible(chatStop_, chatWake_, chatWakeMu_, waitMs);
  }
  return true;
}

void Client::chatWorker(std::string videoId, Credentials creds, Token token) {
  struct Finish {
    std::atomic<bool> &flag;
    std::atomic<int> &transport;
    ~Finish() {
      flag = false;
      transport.store(static_cast<int>(Transport::None));
    }
  } finish{chatRunning_, chatTransport_};

  const bool webOn = webEnabled_.load();
  const bool apiOn = apiEnabled_.load();
  if (!webOn && !apiOn) {
    setChatStatus("No YouTube chat methods enabled. Enable one in Setup.");
    return;
  }

  std::string webError;
  std::string apiError;

  auto tryWeb = [&]() -> bool {
    if (!webOn) return false;
    chatTransport_.store(static_cast<int>(Transport::Web));
    return tryInnerTubeChat(videoId, webError);
  };
  auto tryApi = [&]() -> bool {
    if (!apiOn) return false;
    if (token.accessToken.empty() && token.refreshToken.empty()) {
      apiError = "not authorized";
      return false;
    }
    chatTransport_.store(static_cast<int>(Transport::Api));
    return tryOfficialApiChat(videoId, creds, token, apiError);
  };

  if (preferApi_.load()) {
    if (tryApi()) return;
    if (chatStop_.load()) return;
    if (tryWeb()) return;
  } else {
    if (tryWeb()) return;
    if (chatStop_.load()) return;
    if (tryApi()) return;
  }
  if (chatStop_.load()) return;

  std::string msg = "YouTube chat unavailable";
  if (webOn && !webError.empty()) msg += " · web: " + webError;
  if (apiOn && !apiError.empty()) {
    msg += " · API: " + apiError;
    if (apiError == "not authorized") msg += " (authorize for API fallback)";
  }
  setChatStatus(msg);
}

void Client::poll() {
  if (authThread_.joinable() && !authBusy_.load()) authThread_.join();
  if (chatThread_.joinable() && !chatRunning_.load()) chatThread_.join();
}

}  // namespace yt
