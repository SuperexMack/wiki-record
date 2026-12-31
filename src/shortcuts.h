#pragma once
#include <functional>

namespace wr {

// Global Ctrl+Alt+S/R/P/Q/L hotkeys. Works on X11 sessions (XGrabKey). Wayland has no
// portable global-hotkey API, so install() returns false there; use the
// `wiki-record --screenshot-region|--pause-toggle|--stop|--show` commands bound to
// custom keyboard shortcuts in the desktop settings instead.
class Shortcuts {
 public:
  using Callback = std::function<void(const char* action)>;
  bool install(Callback cb);
};

}  // namespace wr
