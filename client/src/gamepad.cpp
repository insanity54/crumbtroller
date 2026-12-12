#include "gamepad.h"

#include <algorithm>
#include <cmath>

namespace {

// SDL game controller axes span -32768..32767; triggers span 0..32767.
constexpr int kAxisMax = 32767;
constexpr int kStickDeadzone = 9000;   // ~27% of full deflection
constexpr int kDigitalAxis = 16000;    // ~half deflection for digital C buttons
constexpr int kTriggerPressed = 16000;

float applyDeadzone(int value) {
  const int magnitude = std::abs(value);
  if (magnitude <= kStickDeadzone) return 0.0f;
  const float max = static_cast<float>(kAxisMax);
  const float dz = static_cast<float>(kStickDeadzone);
  const float scaled = (static_cast<float>(magnitude) - dz) / (max - dz);
  return (value < 0 ? -1.0f : 1.0f) * (std::min)(scaled, 1.0f);
}

int toPercent(float value) {
  return std::clamp(static_cast<int>(std::lround(value * 100.0f)), -100, 100);
}

}  // namespace

namespace pad {

ctrl::State translate(const RawInput &raw) {
  ctrl::State s;

  // SDL's Y axis is negative when pushed up; the N64 protocol is up-positive.
  s.x = toPercent(applyDeadzone(raw.leftX));
  s.y = toPercent(-applyDeadzone(raw.leftY));

  auto press = [&](ctrl::Button b) { s.buttons |= ctrl::bit(b); };

  if (raw.a) press(ctrl::Button::A);
  if (raw.b) press(ctrl::Button::B);
  if (raw.x) press(ctrl::Button::CLeft);
  if (raw.y) press(ctrl::Button::CUp);
  if (raw.back) press(ctrl::Button::Z);
  if (raw.start) press(ctrl::Button::Start);
  if (raw.leftShoulder) press(ctrl::Button::L);
  if (raw.rightShoulder) press(ctrl::Button::R);
  if (raw.dpadUp) press(ctrl::Button::DUp);
  if (raw.dpadDown) press(ctrl::Button::DDown);
  if (raw.dpadLeft) press(ctrl::Button::DLeft);
  if (raw.dpadRight) press(ctrl::Button::DRight);

  // Either trigger acts as Z, the N64's shoulder trigger.
  if (raw.triggerLeft > kTriggerPressed || raw.triggerRight > kTriggerPressed) {
    press(ctrl::Button::Z);
  }

  // The right stick doubles as the four C buttons.
  if (raw.rightX < -kDigitalAxis) press(ctrl::Button::CLeft);
  if (raw.rightX > kDigitalAxis) press(ctrl::Button::CRight);
  if (raw.rightY < -kDigitalAxis) press(ctrl::Button::CUp);
  if (raw.rightY > kDigitalAxis) press(ctrl::Button::CDown);

  return s;
}

Gamepad::~Gamepad() { shutdown(); }

void Gamepad::shutdown() {
  closeController();
  state_ = {};
  name_.clear();
}

void Gamepad::suspend() {
  suspended_ = true;
  state_ = {};
}

void Gamepad::resume() { suspended_ = false; }

void Gamepad::closeController() {
  if (controller_ != nullptr) {
    SDL_GameControllerClose(controller_);
    controller_ = nullptr;
  }
}

void Gamepad::openFirstController() {
  const int count = SDL_NumJoysticks();
  for (int i = 0; i < count; ++i) {
    if (!SDL_IsGameController(i)) continue;
    SDL_GameController *opened = SDL_GameControllerOpen(i);
    if (opened == nullptr) continue;
    controller_ = opened;
    const char *controllerName = SDL_GameControllerName(opened);
    name_ = (controllerName != nullptr && *controllerName != '\0')
                ? controllerName
                : "gamepad";
    return;
  }
}

void Gamepad::update() {
  if (controller_ == nullptr) openFirstController();
  if (controller_ == nullptr) {
    state_ = {};
    name_.clear();
    return;
  }
  if (!SDL_GameControllerGetAttached(controller_)) {
    closeController();
    state_ = {};
    name_.clear();
    return;
  }
  if (suspended_) {
    state_ = {};
    return;
  }

  auto axis = [&](SDL_GameControllerAxis a) {
    return SDL_GameControllerGetAxis(controller_, a);
  };
  auto button = [&](SDL_GameControllerButton b) {
    return SDL_GameControllerGetButton(controller_, b) != 0;
  };

  RawInput raw;
  raw.leftX = axis(SDL_CONTROLLER_AXIS_LEFTX);
  raw.leftY = axis(SDL_CONTROLLER_AXIS_LEFTY);
  raw.rightX = axis(SDL_CONTROLLER_AXIS_RIGHTX);
  raw.rightY = axis(SDL_CONTROLLER_AXIS_RIGHTY);
  raw.triggerLeft = axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT);
  raw.triggerRight = axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
  raw.a = button(SDL_CONTROLLER_BUTTON_A);
  raw.b = button(SDL_CONTROLLER_BUTTON_B);
  raw.x = button(SDL_CONTROLLER_BUTTON_X);
  raw.y = button(SDL_CONTROLLER_BUTTON_Y);
  raw.back = button(SDL_CONTROLLER_BUTTON_BACK);
  raw.start = button(SDL_CONTROLLER_BUTTON_START);
  raw.leftShoulder = button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
  raw.rightShoulder = button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
  raw.dpadUp = button(SDL_CONTROLLER_BUTTON_DPAD_UP);
  raw.dpadDown = button(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
  raw.dpadLeft = button(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
  raw.dpadRight = button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);

  state_ = translate(raw);
}

}  // namespace pad
