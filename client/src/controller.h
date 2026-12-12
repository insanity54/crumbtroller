#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace ctrl {

enum class Button : uint8_t {
  A, B, Z, Start,
  DUp, DDown, DLeft, DRight,
  L, R,
  CUp, CDown, CLeft, CRight,
};

struct ButtonDef {
  Button id;
  const char *name;   // firmware/API name
  const char *label;  // compact UI label
  uint16_t mask;
};

inline constexpr std::array<ButtonDef, 14> kButtons{{
  {Button::A, "A", "A", 0x8000},
  {Button::B, "B", "B", 0x4000},
  {Button::Z, "Z", "Z", 0x2000},
  {Button::Start, "START", "S", 0x1000},
  {Button::DUp, "DU", "DU", 0x0800},
  {Button::DDown, "DD", "DD", 0x0400},
  {Button::DLeft, "DL", "DL", 0x0200},
  {Button::DRight, "DR", "DR", 0x0100},
  {Button::L, "L", "L", 0x0020},
  {Button::R, "R", "R", 0x0010},
  {Button::CUp, "CU", "CU", 0x0008},
  {Button::CDown, "CD", "CD", 0x0004},
  {Button::CLeft, "CL", "CL", 0x0002},
  {Button::CRight, "CR", "CR", 0x0001},
}};

inline uint16_t bit(Button b) {
  return kButtons[static_cast<size_t>(b)].mask;
}

inline const ButtonDef *findButton(std::string_view name) {
  for (const auto &b : kButtons) {
    if (name == b.name) return &b;
  }
  return nullptr;
}

inline std::string maskLabel(uint16_t mask) {
  if (mask == 0) return "none";
  std::string out;
  for (const auto &b : kButtons) {
    if ((mask & b.mask) == 0) continue;
    if (!out.empty()) out += '+';
    out += b.label;
  }
  return out;
}

struct State {
  uint16_t buttons = 0;
  int x = 0;  // signed -100..100, right positive
  int y = 0;  // signed -100..100, up positive

  bool operator==(const State &o) const {
    return buttons == o.buttons && x == o.x && y == o.y;
  }
  bool operator!=(const State &o) const { return !(*this == o); }
};

}  // namespace ctrl
