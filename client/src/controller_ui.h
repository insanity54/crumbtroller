#pragma once

#include <string>

#include "controller.h"
#include "imgui.h"

class ControllerView {
 public:
  ControllerView() = default;
  ~ControllerView();

  ControllerView(const ControllerView &) = delete;
  ControllerView &operator=(const ControllerView &) = delete;

  bool init(std::string &error);
  void shutdown();

  // Draws inside the current ImGui content region. Edits `manual`; `effective`
  // is shown (so chat-triggered and gamepad buttons also light up). When
  // `allowInput` is false (window unfocused) mouse input is ignored.
  bool draw(ctrl::State &manual, const ctrl::State &effective,
            bool allowInput = true);

 private:
  unsigned int texture_ = 0;
  int textureW_ = 0;
  int textureH_ = 0;
  float svgW_ = 90.228722f;
  float svgH_ = 87.326172f;
};
