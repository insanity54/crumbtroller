#include "app.h"

#include <SDL.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "common.h"
#include "imgui.h"
#include "imgui_stdlib.h"

namespace {

ImVec4 okColor() { return ImVec4(0.40f, 0.85f, 0.55f, 1.0f); }
ImVec4 errorColor() { return ImVec4(0.95f, 0.42f, 0.42f, 1.0f); }
ImVec4 dimColor() { return ImVec4(0.58f, 0.62f, 0.70f, 1.0f); }
ImVec4 accentColor() { return ImVec4(0.29f, 0.87f, 0.50f, 1.0f); }
ImVec4 linkColor() { return ImVec4(0.48f, 0.70f, 1.0f, 1.0f); }
ImVec4 webColor() { return ImVec4(0.36f, 0.85f, 0.52f, 1.0f); }
ImVec4 apiColor() { return ImVec4(0.36f, 0.60f, 1.0f, 1.0f); }

void colorSquare(ImVec4 color, float size = 12.0f) {
  ImVec2 p = ImGui::GetCursorScreenPos();
  float lineH = ImGui::GetTextLineHeight();
  float y = p.y + (lineH - size) * 0.5f;
  ImGui::GetWindowDrawList()->AddRectFilled(
      ImVec2(p.x, y), ImVec2(p.x + size, y + size),
      ImGui::ColorConvertFloat4ToU32(color), 2.0f);
  ImGui::Dummy(ImVec2(size, lineH));
}

bool looksBad(const std::string &s) {
  return s.find("error") != std::string::npos ||
         s.find("failed") != std::string::npos ||
         s.find("not found") != std::string::npos ||
         s.find("No active") != std::string::npos ||
         s.find("not live") != std::string::npos ||
         s.find("denied") != std::string::npos;
}

std::string ellipsize(const std::string &s, size_t max) {
  if (s.size() <= max) return s;
  return s.substr(0, max > 3 ? max - 3 : max) + "...";
}

}  // namespace

App::~App() = default;

bool App::init(std::string configPath, cfg::AppConfig config, std::string &error) {
  configPath_ = std::move(configPath);
  cfg_ = std::move(config);
  manual_ = {};
  refreshPorts();
  if (cfg_.serialPort.empty() && !ports_.empty()) {
    cfg_.serialPort = ports_.front();
    dirty_ = true;
  }
  youtube_.setToken(yt::Token{cfg_.accessToken, cfg_.refreshToken, cfg_.tokenExpiry});
  youtube_.setQuota(yt::Quota{cfg_.quotaWindowStart, cfg_.quotaUsed});
  youtube_.setPreferApi(cfg_.youtubeApiFirst);
  youtube_.setWebEnabled(cfg_.youtubeWebEnabled);
  youtube_.setApiEnabled(cfg_.youtubeApiEnabled);
  if (!controller_.init(error)) return false;
  return true;
}

void App::shutdown() {
  if (serial_.isOpen()) {
    serial_.writeLine("NEUTRAL");
    serial_.close();
  }
  gamepad_.shutdown();
  youtube_.disconnect();
  youtube_.cancelAuth();
  yt::Token token = youtube_.token();
  cfg_.accessToken = token.accessToken;
  cfg_.refreshToken = token.refreshToken;
  cfg_.tokenExpiry = token.expiresAt;
  yt::Quota quota = youtube_.quota();
  cfg_.quotaWindowStart = quota.windowStart;
  cfg_.quotaUsed = quota.used;
  controller_.shutdown();
  saveConfig();
}

void App::setWindowSize(int w, int h) {
  if (w <= 0 || h <= 0) return;
  if (w == cfg_.windowW && h == cfg_.windowH) return;
  cfg_.windowW = w;
  cfg_.windowH = h;
  markDirty(ImGui::GetTime());
}

void App::onFocusLost() {
  manual_ = {};
  actions_.clear();
  gamepad_.suspend();
  focused_ = false;
  if (serial_.isOpen()) serial_.writeLine("NEUTRAL");
  lastSent_ = {};
  forceSend_ = false;
}

void App::onFocusGained() {
  focused_ = true;
  gamepad_.resume();
  forceSend_ = true;
}

void App::markDirty(double now) {
  dirty_ = true;
  lastEdit_ = now;
}

void App::saveConfig() {
  std::string error;
  if (cfg::save(cfg_, configPath_, error)) {
    dirty_ = false;
    configError_.clear();
  } else {
    configError_ = error;
  }
}

void App::refreshPorts() {
  ports_ = listSerialPorts();
  if (cfg_.serialPort.empty() && !ports_.empty()) {
    cfg_.serialPort = ports_.front();
    dirty_ = true;
  }
}

void App::connectSerial() {
  serialError_.clear();
  std::string err;
  if (!serial_.open(cfg_.serialPort, err)) {
    serialError_ = err;
    return;
  }
  lastSerialLine_.clear();
  if (!serial_.writeLine("NEUTRAL")) {
    serialError_ = "Connected, but writing NEUTRAL failed";
  }
  serial_.writeLine("INFO");
  lastSent_ = {};
  lastSend_ = 0.0;
  forceSend_ = true;
}

void App::disconnectSerial() {
  if (serial_.isOpen()) {
    serial_.writeLine("NEUTRAL");
    serial_.close();
  }
  manual_ = {};
  actions_.clear();
  lastSent_ = {};
  forceSend_ = false;
}

void App::pumpSerial() {
  if (!serial_.isOpen()) return;
  std::string line;
  for (int i = 0; i < 32 && serial_.readLine(line); i++) {
    lastSerialLine_ = line;
    if (line.rfind("ERR", 0) == 0) serialError_ = line;
  }
}

void App::sendState(const ctrl::State &state, bool force) {
  if (!serial_.isOpen()) return;
  double now = ImGui::GetTime();
  if (!force && state == lastSent_) return;
  if (!force && (now - lastSend_) < (1.0 / 60.0)) return;

  char line[80];
  std::snprintf(line, sizeof(line), "SET %04X %d %d",
                static_cast<unsigned>(state.buttons), state.x, state.y);
  if (!serial_.writeLine(line)) {
    serialError_ = "Serial write failed; disconnected";
    serial_.close();
    return;
  }
  lastSent_ = state;
  lastSend_ = now;
}

ctrl::State App::effectiveState(double now) {
  actions_.erase(
      std::remove_if(actions_.begin(), actions_.end(),
                     [&](const ActiveAction &a) { return a.expiresAt <= now; }),
      actions_.end());

  uint16_t actionButtons = 0;
  const ctrl::State &padState = gamepad_.state();
  int x = manual_.x + padState.x;
  int y = manual_.y + padState.y;
  for (const auto &a : actions_) {
    actionButtons |= a.buttons;
    x += a.x;
    y += a.y;
  }
  ctrl::State out;
  out.buttons = manual_.buttons | actionButtons | padState.buttons;
  out.x = util::clampInt(x, -100, 100);
  out.y = util::clampInt(y, -100, 100);
  return out;
}

void App::triggerMapping(const cfg::Mapping &m, double now) {
  if (m.buttons == 0 && m.x == 0 && m.y == 0) {
    actions_.clear();
    return;
  }
  double expires = now + (std::max)(20, m.durationMs) / 1000.0;
  for (auto &a : actions_) {
    if (a.buttons == m.buttons && a.x == m.x && a.y == m.y) {
      a.expiresAt = (std::max)(a.expiresAt, expires);
      return;
    }
  }
  if (actions_.size() >= 64) actions_.erase(actions_.begin());
  actions_.push_back(ActiveAction{m.buttons, m.x, m.y, expires});
}

void App::processChat(double now) {
  auto messages = youtube_.drainMessages();
  for (const auto &msg : messages) {
    ChatEntry entry;
    entry.author = msg.author.empty() ? "viewer" : msg.author;
    entry.text = msg.text;
    for (const auto &mapping : cfg_.mappings) {
      if (!mapping.matches(msg.text)) continue;
      triggerMapping(mapping, now);
      entry.match = mapping.actionLabel();
      break;
    }
    chatLog_.push_back(std::move(entry));
    scrollChat_ = true;
  }
  while (chatLog_.size() > 60) chatLog_.pop_front();
}

void App::syncYoutubeToken() {
  yt::Token token = youtube_.token();
  yt::Quota quota = youtube_.quota();
  if (token.accessToken == cfg_.accessToken &&
      token.refreshToken == cfg_.refreshToken &&
      token.expiresAt == cfg_.tokenExpiry &&
      quota.windowStart == cfg_.quotaWindowStart &&
      quota.used == cfg_.quotaUsed) {
    return;
  }
  cfg_.accessToken = token.accessToken;
  cfg_.refreshToken = token.refreshToken;
  cfg_.tokenExpiry = token.expiresAt;
  cfg_.quotaWindowStart = quota.windowStart;
  cfg_.quotaUsed = quota.used;
  markDirty(ImGui::GetTime());
}

void App::syncYoutubeConnection(double now) {
  const bool webOn = cfg_.youtubeWebEnabled;
  const bool apiOn = cfg_.youtubeApiEnabled;
  const bool preferApi = cfg_.youtubeApiFirst;
  const bool hasToken = hasYoutubeToken();
  const bool running = youtube_.chatRunning();

  auto rememberTarget = [&](const std::string &id) {
    ytActiveVideoId_ = id;
    ytActiveWebEnabled_ = webOn;
    ytActiveApiEnabled_ = apiOn;
    ytActivePreferApi_ = preferApi;
    ytActiveHasToken_ = hasToken;
  };

  if (!webOn && !apiOn) {
    if (running || !ytActiveVideoId_.empty() || !ytSynced_) {
      youtube_.disconnect("No YouTube chat methods enabled.");
      rememberTarget({});
    }
    ytSynced_ = true;
    return;
  }

  const std::string id = util::normalizeVideoId(cfg_.videoId);
  if (id.empty()) {
    if (running || !ytActiveVideoId_.empty() || !ytSynced_) {
      youtube_.disconnect("Enter a YouTube video URL or ID");
      rememberTarget({});
    }
    ytSynced_ = true;
    return;
  }
  ytSynced_ = true;

  const bool methodsChanged =
      webOn != ytActiveWebEnabled_ || apiOn != ytActiveApiEnabled_ ||
      preferApi != ytActivePreferApi_ || hasToken != ytActiveHasToken_;
  const bool idChanged = id != ytActiveVideoId_;

  // Wait for typing in the video field to settle before reconnecting.
  if (idChanged && !methodsChanged && now - videoIdEditAt_ < 0.75) return;

  if (running) {
    if (!methodsChanged && !idChanged) return;
    youtube_.disconnect("Reconnecting to YouTube...");
  } else if (!methodsChanged && !idChanged && now < ytNextAttemptAt_) {
    return;
  }

  rememberTarget(id);
  ytNextAttemptAt_ = now + 5.0;
  youtube_.connect(id, credentials());
}

yt::Credentials App::credentials() const {
  yt::Credentials c;
  c.clientId = cfg_.clientId;
  c.clientSecret = cfg_.clientSecret;
  c.redirectUri = cfg_.redirectUri.empty() ? "http://127.0.0.1:8765" : cfg_.redirectUri;
  return c;
}

bool App::hasYoutubeToken() const {
  yt::Token token = youtube_.token();
  return !token.accessToken.empty() || !token.refreshToken.empty();
}

bool App::startAuth() {
  uiError_.clear();
  std::string url;
  std::string error;
  if (!youtube_.beginAuth(credentials(), url, error)) {
    uiError_ = error;
    return false;
  }
  authUrl_ = url;
  if (!url.empty() && SDL_OpenURL(url.c_str()) != 0) {
    uiError_ = std::string("Could not open browser: ") + SDL_GetError();
  }
  return true;
}

void App::frame() {
  double now = ImGui::GetTime();
  gamepad_.update();
  youtube_.poll();
  pumpSerial();
  processChat(now);
  syncYoutubeToken();
  syncYoutubeConnection(now);

  ctrl::State effective = effectiveState(now);

  ImGuiIO &io = ImGui::GetIO();
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                           ImGuiWindowFlags_NoBringToFrontOnFocus |
                           ImGuiWindowFlags_NoScrollbar;
  ImGui::Begin("##root", nullptr, flags);

  drawNav();
  drawSerialBar();
  ImGui::Separator();

  drawWorkspace(effective, now);

  if (!configError_.empty()) {
    ImGui::TextColored(errorColor(), "Config: %s", configError_.c_str());
  }
  if (!uiError_.empty()) {
    ImGui::TextColored(errorColor(), "%s", ellipsize(uiError_, 96).c_str());
  }

  ImGui::End();

  ctrl::State toSend = effectiveState(now);
  sendState(toSend, forceSend_);
  forceSend_ = false;

  if (dirty_ && (now - lastEdit_) > 1.0) saveConfig();
}

void App::drawWorkspace(ctrl::State effective, double now) {
  const int visible = (showController_ ? 1 : 0) + (showChat_ ? 1 : 0) +
                      (showSetup_ ? 1 : 0);
  if (visible == 0) {
    ImGui::TextDisabled("Enable a tab above to show a column.");
    return;
  }
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const float colW =
      (std::max)(80.0f, (avail.x - spacing * static_cast<float>(visible - 1)) /
                            static_cast<float>(visible));
  const float colH = (std::max)(80.0f, avail.y);
  bool first = true;
  auto column = [&](const char *id, ImGuiWindowFlags flags) {
    if (!first) ImGui::SameLine();
    first = false;
    ImGui::BeginChild(id, ImVec2(colW, colH), true,
                      flags | ImGuiWindowFlags_NoMove);
  };

  if (showController_) {
    column("##controllerColumn", ImGuiWindowFlags_NoScrollbar);
    drawDashboard(effective);
    ImGui::EndChild();
  }
  if (showChat_) {
    column("##chatColumn", 0);
    drawChat(effective);
    ImGui::EndChild();
  }
  if (showSetup_) {
    column("##setupColumn", 0);
    drawSetup(now);
    ImGui::EndChild();
  }
}

void App::drawNav() {
  if (ImGui::Selectable("Controller", showController_, 0, ImVec2(94, 0))) {
    showController_ = !showController_;
  }
  ImGui::SameLine(0, 4);
  if (ImGui::Selectable("Chat", showChat_, 0, ImVec2(58, 0))) {
    showChat_ = !showChat_;
  }
  ImGui::SameLine(0, 4);
  if (ImGui::Selectable("Setup", showSetup_, 0, ImVec2(64, 0))) {
    showSetup_ = !showSetup_;
  }
  ImGui::SameLine(0, 12);
  if (serial_.isOpen()) {
    ImGui::TextColored(okColor(), "N64 link online");
  } else {
    ImGui::TextColored(dimColor(), "N64 link offline");
  }
  ImGui::SameLine(ImGui::GetWindowWidth() - 138);
  ImGui::TextDisabled("crumbtroller");
}

void App::drawSerialBar() {
  double now = ImGui::GetTime();
  ImGui::SetNextItemWidth(148);
  if (ImGui::InputTextWithHint("##port", "/dev/ttyACM0", &cfg_.serialPort)) {
    markDirty(now);
  }
  ImGui::SameLine(0, 3);
  if (ImGui::Button("v", ImVec2(22, 0))) ImGui::OpenPopup("serial_ports");
  if (ImGui::BeginPopup("serial_ports")) {
    if (ports_.empty()) {
      ImGui::TextDisabled("No ports detected (type one manually)");
    } else {
      for (const auto &p : ports_) {
        if (ImGui::Selectable(p.c_str(), p == cfg_.serialPort)) {
          cfg_.serialPort = p;
          markDirty(now);
        }
      }
    }
    ImGui::Separator();
    if (ImGui::Selectable("Refresh")) {
      refreshPorts();
      markDirty(now);
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine(0, 3);
  if (ImGui::Button("R", ImVec2(22, 0))) {
    refreshPorts();
    markDirty(now);
  }
  ImGui::SameLine(0, 4);
  if (serial_.isOpen()) {
    if (ImGui::Button("Disconnect", ImVec2(84, 0))) disconnectSerial();
  } else {
    if (ImGui::Button("Connect", ImVec2(84, 0))) connectSerial();
  }
  ImGui::SameLine(0, 6);
  if (serial_.isOpen()) {
    ImGui::TextColored(okColor(), "online");
    if (!lastSerialLine_.empty()) {
      ImGui::SameLine(0, 4);
      ImGui::TextDisabled("%s", ellipsize(lastSerialLine_, 28).c_str());
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", lastSerialLine_.c_str());
    }
  } else if (!serialError_.empty()) {
    ImGui::TextColored(errorColor(), "%s", ellipsize(serialError_, 30).c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", serialError_.c_str());
  } else {
    ImGui::TextDisabled("offline");
  }
}

void App::drawDashboard(ctrl::State effective) {
  float footer = 58.0f;
  float available = ImGui::GetContentRegionAvail().y;
  float viewHeight = (std::max)(120.0f, available - footer);
  ImGui::BeginChild("##controllerView", ImVec2(0, viewHeight), false,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMove);
  controller_.draw(manual_, effective, focused_);
  ImGui::EndChild();

  ImGui::TextUnformatted("BTN");
  ImGui::SameLine(0, 4);
  if (effective.buttons != 0) {
    ImGui::TextColored(accentColor(), "%s", ctrl::maskLabel(effective.buttons).c_str());
  } else {
    ImGui::TextDisabled("none");
  }
  ImGui::SameLine(0, 12);
  ImGui::TextUnformatted("STICK");
  ImGui::SameLine(0, 4);
  ImGui::TextColored((effective.x != 0 || effective.y != 0) ? accentColor() : dimColor(),
                     "%+d / %+d", effective.x, effective.y);
  if (!actions_.empty()) {
    ImGui::SameLine(0, 12);
    ImGui::TextColored(linkColor(), "chat action active");
  }

  if (ImGui::Button("Center stick", ImVec2(96, 0))) {
    manual_.x = 0;
    manual_.y = 0;
    forceSend_ = true;
  }
  ImGui::SameLine(0, 4);
  if (ImGui::Button("Release all", ImVec2(88, 0))) {
    manual_ = {};
    actions_.clear();
    forceSend_ = true;
  }
  ImGui::SameLine(0, 10);
  ImGui::TextDisabled("Hold buttons; drag stick");
  if (gamepad_.connected()) {
    ImGui::SameLine(0, 8);
    ImGui::TextColored(okColor(), "gamepad");
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "%s\n\nLeft stick = analog stick\nD-pad = D-pad\nA/B, X=C-left, Y=C-up\n"
          "LB/RB = L/R, LT/RT = Z, Back = Z\nRight stick = C buttons",
          gamepad_.name().c_str());
    }
  }
}

void App::drawYoutubePanel() {
  double now = ImGui::GetTime();
  float panelH = std::clamp(ImGui::GetContentRegionAvail().y * 0.42f, 190.0f, 278.0f);
  ImGui::BeginChild("##youtubePanel", ImVec2(0, panelH), true);

  bool running = youtube_.chatRunning();
  yt::Transport transport = youtube_.chatTransport();
  ImGui::TextUnformatted("YouTube chat");
  ImGui::SameLine(0, 8);
  if (running) {
    ImVec4 c = transport == yt::Transport::Api
                   ? apiColor()
                   : (transport == yt::Transport::Web ? webColor() : okColor());
    colorSquare(c);
    ImGui::SameLine(0, 4);
    const char *label = transport == yt::Transport::Api
                            ? "live · official API"
                            : (transport == yt::Transport::Web ? "live · web chat"
                                                               : "connecting...");
    ImGui::TextColored(c, "%s", label);
  } else {
    const bool webOn = youtube_.webEnabled();
    const bool apiOn = youtube_.apiEnabled();
    const bool preferApi = youtube_.preferApi();
    int primary = -1;
    if (preferApi) {
      if (apiOn) primary = 2;
      else if (webOn) primary = 1;
    } else {
      if (webOn) primary = 1;
      else if (apiOn) primary = 2;
    }
    if (primary < 0) {
      colorSquare(dimColor());
      ImGui::SameLine(0, 4);
      ImGui::TextDisabled("no chat methods enabled");
    } else {
      colorSquare(primary == 2 ? apiColor() : webColor());
      ImGui::SameLine(0, 4);
      ImGui::TextDisabled("%s priority%s", primary == 2 ? "official API" : "web chat",
                          hasYoutubeToken() ? " · authorized" : "");
    }
  }

  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::InputTextWithHint("##video", "video URL or ID", &cfg_.videoId)) {
    videoIdEditAt_ = now;
    markDirty(now);
  }

  std::string status = youtube_.chatStatus();
  if (!status.empty()) {
    ImGui::TextColored(looksBad(status) ? errorColor() : dimColor(), "%s",
                       ellipsize(status, 110).c_str());
    if (ImGui::IsItemHovered() && status.size() > 110) {
      ImGui::SetTooltip("%s", status.c_str());
    }
  }
  {
    yt::Quota q = youtube_.quota();
    q.resetIfExpired(static_cast<int64_t>(std::time(nullptr)));
    const int used = q.used;
    const int rem = q.remaining();
    ImGui::TextDisabled("API fallback quota (local 24h): %d / %d used  ·  %d left",
                        used, yt::Quota::kBudget, rem);
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "Public chat uses YouTube's web live chat endpoint: 0 API units and low latency.\n"
          "If that is unavailable, crumbtroller falls back to the official OAuth Data API:\n"
          "liveChatMessages.streamList costs 5 units per reconnect; videos.list costs 1.\n"
          "The fallback is budgeted at %d units/day and stops before the 10,000/day\n"
          "project limit can be exceeded. Quota is shared across apps using the same project.",
          yt::Quota::kBudget);
    }
  }

  ImGui::BeginChild("##chatlog", ImVec2(0, 82), true);
  if (chatLog_.empty()) {
    ImGui::TextDisabled("Chat messages will appear here.");
  } else {
    for (const auto &entry : chatLog_) {
      ImGui::TextColored(linkColor(), "%s", entry.author.c_str());
      ImGui::SameLine(0, 4);
      std::string body = entry.text;
      if (!entry.match.empty()) body += "   [" + entry.match + "]";
      ImGui::PushTextWrapPos(0.0f);
      ImGui::TextWrapped("%s", body.c_str());
      ImGui::PopTextWrapPos();
    }
    if (scrollChat_) {
      ImGui::SetScrollHereY(1.0f);
      scrollChat_ = false;
    }
  }
  ImGui::EndChild();

  ImGui::EndChild();
}

void App::drawSetup(double now) {
  ImGui::TextUnformatted("YouTube chat connection priority");
  ImGui::TextDisabled("Drag rows to reorder. Disabled methods are never used.");
  enum ChatMethod { kWebMethod = 0, kApiMethod = 1 };
  const int order[2] = {cfg_.youtubeApiFirst ? kApiMethod : kWebMethod,
                        cfg_.youtubeApiFirst ? kWebMethod : kApiMethod};
  const float rowH = ImGui::GetFrameHeight() + 8.0f;
  const float rowW = ImGui::GetContentRegionAvail().x;
  for (int rank = 0; rank < 2; ++rank) {
    const int method = order[rank];
    ImGui::PushID(method);
    const ImVec2 rowStart = ImGui::GetCursorScreenPos();
    ImGui::Selectable("##methodrow", false, ImGuiSelectableFlags_AllowOverlap,
                      ImVec2(rowW, rowH));
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
      ImGui::SetDragDropPayload("YOUTUBE_CHAT_METHOD", &method, sizeof(method));
      ImGui::TextUnformatted(method == kWebMethod ? "Web live chat"
                                                  : "Official Data API");
      ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
      if (const ImGuiPayload *payload =
              ImGui::AcceptDragDropPayload("YOUTUBE_CHAT_METHOD")) {
        const int from = *static_cast<const int *>(payload->Data);
        if (from != method) {
          cfg_.youtubeApiFirst = !cfg_.youtubeApiFirst;
          youtube_.setPreferApi(cfg_.youtubeApiFirst);
          markDirty(now);
          syncYoutubeConnection(now);
        }
      }
      ImGui::EndDragDropTarget();
    }

    ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 8.0f, rowStart.y + 4.0f));
    ImGui::TextDisabled("::");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag to reorder priority");
    ImGui::SameLine(0, 8);
    bool enabled = method == kWebMethod ? cfg_.youtubeWebEnabled
                                        : cfg_.youtubeApiEnabled;
    if (ImGui::Checkbox("##enabled", &enabled)) {
      if (method == kWebMethod) {
        cfg_.youtubeWebEnabled = enabled;
        youtube_.setWebEnabled(enabled);
      } else {
        cfg_.youtubeApiEnabled = enabled;
        youtube_.setApiEnabled(enabled);
      }
      markDirty(now);
      syncYoutubeConnection(now);
    }
    ImGui::SameLine(0, 8);
    const ImVec4 color = method == kWebMethod ? webColor() : apiColor();
    colorSquare(enabled ? color
                        : ImVec4(color.x, color.y, color.z, 0.35f));
    ImGui::SameLine(0, 8);
    ImGui::TextDisabled("%d", rank + 1);
    ImGui::SameLine(0, 8);
    const char *name = method == kWebMethod ? "Web live chat"
                                            : "Official Data API";
    const char *detail = method == kWebMethod
                             ? "green · no OAuth, 0 API quota"
                             : "blue · OAuth, budgeted quota";
    if (enabled) {
      ImGui::TextColored(color, "%s", name);
      ImGui::SameLine(0, 6);
      ImGui::TextDisabled("%s", detail);
    } else {
      ImGui::TextDisabled("%s · %s · disabled", name, detail);
    }
    ImGui::SetCursorScreenPos(ImVec2(rowStart.x, rowStart.y + rowH + 4.0f));
    ImGui::PopID();
  }
  ImGui::TextDisabled("Priority and enable changes apply immediately.");
  ImGui::Spacing();

  ImGuiTreeNodeFlags oauthFlags = ImGuiTreeNodeFlags_SpanAvailWidth;
  if (!hasYoutubeToken()) oauthFlags |= ImGuiTreeNodeFlags_DefaultOpen;
  ImGui::PushStyleColor(ImGuiCol_Text, apiColor());
  const bool oauthOpen =
      ImGui::CollapsingHeader("YouTube Official Data API OAuth Setup", oauthFlags);
  ImGui::PopStyleColor();
  if (oauthOpen) {
    ImGui::TextUnformatted("YouTube chat integration needs a Google Cloud project with youtube API access.");
    ImGui::SameLine(0, 4);
    if (ImGui::Button("https://console.cloud.google.com/apis/dashboard")) {
      SDL_OpenURL("https://console.cloud.google.com/apis/dashboard");
    }
    ImGui::TextDisabled("Public live chat works without OAuth. Authorizing enables the official API fallback for private or restricted chats.");
    ImGui::PushItemWidth(-104);
    if (ImGui::InputText("Client ID", &cfg_.clientId)) markDirty(now);
    if (ImGui::InputText("Client secret", &cfg_.clientSecret,
                         ImGuiInputTextFlags_Password)) markDirty(now);
    if (ImGui::InputText("Redirect URI", &cfg_.redirectUri)) markDirty(now);
    ImGui::PopItemWidth();

    if (ImGui::Button("Authorize in browser")) {
      startAuth();
    }
    ImGui::SameLine(0, 4);
    ImGui::BeginDisabled(authUrl_.empty());
    if (ImGui::Button("Copy URL")) SDL_SetClipboardText(authUrl_.c_str());
    ImGui::EndDisabled();
    if (hasYoutubeToken()) {
      ImGui::SameLine(0, 4);
      if (ImGui::Button("Sign out")) {
        youtube_.disconnect();
        youtube_.clearToken();
        cfg_.accessToken.clear();
        cfg_.refreshToken.clear();
        cfg_.tokenExpiry = 0;
        authUrl_.clear();
        markDirty(now);
      }
    }

    if (!authUrl_.empty()) {
      ImGui::SetNextItemWidth(-1);
      ImGui::InputText("##authurl", &authUrl_, ImGuiInputTextFlags_ReadOnly);
    }

    ImGui::SetNextItemWidth(-104);
    ImGui::InputTextWithHint("##code", "or paste authorization code", &authCode_);
    ImGui::SameLine(0, 4);
    if (ImGui::Button("Exchange", ImVec2(96, 0))) {
      youtube_.exchangeCode(credentials(), authCode_);
      authCode_.clear();
    }

    std::string authStatus = youtube_.authStatus();
    if (!authStatus.empty()) {
      ImGui::TextColored(looksBad(authStatus) ? errorColor() : dimColor(), "%s",
                         authStatus.c_str());
    }
    if (!uiError_.empty()) {
      ImGui::TextColored(errorColor(), "%s", uiError_.c_str());
    }
    ImGui::TextDisabled("OAuth tokens are stored in the local config file.");
  }
}

void App::drawMappings(double now) {
  ImGui::TextUnformatted("Chat to controller mappings");
  ImGui::SameLine(0, 6);
  ImGui::TextDisabled("first match wins");
  ImGui::SameLine(0, 10);
  if (ImGui::Button("+ Add", ImVec2(62, 0))) {
    cfg::Mapping m;
    m.mode = cfg::MatchMode::Contains;
    m.durationMs = 200;
    cfg_.mappings.push_back(std::move(m));
    markDirty(now);
  }
  ImGui::SameLine(0, 4);
  if (ImGui::Button("Defaults", ImVec2(72, 0))) ImGui::OpenPopup("Reset mappings?");

  if (ImGui::BeginPopupModal("Reset mappings?", nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::TextUnformatted("Replace all mappings with the built-in defaults?");
    if (ImGui::Button("Reset", ImVec2(80, 0))) {
      cfg_.mappings = cfg::AppConfig::defaultMappings();
      markDirty(now);
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(80, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }

  float tableH = (std::max)(90.0f, ImGui::GetContentRegionAvail().y - 20.0f);
  ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg |
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
  if (ImGui::BeginTable("##mappings", 8, flags, ImVec2(0, tableH))) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 20.0f);
    ImGui::TableSetupColumn("Match", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Mode", ImGuiTableColumnFlags_WidthFixed, 74.0f);
    ImGui::TableSetupColumn("Buttons", ImGuiTableColumnFlags_WidthFixed, 82.0f);
    ImGui::TableSetupColumn("X", ImGuiTableColumnFlags_WidthFixed, 42.0f);
    ImGui::TableSetupColumn("Y", ImGuiTableColumnFlags_WidthFixed, 42.0f);
    ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed, 50.0f);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 22.0f);
    ImGui::TableHeadersRow();

    int deleteIndex = -1;
    for (size_t i = 0; i < cfg_.mappings.size(); i++) {
      auto &m = cfg_.mappings[i];
      ImGui::PushID(static_cast<int>(i));
      ImGui::TableNextRow();

      ImGui::TableSetColumnIndex(0);
      if (ImGui::Checkbox("##enabled", &m.enabled)) markDirty(now);

      ImGui::TableSetColumnIndex(1);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::InputTextWithHint("##match", "chat text", &m.match)) markDirty(now);

      ImGui::TableSetColumnIndex(2);
      int mode = m.mode == cfg::MatchMode::Contains ? 1 : 0;
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::Combo("##mode", &mode, "Exact\0Contains\0")) {
        m.mode = mode == 1 ? cfg::MatchMode::Contains : cfg::MatchMode::Exact;
        markDirty(now);
      }

      ImGui::TableSetColumnIndex(3);
      std::string label = ctrl::maskLabel(m.buttons);
      if (ImGui::Button(label.c_str(), ImVec2(-FLT_MIN, 0))) ImGui::OpenPopup("pick");
      if (ImGui::BeginPopup("pick")) {
        ImGui::TextDisabled("Controller buttons");
        for (const auto &b : ctrl::kButtons) {
          bool on = (m.buttons & b.mask) != 0;
          if (ImGui::Checkbox(b.name, &on)) {
            if (on) m.buttons |= b.mask;
            else m.buttons &= ~b.mask;
            markDirty(now);
          }
        }
        ImGui::Separator();
        if (ImGui::Button("Clear")) {
          m.buttons = 0;
          markDirty(now);
        }
        ImGui::EndPopup();
      }

      ImGui::TableSetColumnIndex(4);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::DragInt("##x", &m.x, 1.0f, -100, 100, "%d")) {
        m.x = util::clampInt(m.x, -100, 100);
        markDirty(now);
      }

      ImGui::TableSetColumnIndex(5);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::DragInt("##y", &m.y, 1.0f, -100, 100, "%d")) {
        m.y = util::clampInt(m.y, -100, 100);
        markDirty(now);
      }

      ImGui::TableSetColumnIndex(6);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::DragInt("##ms", &m.durationMs, 5.0f, 0, 60000, "%d")) {
        m.durationMs = util::clampInt(m.durationMs, 0, 60000);
        markDirty(now);
      }

      ImGui::TableSetColumnIndex(7);
      if (ImGui::SmallButton("x")) deleteIndex = static_cast<int>(i);
      ImGui::PopID();
    }
    ImGui::EndTable();

    if (deleteIndex >= 0) {
      cfg_.mappings.erase(cfg_.mappings.begin() + deleteIndex);
      markDirty(now);
    }
  }
  ImGui::TextDisabled("Match is case-insensitive. X/Y are -100..100 (right/up positive); ms is hold time.");
}

void App::drawChat(ctrl::State effective) {
  (void)effective;
  drawYoutubePanel();
  ImGui::Spacing();
  drawMappings(ImGui::GetTime());
}
