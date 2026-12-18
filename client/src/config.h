#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cfg {

enum class MatchMode { Exact, Contains };

struct Mapping {
  bool enabled = true;
  std::string match;
  MatchMode mode = MatchMode::Exact;
  uint16_t buttons = 0;
  int x = 0;  // -100..100, right positive
  int y = 0;  // -100..100, up positive
  int durationMs = 200;

  bool matches(std::string_view message) const;
  std::string actionLabel() const;
};

struct AppConfig {
  static std::vector<Mapping> defaultMappings();

  std::string serialPort;
  std::string videoId;
  std::string clientId;
  std::string clientSecret;
  std::string redirectUri = "http://127.0.0.1:8765";
  std::string accessToken;
  std::string refreshToken;
  int64_t tokenExpiry = 0;
  // YouTube chat connection priority: false = web live chat first,
  // true = official OAuth Data API first. The other method is the fallback.
  bool youtubeApiFirst = false;
  bool youtubeWebEnabled = true;
  bool youtubeApiEnabled = true;
  // YouTube Data API quota budget (rolling 24h window, persisted).
  // Default project quota is 10,000 units/day; we budget 9,500 to leave
  // headroom for other tools sharing the same GCP project.
  int64_t quotaWindowStart = 0;  // Unix epoch seconds
  int quotaUsed = 0;             // units consumed in current window
  std::vector<Mapping> mappings = defaultMappings();
  int windowW = 560;
  int windowH = 720;
};

bool load(AppConfig &config, const std::string &path, std::string &error);
bool save(const AppConfig &config, const std::string &path, std::string &error);

}  // namespace cfg
