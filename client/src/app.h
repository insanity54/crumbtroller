#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "config.h"
#include "controller.h"
#include "controller_ui.h"
#include "gamepad.h"
#include "serial.h"
#include "youtube.h"

class App {
 public:
  App() = default;
  ~App();

  App(const App &) = delete;
  App &operator=(const App &) = delete;

  bool init(std::string configPath, cfg::AppConfig config, std::string &error);
  void frame();
  void shutdown();

  void setWindowSize(int w, int h);
  void onFocusLost();
  void onFocusGained();

 private:
  struct ActiveAction {
    uint16_t buttons = 0;
    int x = 0;
    int y = 0;
    double expiresAt = 0.0;
  };

  struct ChatEntry {
    std::string author;
    std::string text;
    std::string match;
  };

  void drawNav();
  void drawSerialBar();
  void drawWorkspace(ctrl::State effective, double now);
  void drawDashboard(ctrl::State effective);
  void drawChat(ctrl::State effective);
  void drawSetup(double now);
  void drawYoutubePanel();
  void drawMappings(double now);
  bool startAuth();

  void refreshPorts();
  void connectSerial();
  void disconnectSerial();
  void pumpSerial();
  void sendState(const ctrl::State &state, bool force);
  ctrl::State effectiveState(double now);
  void triggerMapping(const cfg::Mapping &m, double now);
  void processChat(double now);
  void syncYoutubeToken();
  void syncYoutubeConnection(double now);
  void markDirty(double now);
  void saveConfig();

  yt::Credentials credentials() const;
  bool hasYoutubeToken() const;

  cfg::AppConfig cfg_;
  std::string configPath_;
  std::string configError_;
  bool dirty_ = false;
  double lastEdit_ = 0.0;

  SerialPort serial_;
  std::string serialError_;
  std::string lastSerialLine_;
  double lastSend_ = 0.0;
  ctrl::State lastSent_;
  bool forceSend_ = false;
  std::vector<std::string> ports_;

  ControllerView controller_;
  ctrl::State manual_;
  pad::Gamepad gamepad_;
  std::vector<ActiveAction> actions_;
  std::deque<ChatEntry> chatLog_;
  bool scrollChat_ = false;

  yt::Client youtube_;
  std::string authUrl_;
  std::string authCode_;
  std::string uiError_;
  std::string ytActiveVideoId_;
  bool ytActiveWebEnabled_ = true;
  bool ytActiveApiEnabled_ = true;
  bool ytActivePreferApi_ = false;
  bool ytActiveHasToken_ = false;
  bool ytSynced_ = false;
  double ytNextAttemptAt_ = 0.0;
  double videoIdEditAt_ = -1000.0;

  bool showController_ = true;
  bool showChat_ = true;
  bool showSetup_ = false;
  bool focused_ = true;
};
