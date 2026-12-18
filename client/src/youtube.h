#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace yt {

// Quota accounting (YouTube Data API v3, per GCP project).
// Quota is shared across all users of the same OAuth client project and
// resets at midnight Pacific Time. We track a conservative local rolling
// 24-hour budget so the client NEVER exceeds the configured ceiling.
struct Quota {
  static constexpr int kDefaultDaily = 10000;      // Google project default
  static constexpr int kSafetyReserve = 500;       // headroom for shared use
  static constexpr int kBudget = kDefaultDaily - kSafetyReserve;  // 9500
  static constexpr int kCostVideosList = 1;
  static constexpr int kCostLiveChatList = 5;      // per streamList connection (or list request)

  int64_t windowStart = 0;  // Unix epoch seconds (rolling 24h)
  int used = 0;

  void resetIfExpired(int64_t nowSec);
  int remaining() const;
  bool canSpend(int cost, int64_t nowSec);
  void spend(int cost);
};

struct Credentials {
  std::string clientId;
  std::string clientSecret;
  std::string redirectUri = "http://127.0.0.1:8765";
};

struct Token {
  std::string accessToken;
  std::string refreshToken;
  int64_t expiresAt = 0;  // Unix epoch seconds

  bool empty() const { return accessToken.empty(); }
};

struct Message {
  std::string id;
  std::string author;
  std::string text;
};

enum class Transport { None = 0, Web = 1, Api = 2 };

class Client {
 public:
  Client();
  ~Client();

  Client(const Client &) = delete;
  Client &operator=(const Client &) = delete;

  void setToken(const Token &token);
  Token token() const;
  void clearToken();

  void setQuota(const Quota &q);
  Quota quota() const;

  // Starts the OAuth loopback flow. The returned URL must be opened by the UI.
  // If the redirect URI is not loopback, the caller can use exchangeCode().
  bool beginAuth(const Credentials &creds, std::string &url, std::string &error);
  void exchangeCode(const Credentials &creds, const std::string &code);
  void cancelAuth();
  bool authBusy() const { return authBusy_.load(); }
  std::string authStatus() const;
  std::string authUrl() const;

  // Connection priority: false tries YouTube web chat first, true tries the
  // official OAuth Data API first. The other enabled method is the fallback.
  void setPreferApi(bool preferApi) { preferApi_.store(preferApi); }
  bool preferApi() const { return preferApi_.load(); }
  void setWebEnabled(bool enabled) { webEnabled_.store(enabled); }
  bool webEnabled() const { return webEnabled_.load(); }
  void setApiEnabled(bool enabled) { apiEnabled_.store(enabled); }
  bool apiEnabled() const { return apiEnabled_.load(); }

  void connect(const std::string &videoId, const Credentials &creds);
  void disconnect(const std::string &status = "Disconnected");
  bool chatRunning() const { return chatRunning_.load(); }
  Transport chatTransport() const;
  std::string chatStatus() const;
  std::vector<Message> drainMessages();

  // Joins finished worker threads. Call once per UI frame.
  void poll();

 private:
  bool exchangeCodeBlocking(const Credentials &creds, const std::string &code,
                            const std::string &redirectUri, std::string &error,
                            const std::atomic<bool> *cancel = nullptr);
  bool refreshTokenBlocking(const Credentials &creds, Token &token, std::string &error,
                            const std::atomic<bool> *cancel = nullptr) const;
  void saveToken(const Token &token);
  void setAuthStatus(const std::string &status);
  void setChatStatus(const std::string &status);
  void chatWorker(std::string videoId, Credentials creds, Token token);
  bool tryInnerTubeChat(const std::string &videoId, std::string &error);
  bool tryOfficialApiChat(const std::string &videoId, Credentials creds,
                          Token token, std::string &error);
  void pushMessage(Message msg);

  mutable std::mutex mu_;
  Token token_;
  Quota quota_;
  std::string authStatus_;
  std::string authUrl_;
  std::string chatStatus_;
  std::vector<Message> inbox_;

  std::atomic<bool> authBusy_{false};
  std::atomic<bool> chatRunning_{false};
  std::atomic<bool> preferApi_{false};
  std::atomic<bool> webEnabled_{true};
  std::atomic<bool> apiEnabled_{true};
  std::atomic<int> chatTransport_{0};
  std::atomic<bool> authStop_{false};
  std::atomic<bool> chatStop_{false};
  std::condition_variable chatWake_;
  std::mutex chatWakeMu_;

  std::thread authThread_;
  std::thread chatThread_;
};

}  // namespace yt
