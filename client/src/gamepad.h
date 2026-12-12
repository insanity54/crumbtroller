#pragma once

#include <string>

#include <SDL.h>

#include "controller.h"

namespace pad {

// Raw gamepad readings, normalized away from SDL so the translation logic can
// be tested without a real controller.
struct RawInput {
  int leftX = 0;
  int leftY = 0;
  int rightX = 0;
  int rightY = 0;
  int triggerLeft = 0;
  int triggerRight = 0;
  bool a = false;
  bool b = false;
  bool x = false;
  bool y = false;
  bool back = false;
  bool start = false;
  bool leftShoulder = false;
  bool rightShoulder = false;
  bool dpadUp = false;
  bool dpadDown = false;
  bool dpadLeft = false;
  bool dpadRight = false;
};

// Translate raw gamepad input into N64 controller state.
//
//   left stick      -> analog stick (X right positive, Y up positive)
//   A / B           -> A / B
//   X / Y           -> C-left / C-up
//   D-pad           -> D-pad
//   LB / RB         -> L / R
//   LT / RT         -> Z
//   Start / Back    -> Start / Z
//   right stick     -> C buttons (digital, half deflection)
ctrl::State translate(const RawInput &raw);

// Reads the first attached SDL game controller. Input is momentary: released
// buttons and a centered stick produce zero. Hotplug is handled by polling.
class Gamepad {
 public:
  Gamepad() = default;
  ~Gamepad();

  Gamepad(const Gamepad &) = delete;
  Gamepad &operator=(const Gamepad &) = delete;

  void update();
  void shutdown();

  bool connected() const { return controller_ != nullptr; }
  const std::string &name() const { return name_; }
  const ctrl::State &state() const { return state_; }

  // Ignore controller input while the window is unfocused so a held stick or
  // button cannot keep driving the firmware in the background.
  void suspend();
  void resume();

 private:
  void closeController();
  void openFirstController();

  SDL_GameController *controller_ = nullptr;
  std::string name_;
  ctrl::State state_;
  bool suspended_ = false;
};

}  // namespace pad
