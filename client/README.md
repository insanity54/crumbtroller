## Features

- **Dashboard** ;  the controller from `src/crumbtroller.svg`, with momentary (hold-only) buttons and an L/R/Z overlay. The analog stick is click-dragged and springs back on release; it also contributes when the window is scaled. The SVG and clickable regions always stay aligned regardless of window size.
- **Serial** ;  port picker/detection, connect/disconnect, live link status. State is sent as `SET <btn_hex16> <x> <y>` at up to 60 Hz when it changes. `NEUTRAL` is sent on connect, disconnect, window focus loss, and exit.
- **YouTube chat** ;  enter a live video URL/ID to receive live chat messages. Public chats use YouTube's web live-chat endpoint (low latency, no API quota, no sign-in needed); Google OAuth enables the official Data API fallback for private or restricted chats. Only the live chat of an active broadcast can be read.
- **Chat to controller mappings** ;  full CRUD with case-insensitive `Exact` or `Contains` matching, multi-button actions, stick percentages, and a hold time. First enabled match wins. Defaults cover every N64 button, all four stick directions, and `neutral`.
- **Gamepad** ;  SDL2 gamepad support with the same button/analog mappings as keyboard/mouse. The left stick controls the analog stick; A/B/X/Y/L/R/LB/RB/Start/Back/D-pad all map to their N64 counterparts. Gamepad input is momentary and is suspended when the window loses focus.
- **Compact UI** ;  default window is 560×720 and the minimum is 420×520.

## Build dependencies per platform

### Linux (X11 / Wayland)
```
sudo apt-get install build-essential cmake libsdl2-dev libopengl-dev \
  libcurl4-openssl-dev zlib1g-dev
```

### macOS
```
brew install cmake sdl2 opengl curl
```

### Windows (MSVC / MinGW)
```
cmake --install ...  # use vcpkg or conan for SDL2/OpenGL/curl
```

## OAuth setup
OAuth is optional for public live chat. To enable the official API fallback for private or restricted chats, create a Google Cloud project with YouTube Data API v3 access, create an OAuth client with a loopback redirect URI (default `http://127.0.0.1:8765`), and enter the client ID, client secret, and redirect URI in the Setup tab.

## Mapping semantics
See the `client/README.md` mapping defaults and match mode docs.
