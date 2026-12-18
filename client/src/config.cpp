#include "config.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "common.h"
#include "controller.h"

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace cfg {
namespace {

std::vector<std::string> splitTabs(const std::string &s) {
  std::vector<std::string> out;
  size_t start = 0;
  for (;;) {
    size_t p = s.find('\t', start);
    if (p == std::string::npos) {
      out.push_back(s.substr(start));
      break;
    }
    out.push_back(s.substr(start, p - start));
    start = p + 1;
  }
  return out;
}

Mapping defaultRow(std::string match, uint16_t buttons, int x, int y, int duration) {
  Mapping m;
  m.match = std::move(match);
  m.buttons = buttons;
  m.x = x;
  m.y = y;
  m.durationMs = duration;
  return m;
}

}  // namespace

bool Mapping::matches(std::string_view message) const {
  if (!enabled || match.empty()) return false;
  std::string msg = util::trim(message);
  if (mode == MatchMode::Exact) return util::iequals(msg, match);
  return util::lower(msg).find(util::lower(match)) != std::string::npos;
}

std::string Mapping::actionLabel() const {
  if (buttons == 0 && x == 0 && y == 0) return "neutral";
  std::string out = ctrl::maskLabel(buttons);
  if (x != 0 || y != 0) {
    if (out == "none") out.clear();
    else out += " + ";
    out += "stick(" + std::to_string(x) + "," + std::to_string(y) + ")";
  }
  if (out.empty()) out = "neutral";
  return out;
}

std::vector<Mapping> AppConfig::defaultMappings() {
  using ctrl::Button;
  std::vector<Mapping> out;
  auto add = [&](const char *match, Button b) {
    out.push_back(defaultRow(match, ctrl::bit(b), 0, 0, 150));
  };
  add("a", Button::A);
  add("b", Button::B);
  add("z", Button::Z);
  add("start", Button::Start);
  add("dpad up", Button::DUp);
  add("dpad down", Button::DDown);
  add("dpad left", Button::DLeft);
  add("dpad right", Button::DRight);
  add("l", Button::L);
  add("r", Button::R);
  add("c up", Button::CUp);
  add("c down", Button::CDown);
  add("c left", Button::CLeft);
  add("c right", Button::CRight);
  out.push_back(defaultRow("up", 0, 0, 100, 350));
  out.push_back(defaultRow("down", 0, 0, -100, 350));
  out.push_back(defaultRow("left", 0, -100, 0, 350));
  out.push_back(defaultRow("right", 0, 100, 0, 350));
  out.push_back(defaultRow("neutral", 0, 0, 0, 200));
  return out;
}

bool load(AppConfig &config, const std::string &path, std::string &error) {
  error.clear();
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) return true;

  std::ifstream in(path);
  if (!in) {
    error = "Cannot read " + path;
    return false;
  }

  config = AppConfig{};
  config.mappings.clear();

  std::string line;
  int lineNo = 0;
  while (std::getline(in, line)) {
    lineNo++;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = line.substr(0, eq);
    std::string value = line.substr(eq + 1);

    if (key == "serial_port") config.serialPort = util::unescapeField(value);
    else if (key == "video_id") config.videoId = util::unescapeField(value);
    else if (key == "client_id") config.clientId = util::unescapeField(value);
    else if (key == "client_secret") config.clientSecret = util::unescapeField(value);
    else if (key == "redirect_uri") config.redirectUri = util::unescapeField(value);
    else if (key == "access_token") config.accessToken = util::unescapeField(value);
    else if (key == "refresh_token") config.refreshToken = util::unescapeField(value);
    else if (key == "token_expiry") config.tokenExpiry = std::atoll(value.c_str());
    else if (key == "youtube_api_first")
      config.youtubeApiFirst = (value == "1" || value == "true" || value == "api");
    else if (key == "youtube_web_enabled")
      config.youtubeWebEnabled = !(value == "0" || value == "false" || value == "off");
    else if (key == "youtube_api_enabled")
      config.youtubeApiEnabled = !(value == "0" || value == "false" || value == "off");
    else if (key == "quota_window_start") config.quotaWindowStart = std::atoll(value.c_str());
    else if (key == "quota_used") config.quotaUsed = (std::max)(0, std::atoi(value.c_str()));
    else if (key == "window_w") config.windowW = (std::max)(360, std::atoi(value.c_str()));
    else if (key == "window_h") config.windowH = (std::max)(420, std::atoi(value.c_str()));
    else if (key == "mapping") {
      auto f = splitTabs(value);
      if (f.size() != 7) {
        error = "Ignored malformed mapping at line " + std::to_string(lineNo);
        continue;
      }
      Mapping m;
      m.enabled = f[0] != "0";
      m.mode = f[1] == "contains" ? MatchMode::Contains : MatchMode::Exact;
      m.match = util::unescapeField(f[2]);
      m.buttons = static_cast<uint16_t>(std::strtoul(f[3].c_str(), nullptr, 16));
      m.x = util::clampInt(std::atoi(f[4].c_str()), -100, 100);
      m.y = util::clampInt(std::atoi(f[5].c_str()), -100, 100);
      m.durationMs = util::clampInt(std::atoi(f[6].c_str()), 0, 60000);
      config.mappings.push_back(std::move(m));
    }
  }
  return true;
}

bool save(const AppConfig &config, const std::string &path, std::string &error) {
  error.clear();
  std::error_code ec;
  std::filesystem::path p(path);
  if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);

  std::filesystem::path tmp = p;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out) {
      error = "Cannot write " + tmp.string();
      return false;
    }
    out << "# crumbtroller client. Contains OAuth tokens; keep private.\n";
    out << "serial_port=" << util::escapeField(config.serialPort) << "\n";
    out << "video_id=" << util::escapeField(config.videoId) << "\n";
    out << "client_id=" << util::escapeField(config.clientId) << "\n";
    out << "client_secret=" << util::escapeField(config.clientSecret) << "\n";
    out << "redirect_uri=" << util::escapeField(config.redirectUri) << "\n";
    out << "access_token=" << util::escapeField(config.accessToken) << "\n";
    out << "refresh_token=" << util::escapeField(config.refreshToken) << "\n";
    out << "token_expiry=" << config.tokenExpiry << "\n";
    out << "youtube_api_first=" << (config.youtubeApiFirst ? 1 : 0) << "\n";
    out << "youtube_web_enabled=" << (config.youtubeWebEnabled ? 1 : 0) << "\n";
    out << "youtube_api_enabled=" << (config.youtubeApiEnabled ? 1 : 0) << "\n";
    out << "quota_window_start=" << config.quotaWindowStart << "\n";
    out << "quota_used=" << config.quotaUsed << "\n";
    out << "window_w=" << config.windowW << "\n";
    out << "window_h=" << config.windowH << "\n";
    for (const auto &m : config.mappings) {
      out << "mapping=" << (m.enabled ? "1" : "0") << '\t'
          << (m.mode == MatchMode::Contains ? "contains" : "exact") << '\t'
          << util::escapeField(m.match) << '\t'
          << std::hex << m.buttons << std::dec << '\t'
          << m.x << '\t' << m.y << '\t' << m.durationMs << "\n";
    }
    out.flush();
    if (!out) {
      error = "Failed writing " + tmp.string();
      return false;
    }
  }

  std::filesystem::rename(tmp, p, ec);
  if (ec) {
    // Windows cannot replace an existing file with rename().
    std::filesystem::remove(p, ec);
    ec.clear();
    std::filesystem::rename(tmp, p, ec);
  }
  if (ec) {
    error = "Cannot replace " + path + ": " + ec.message();
    return false;
  }
#ifndef _WIN32
  ::chmod(path.c_str(), S_IRUSR | S_IWUSR);
#endif
  return true;
}

}  // namespace cfg
