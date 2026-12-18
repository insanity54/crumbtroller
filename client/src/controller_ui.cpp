#include "controller_ui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <vector>

#include <SDL_opengl.h>

#include "nanosvg.h"
#include "nanosvgrast.h"
#include "svg_asset.h"

namespace {

constexpr ImU32 kAccent = IM_COL32(74, 222, 128, 255);
constexpr ImU32 kAccentSoft = IM_COL32(74, 222, 128, 145);
constexpr ImU32 kAccentGlow = IM_COL32(74, 222, 128, 42);
constexpr ImU32 kHover = IM_COL32(96, 165, 250, 220);
constexpr ImU32 kPillBorder = IM_COL32(105, 112, 130, 220);

struct CircleButton {
  ctrl::Button button;
  float x, y, r;
  const char *label;
  bool darkLabel;
};

// Button centers/radii match the SVG artwork exactly (no transform offset).
// Hit regions sit directly atop the drawn buttons regardless of window scaling.
// Coordinates come from the button="..." elements in crumbtroller.svg
// (viewBox 0 0 385.75 368.57).
constexpr CircleButton kCircles[] = {
    // Start (button="START"): circle cx=193.018 cy=133.441 r=13.232
    {ctrl::Button::Start, 193.01813f, 133.44127f, 13.23196f, "S", false},
    // B (button="B"): circle cx=268.247 cy=131.116 r=14.926
    {ctrl::Button::B, 268.24707f, 131.11557f, 14.925757f, "B", false},
    // A (button="A"): circle cx=286.809 cy=159.223 r=14.926
    {ctrl::Button::A, 286.80865f, 159.22305f, 14.925757f, "A", false},
    // C buttons (button="LEFT_C" etc.). The SVG draws direction arrows, so the
    // overlay only draws the highlight ring and no text label.
    {ctrl::Button::CLeft, 298.22919f, 114.36631f, 11.761692f, "", true},
    {ctrl::Button::CDown, 319.34839f, 136.36891f, 11.761692f, "", true},
    {ctrl::Button::CRight, 339.85999f, 114.18954f, 11.761692f, "", true},
    {ctrl::Button::CUp, 319.18677f, 94.131485f, 11.761692f, "", true},
};

struct DirectionButton {
  ctrl::Button button;
  float hx0, hy0, hx1, hy1;  // hit rect over the D-pad arm
  float ax0, ay0, ax1, ay1;  // highlight arm
  const char *label;
};

// The D-pad cross (path77) spans x 46.0..108.0, y 84.1..147.1 with 26-unit
// arms centred on (77.0, 115.6). Each direction gets a square hit area and a
// matching square highlight centred on its arrow, spaced so they never overlap.
constexpr DirectionButton kDirections[] = {
    {ctrl::Button::DUp, 67.2f, 85.2f, 87.2f, 105.2f, 68.2f, 86.2f, 86.2f, 104.2f, "U"},
    {ctrl::Button::DDown, 67.2f, 126.0f, 87.2f, 146.0f, 68.2f, 127.0f, 86.2f, 145.0f, "D"},
    {ctrl::Button::DLeft, 47.3f, 105.6f, 67.3f, 125.6f, 48.3f, 106.6f, 66.3f, 124.6f, "L"},
    {ctrl::Button::DRight, 87.1f, 105.6f, 107.1f, 125.6f, 88.1f, 106.6f, 106.1f, 124.6f, "R"},
};

struct PillButton {
  ctrl::Button button;
  float x0, y0, x1, y1;
  const char *label;
};

// L/R shoulder wedges (button="L"/"R") are half the size of their path
// bounding boxes, centred on those boxes, nudged up and widened slightly
// (~7 units up / 3.5 units wider ~= 10px / 5px at the default window size);
// Z is the button="Z" rect in the lower body.
constexpr PillButton kPills[] = {
    {ctrl::Button::L, 56.69678f, 23.77520f, 99.43095f, 41.72645f, "L"},
    {ctrl::Button::R, 286.44766f, 23.77520f, 329.18183f, 41.72645f, "R"},
    {ctrl::Button::Z, 96.166519f, 229.10258f, 123.743683f, 278.600051f, "Z"},
};

// Analog stick (button="THUMBSTICK"): ellipse cx=192.422 cy=207.498 rx=20.137
// ry=19.459. The interactive overlay is 2x the SVG artwork size, then reduced
// by about 10px at the default window size (~7 SVG units of diameter).
constexpr float kStickX = 192.42206f;
constexpr float kStickY = 207.49794f;
constexpr float kStickR = 20.136665f;
constexpr float kStickOverlayR = kStickR * 2.0f - 3.5f;
constexpr float kStickHitR = 48.0f - 3.5f;
constexpr float kStickTravel =
    25.0f * (kStickOverlayR / (kStickR * 2.0f));

void centeredText(ImDrawList *dl, ImVec2 center, float size, ImU32 color,
                  const char *text, ImU32 shadow = 0) {
  ImFont *font = ImGui::GetFont();
  ImVec2 t = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
  ImVec2 p(center.x - t.x * 0.5f, center.y - t.y * 0.5f);
  if (shadow) dl->AddText(font, size, ImVec2(p.x + 1, p.y + 1), shadow, text);
  dl->AddText(font, size, p, color, text);
}

}  // namespace

ControllerView::~ControllerView() { shutdown(); }

bool ControllerView::init(std::string &error) {
  error.clear();
  std::vector<char> svg(kControllerSvg, kControllerSvg + std::strlen(kControllerSvg) + 1);
  NSVGimage *image = nsvgParse(svg.data(), "px", 96.0f);
  if (!image) {
    error = "Could not parse embedded controller SVG";
    return false;
  }
  svgW_ = image->width > 0 ? image->width : svgW_;
  svgH_ = image->height > 0 ? image->height : svgH_;

  constexpr float scale = 5.0f;
  int w = (std::max)(1, static_cast<int>(std::ceil(svgW_ * scale)));
  int h = (std::max)(1, static_cast<int>(std::ceil(svgH_ * scale)));
  std::vector<unsigned char> pixels(static_cast<size_t>(w) * h * 4, 0);

  NSVGrasterizer *rast = nsvgCreateRasterizer();
  if (!rast) {
    nsvgDelete(image);
    error = "Could not create SVG rasterizer";
    return false;
  }
  nsvgRasterize(rast, image, 0, 0, scale, pixels.data(), w, h, w * 4);
  nsvgDeleteRasterizer(rast);
  nsvgDelete(image);

  glGenTextures(1, &texture_);
  if (texture_ == 0) {
    error = "Could not create OpenGL texture";
    return false;
  }
  glBindTexture(GL_TEXTURE_2D, texture_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               pixels.data());
  glBindTexture(GL_TEXTURE_2D, 0);
  textureW_ = w;
  textureH_ = h;
  return true;
}

void ControllerView::shutdown() {
  if (texture_ != 0) {
    glDeleteTextures(1, &texture_);
    texture_ = 0;
  }
}

bool ControllerView::draw(ctrl::State &manual, const ctrl::State &effective,
                          bool allowInput) {
  ImVec2 avail = ImGui::GetContentRegionAvail();
  if (avail.x < 80 || avail.y < 80) return false;
  float scale = (std::min)(avail.x / svgW_, avail.y / svgH_);
  ImVec2 imgSize(svgW_ * scale, svgH_ * scale);
  ImVec2 cursor = ImGui::GetCursorScreenPos();
  ImVec2 origin(cursor.x + (avail.x - imgSize.x) * 0.5f,
                cursor.y + (avail.y - imgSize.y) * 0.5f);

  // Draw the artwork exactly where the hit regions will be. Both use the same
  // origin + scale so they always stay aligned under window scaling.
  ImGui::SetCursorScreenPos(origin);
  if (texture_ != 0) {
    // nanosvg rasterizes top-down, which matches ImGui's texture convention.
    ImGui::Image(static_cast<ImTextureID>(texture_), imgSize,
                 ImVec2(0, 0), ImVec2(1, 1));
  } else {
    ImGui::Dummy(imgSize);
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  auto P = [&](float x, float y) {
    return ImVec2(origin.x + x * scale, origin.y + y * scale);
  };
  bool changed = false;

  auto hitButton = [&](const char *id, ImVec2 a, ImVec2 b) {
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton(id, ImVec2(b.x - a.x, b.y - a.y));
    bool hovered = ImGui::IsItemHovered();
    bool held = ImGui::IsItemActive();
    return std::pair<bool, bool>{hovered, held};
  };

  // The SVG overlay buttons are momentary: a button is pressed only while the
  // mouse button is held down on it. Moving away still counts as held until the
  // press is released.
  auto setHeld = [&](ctrl::Button button, bool held) {
    if (!allowInput) held = false;
    const uint16_t mask = ctrl::bit(button);
    const bool was = (manual.buttons & mask) != 0;
    if (held) {
      manual.buttons |= mask;
    } else {
      manual.buttons &= static_cast<uint16_t>(~mask);
    }
    if (was != held) changed = true;
  };

  // Buttons that are part of the SVG artwork.
  for (size_t i = 0; i < std::size(kCircles); i++) {
    const auto &b = kCircles[i];
    ImGui::PushID(static_cast<int>(i));
    bool active = (effective.buttons & ctrl::bit(b.button)) != 0;
    ImVec2 a = P(b.x - b.r, b.y - b.r);
    ImVec2 c = P(b.x + b.r, b.y + b.r);
    auto [hovered, held] = hitButton("##hit", a, c);
    setHeld(b.button, held);
    ImVec2 center = P(b.x, b.y);
    float radius = b.r * scale;
    if (active) {
      dl->AddCircleFilled(center, radius * 1.45f, kAccentGlow);
      dl->AddCircleFilled(center, radius, kAccentSoft);
      dl->AddCircle(center, radius, kAccent, 0, 2.0f);
    } else if (hovered) {
      dl->AddCircle(center, radius + 1.0f, kHover, 0, 1.25f);
    }
    if (b.label[0] != '\0') {
      float fs = (std::max)(7.0f, (std::min)(radius * (std::strlen(b.label) > 1 ? 0.95f : 1.25f), 14.0f));
      centeredText(dl, center, fs,
                   b.darkLabel ? IM_COL32(20, 22, 26, 255) : IM_COL32(248, 250, 255, 255),
                   b.label, IM_COL32(0, 0, 0, 110));
    }
    if (hovered) {
      const auto *def = ctrl::findButton(
          b.button == ctrl::Button::Start ? "START"
          : b.button == ctrl::Button::B   ? "B"
          : b.button == ctrl::Button::A   ? "A"
          : b.button == ctrl::Button::CUp ? "CU"
          : b.button == ctrl::Button::CDown ? "CD"
          : b.button == ctrl::Button::CLeft ? "CL"
                                            : "CR");
      if (def) ImGui::SetTooltip("%s", def->name);
    }
    ImGui::PopID();
  }

  // D-pad: split into four circular hit areas over the drawn cross.
  for (size_t i = 0; i < std::size(kDirections); i++) {
    const auto &d = kDirections[i];
    ImGui::PushID(100 + static_cast<int>(i));
    bool active = (effective.buttons & ctrl::bit(d.button)) != 0;
    ImVec2 a = P(d.hx0, d.hy0);
    ImVec2 b = P(d.hx1, d.hy1);
    auto [hovered, held] = hitButton("##hit", a, b);
    setHeld(d.button, held);
    ImVec2 aa = P(d.ax0, d.ay0);
    ImVec2 bb = P(d.ax1, d.ay1);
    if (active) {
      dl->AddRectFilled(aa, bb, kAccentSoft, 3.0f * scale);
      dl->AddRect(aa, bb, kAccent, 3.0f * scale, 0, 1.5f);
    } else if (hovered) {
      dl->AddRect(aa, bb, kHover, 3.0f * scale, 0, 1.0f);
    }
    if (hovered || active) {
      float fs = (std::max)(8.0f, (std::min)(8.0f * scale, 14.0f));
      centeredText(dl, ImVec2((aa.x + bb.x) * 0.5f, (aa.y + bb.y) * 0.5f), fs,
                   active ? IM_COL32(16, 34, 22, 255) : IM_COL32(235, 239, 248, 255),
                   d.label, IM_COL32(0, 0, 0, 110));
    }
    if (hovered) {
      const auto &def = ctrl::kButtons[static_cast<size_t>(d.button)];
      ImGui::SetTooltip("%s", def.name);
    }
    ImGui::PopID();
  }

  // L/R/Z are not in the SVG, so draw compact pills at the controller edges.
  for (size_t i = 0; i < std::size(kPills); i++) {
    const auto &p = kPills[i];
    ImGui::PushID(200 + static_cast<int>(i));
    bool active = (effective.buttons & ctrl::bit(p.button)) != 0;
    ImVec2 a = P(p.x0, p.y0);
    ImVec2 b = P(p.x1, p.y1);
    auto [hovered, held] = hitButton("##hit", a, b);
    setHeld(p.button, held);
    ImU32 fill = active ? kAccentSoft : IM_COL32(38, 42, 52, 60);
    ImU32 border = active ? kAccent : (hovered ? kHover : kPillBorder);
    float round = (std::min)(4.0f * scale, (b.y - a.y) * 0.3f);
    dl->AddRectFilled(a, b, fill, round);
    dl->AddRect(a, b, border, round, 0, active ? 2.0f : 1.0f);
    float fs = std::clamp((b.y - a.y) * 0.55f, 9.0f, 18.0f);
    centeredText(dl, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), fs,
                 active ? IM_COL32(14, 32, 20, 255) : IM_COL32(230, 234, 244, 255),
                 p.label);
    if (hovered) {
      const auto &def = ctrl::kButtons[static_cast<size_t>(p.button)];
      ImGui::SetTooltip("%s", def.name);
    }
    ImGui::PopID();
  }

  // Analog stick: click/drag inside the circle, release to spring back.
  {
    ImGui::PushID(300);
    ImVec2 a = P(kStickX - kStickHitR, kStickY - kStickHitR);
    ImVec2 b = P(kStickX + kStickHitR, kStickY + kStickHitR);
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton("##stick", ImVec2(b.x - a.x, b.y - a.y));
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();
    ImVec2 center = P(kStickX, kStickY);
    if (allowInput && active) {
      ImVec2 m = ImGui::GetIO().MousePos;
      float dx = (m.x - center.x) / scale;
      float dy = (m.y - center.y) / scale;
      float len = std::sqrt(dx * dx + dy * dy);
      if (len > kStickTravel) {
        dx *= kStickTravel / len;
        dy *= kStickTravel / len;
      }
      int nx = static_cast<int>(std::lround(dx / kStickTravel * 100.0f));
      int ny = static_cast<int>(std::lround(-dy / kStickTravel * 100.0f));
      nx = (std::max)(-100, (std::min)(100, nx));
      ny = (std::max)(-100, (std::min)(100, ny));
      if (manual.x != nx || manual.y != ny) {
        manual.x = nx;
        manual.y = ny;
        changed = true;
      }
    } else if (ImGui::IsItemDeactivated() && (manual.x != 0 || manual.y != 0)) {
      manual.x = 0;
      manual.y = 0;
      changed = true;
    }

    const float stickR = kStickOverlayR;
    dl->AddCircle(center, (stickR + 1.5f) * scale,
                  active ? kAccent : (hovered ? kHover : IM_COL32(95, 102, 120, 150)),
                  0, 1.5f);
    bool pushed = active || effective.x != 0 || effective.y != 0;
    if (pushed) {
      float kx = kStickX + static_cast<float>(effective.x) / 100.0f * kStickTravel;
      float ky = kStickY - static_cast<float>(effective.y) / 100.0f * kStickTravel;
      ImVec2 knob = P(kx, ky);
      float knobR = stickR * 0.55f * scale;
      dl->AddCircleFilled(knob, knobR, kAccentSoft);
      dl->AddCircle(knob, knobR, kAccent, 0, 1.5f);
    }
    if (hovered) ImGui::SetTooltip("THUMBSTICK");
    ImGui::PopID();
  }

  // Keep layout stable when the caller continues with more widgets.
  ImGui::SetCursorScreenPos(ImVec2(cursor.x, cursor.y + imgSize.y));
  ImGui::Dummy(ImVec2(imgSize.x, 0));
  return changed;
}
