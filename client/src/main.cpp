#include <SDL.h>
#include <SDL_opengl.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "app.h"
#include "config.h"
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"
#include "logo_asset.h"

#ifdef N64_CLIENT_HAVE_ZLIB
#include <zlib.h>
#endif

namespace {

void applyStyle() {
  ImGuiStyle &s = ImGui::GetStyle();
  s.WindowPadding = ImVec2(8, 7);
  s.FramePadding = ImVec2(5, 3);
  s.CellPadding = ImVec2(4, 2);
  s.ItemSpacing = ImVec2(5, 4);
  s.ItemInnerSpacing = ImVec2(4, 2);
  s.ScrollbarSize = 11.0f;
  s.GrabMinSize = 8.0f;
  s.WindowBorderSize = 0.0f;
  s.ChildBorderSize = 1.0f;
  s.PopupBorderSize = 1.0f;
  s.FrameRounding = 3.0f;
  s.ChildRounding = 4.0f;
  s.PopupRounding = 4.0f;
  s.ScrollbarRounding = 3.0f;
  s.GrabRounding = 3.0f;
  s.WindowRounding = 0.0f;
  s.IndentSpacing = 14.0f;
  s.ColumnsMinSpacing = 4.0f;

  ImVec4 *c = s.Colors;
  c[ImGuiCol_Text] = ImVec4(0.90f, 0.92f, 0.96f, 1.00f);
  c[ImGuiCol_TextDisabled] = ImVec4(0.50f, 0.55f, 0.64f, 1.00f);
  c[ImGuiCol_WindowBg] = ImVec4(0.070f, 0.078f, 0.096f, 1.00f);
  c[ImGuiCol_ChildBg] = ImVec4(0.088f, 0.098f, 0.120f, 1.00f);
  c[ImGuiCol_PopupBg] = ImVec4(0.105f, 0.116f, 0.143f, 0.98f);
  c[ImGuiCol_Border] = ImVec4(0.20f, 0.22f, 0.27f, 1.00f);
  c[ImGuiCol_FrameBg] = ImVec4(0.135f, 0.150f, 0.185f, 1.00f);
  c[ImGuiCol_FrameBgHovered] = ImVec4(0.180f, 0.200f, 0.245f, 1.00f);
  c[ImGuiCol_FrameBgActive] = ImVec4(0.210f, 0.235f, 0.290f, 1.00f);
  c[ImGuiCol_TitleBg] = ImVec4(0.070f, 0.078f, 0.096f, 1.00f);
  c[ImGuiCol_TitleBgActive] = ImVec4(0.070f, 0.078f, 0.096f, 1.00f);
  c[ImGuiCol_Button] = ImVec4(0.160f, 0.180f, 0.220f, 1.00f);
  c[ImGuiCol_ButtonHovered] = ImVec4(0.220f, 0.250f, 0.310f, 1.00f);
  c[ImGuiCol_ButtonActive] = ImVec4(0.260f, 0.300f, 0.370f, 1.00f);
  c[ImGuiCol_Header] = ImVec4(0.160f, 0.190f, 0.235f, 1.00f);
  c[ImGuiCol_HeaderHovered] = ImVec4(0.220f, 0.270f, 0.340f, 1.00f);
  c[ImGuiCol_HeaderActive] = ImVec4(0.260f, 0.320f, 0.400f, 1.00f);
  c[ImGuiCol_CheckMark] = ImVec4(0.29f, 0.87f, 0.50f, 1.00f);
  c[ImGuiCol_SliderGrab] = ImVec4(0.29f, 0.87f, 0.50f, 1.00f);
  c[ImGuiCol_SliderGrabActive] = ImVec4(0.40f, 0.95f, 0.60f, 1.00f);
  c[ImGuiCol_Separator] = ImVec4(0.18f, 0.20f, 0.25f, 1.00f);
  c[ImGuiCol_TableHeaderBg] = ImVec4(0.125f, 0.140f, 0.170f, 1.00f);
  c[ImGuiCol_TableBorderStrong] = ImVec4(0.20f, 0.22f, 0.27f, 1.00f);
  c[ImGuiCol_TableBorderLight] = ImVec4(0.15f, 0.17f, 0.21f, 1.00f);
  c[ImGuiCol_TableRowBgAlt] = ImVec4(0.100f, 0.112f, 0.138f, 1.00f);
  c[ImGuiCol_ScrollbarBg] = ImVec4(0.070f, 0.078f, 0.096f, 1.00f);
  c[ImGuiCol_ScrollbarGrab] = ImVec4(0.24f, 0.26f, 0.32f, 1.00f);
  c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.30f, 0.33f, 0.40f, 1.00f);
  c[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.36f, 0.40f, 0.48f, 1.00f);
}

std::string configPath() {
  char *pref = SDL_GetPrefPath("crumbtroller", "client");
  if (!pref) return "crumbtroller.ini";
  std::string path = std::string(pref) + "crumbtroller.ini";
  // One-time migration from the pre-rename (n64-sw-controller) config.
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    if (char *oldPref = SDL_GetPrefPath("n64-sw-controller", "client")) {
      const std::string oldPath = std::string(oldPref) + "n64-client.ini";
      SDL_free(oldPref);
      std::filesystem::copy_file(oldPath, path, std::filesystem::copy_options::none, ec);
    }
  }
  SDL_free(pref);
  return path;
}

void printHelp() {
  std::puts("crumbtroller client\n"
            "\n"
            "A compact Dear ImGui dashboard and YouTube-chat mapper for the\n"
            "N64 software controller firmware.\n"
            "\n"
            "Usage: crumbtroller [--help]\n"
            "\n"
            "Settings and OAuth tokens are stored in the per-user config folder:\n"
            "  SDL_GetPrefPath(\"crumbtroller\", \"client\")/crumbtroller.ini");
}

// --- logo.png decoding -------------------------------------------------------
// logo.png (embedded at build time by CMake) is decoded here for
// SDL_SetWindowIcon(). PNG inflate uses zlib when available at build time
// (N64_CLIENT_HAVE_ZLIB); without it, or on any decode failure, the icon is
// skipped and the window keeps its default icon — never fatal.

struct LogoImage {
  std::vector<unsigned char> rgba;
  int width = 0;
  int height = 0;
};

uint32_t logoBE32(const unsigned char *p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

int logoPaeth(int a, int b, int c) {
  const int p = a + b - c;
  const int pa = p > a ? p - a : a - p;
  const int pb = p > b ? p - b : b - p;
  const int pc = p > c ? p - c : c - p;
  if (pa <= pb && pa <= pc) return a;
  if (pb <= pc) return b;
  return c;
}

bool decodePngLogo(const unsigned char *d, size_t n, LogoImage &out) {
#ifdef N64_CLIENT_HAVE_ZLIB
  static const unsigned char kPngMagic[8] = {0x89, 0x50, 0x4E, 0x47,
                                             0x0D, 0x0A, 0x1A, 0x0A};
  if (n < 8 || std::memcmp(d, kPngMagic, 8) != 0) return false;

  uint32_t width = 0, height = 0;
  int colorType = -1;
  bool haveIhdr = false, haveIend = false;
  std::vector<unsigned char> palette;  // RGB triples (color type 3)
  std::vector<unsigned char> trns;     // per-index alpha (color type 3)
  std::vector<unsigned char> idat;
  size_t off = 8;
  while (off + 12 <= n) {
    const uint32_t len = logoBE32(d + off);
    if (len > n) return false;
    if (off + 12 + len > n) return false;
    const unsigned char *type = d + off + 4;
    const unsigned char *data = d + off + 8;
    if (std::memcmp(type, "IHDR", 4) == 0) {
      if (haveIhdr || len != 13) return false;
      width = logoBE32(data);
      height = logoBE32(data + 4);
      if (width == 0 || height == 0 || width > 4096 || height > 4096) return false;
      if (data[8] != 8) return false;  // 8-bit channels only
      colorType = data[9];
      if (data[10] != 0 || data[11] != 0) return false;  // compression/filter
      if (data[12] != 0) return false;                   // interlace unsupported
      haveIhdr = true;
    } else if (std::memcmp(type, "PLTE", 4) == 0) {
      palette.assign(data, data + len);
    } else if (std::memcmp(type, "tRNS", 4) == 0) {
      trns.assign(data, data + len);
    } else if (std::memcmp(type, "IDAT", 4) == 0) {
      idat.insert(idat.end(), data, data + len);
    } else if (std::memcmp(type, "IEND", 4) == 0) {
      haveIend = true;
      break;
    }
    off += 12 + len;
  }
  if (!haveIhdr || !haveIend || idat.empty()) return false;

  int channels = 0;
  switch (colorType) {
    case 0: channels = 1; break;  // grayscale
    case 2: channels = 3; break;  // RGB
    case 3: channels = 1; break;  // palette
    case 4: channels = 2; break;  // grayscale + alpha
    case 6: channels = 4; break;  // RGBA
    default: return false;
  }
  if (colorType == 3 && palette.empty()) return false;

  const size_t rowBytes = static_cast<size_t>(width) * channels;
  const size_t expected = static_cast<size_t>(height) * (rowBytes + 1);
  std::vector<unsigned char> raw(expected);
  uLongf rawLen = static_cast<uLongf>(expected);
  if (uncompress(raw.data(), &rawLen, idat.data(), static_cast<uLong>(idat.size())) !=
          Z_OK ||
      rawLen != expected)
    return false;

  // Undo PNG per-row filters into recon[] (no filter bytes).
  std::vector<unsigned char> recon(static_cast<size_t>(height) * rowBytes);
  for (uint32_t y = 0; y < height; y++) {
    const unsigned char *src = raw.data() + static_cast<size_t>(y) * (rowBytes + 1) + 1;
    const unsigned char filter = raw[static_cast<size_t>(y) * (rowBytes + 1)];
    if (filter > 4) return false;
    unsigned char *dst = recon.data() + static_cast<size_t>(y) * rowBytes;
    const unsigned char *prior =
        y > 0 ? recon.data() + static_cast<size_t>(y - 1) * rowBytes : nullptr;
    for (size_t i = 0; i < rowBytes; i++) {
      const int a = i >= static_cast<size_t>(channels) ? dst[i - channels] : 0;
      const int b = prior ? prior[i] : 0;
      const int c = (prior && i >= static_cast<size_t>(channels))
                        ? prior[i - channels]
                        : 0;
      int pred = 0;
      switch (filter) {
        case 1: pred = a; break;
        case 2: pred = b; break;
        case 3: pred = (a + b) / 2; break;
        case 4: pred = logoPaeth(a, b, c); break;
        default: pred = 0; break;
      }
      dst[i] = static_cast<unsigned char>(src[i] + pred);
    }
  }

  out.width = static_cast<int>(width);
  out.height = static_cast<int>(height);
  out.rgba.assign(static_cast<size_t>(width) * height * 4, 0);
  for (uint32_t y = 0; y < height; y++) {
    for (uint32_t x = 0; x < width; x++) {
      const unsigned char *px =
          recon.data() + (static_cast<size_t>(y) * width + x) * channels;
      unsigned char *o =
          out.rgba.data() + (static_cast<size_t>(y) * width + x) * 4;
      switch (colorType) {
        case 0:
          o[0] = o[1] = o[2] = px[0];
          o[3] = 255;
          break;
        case 2:
          o[0] = px[0]; o[1] = px[1]; o[2] = px[2]; o[3] = 255;
          break;
        case 3: {
          const size_t idx = px[0];
          if (idx * 3 + 2 >= palette.size()) return false;
          o[0] = palette[idx * 3];
          o[1] = palette[idx * 3 + 1];
          o[2] = palette[idx * 3 + 2];
          o[3] = idx < trns.size() ? trns[idx] : 255;
          break;
        }
        case 4:
          o[0] = o[1] = o[2] = px[0];
          o[3] = px[1];
          break;
        case 6:
          o[0] = px[0]; o[1] = px[1]; o[2] = px[2]; o[3] = px[3];
          break;
      }
    }
  }
  return true;
#else
  (void)d;
  (void)n;
  (void)out;
  return false;
#endif
}

void setWindowIcon(SDL_Window *window) {
  if (!window) return;
  LogoImage img;
  if (!decodePngLogo(kLogoPng, kLogoPngSize, img)) return;
  SDL_Surface *surf =
      SDL_CreateRGBSurfaceWithFormat(0, img.width, img.height, 32, SDL_PIXELFORMAT_RGBA32);
  if (!surf) return;
  for (int y = 0; y < img.height; y++) {
    std::memcpy(static_cast<unsigned char *>(surf->pixels) +
                    static_cast<size_t>(y) * surf->pitch,
                img.rgba.data() + static_cast<size_t>(y) * img.width * 4,
                static_cast<size_t>(img.width) * 4);
  }
  SDL_SetWindowIcon(window, surf);
  SDL_FreeSurface(surf);
  if (std::getenv("N64_CLIENT_ICON_DEBUG"))
    std::fprintf(stderr, "logo: using embedded icon %dx%d\n", img.width, img.height);
}
}  // namespace

int main(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
      printHelp();
      return 0;
    }
  }

#ifdef SDL_HINT_WINDOWS_DPI_AWARENESS
  SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
#endif
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_EVENTS) != 0) {
    std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }
  // Gamepads are optional; keep the app usable when the subsystem is missing.
  if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
    std::fprintf(stderr, "Gamepad support unavailable: %s\n", SDL_GetError());
  }

  std::string path = configPath();
  cfg::AppConfig config;
  std::string loadError;
  if (!cfg::load(config, path, loadError)) {
    std::fprintf(stderr, "Config: %s\n", loadError.c_str());
  }

#ifdef __APPLE__
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  const char *glslVersion = "#version 150";
#else
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  const char *glslVersion = "#version 130";
#endif
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

  SDL_Window *window = SDL_CreateWindow(
      "crumbtroller", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
      config.windowW, config.windowH,
      SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
  if (!window) {
    std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
    SDL_Quit();
    return 1;
  }
  SDL_SetWindowMinimumSize(window, 420, 520);
  setWindowIcon(window);  // embedded logo.png (best-effort, never fatal)

  SDL_GLContext gl = SDL_GL_CreateContext(window);
  if (!gl) {
    std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }
  SDL_GL_MakeCurrent(window, gl);
  SDL_GL_SetSwapInterval(1);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  ImGui::StyleColorsDark();
  applyStyle();
  ImGui_ImplSDL2_InitForOpenGL(window, gl);
  ImGui_ImplOpenGL3_Init(glslVersion);

  App app;
  std::string appError;
  if (!app.init(path, std::move(config), appError)) {
    std::fprintf(stderr, "Client init failed: %s\n", appError.c_str());
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }

  bool running = true;
  while (running) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      ImGui_ImplSDL2_ProcessEvent(&event);
      if (event.type == SDL_QUIT) running = false;
      if (event.type == SDL_WINDOWEVENT) {
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) app.onFocusLost();
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) app.onFocusGained();
        if (event.window.event == SDL_WINDOWEVENT_CLOSE &&
            event.window.windowID == SDL_GetWindowID(window)) {
          running = false;
        }
      }
    }

    int w = 0, h = 0;
    SDL_GetWindowSize(window, &w, &h);
    app.setWindowSize(w, h);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();
    app.frame();
    ImGui::Render();

    int fbw = 0, fbh = 0;
    SDL_GL_GetDrawableSize(window, &fbw, &fbh);
    glViewport(0, 0, fbw, fbh);
    glClearColor(0.070f, 0.078f, 0.096f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    SDL_GL_SwapWindow(window);
  }

  app.shutdown();
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplSDL2_Shutdown();
  ImGui::DestroyContext();
  SDL_GL_DeleteContext(gl);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}
