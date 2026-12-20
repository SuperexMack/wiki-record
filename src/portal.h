#pragma once
#include <gio/gio.h>
#include <string>

namespace wr {

// XDG Desktop Portal ScreenCast session (Wayland). The portal shows its own
// picker so the user chooses the display; we receive a PipeWire node + fd.
struct ScreenCastSession {
  GDBusConnection* conn = nullptr;
  std::string session_path;
  int fd = -1;
  unsigned node = 0;
  int width = 0, height = 0;   // stream size if the portal reports it
};

bool screencast_open(ScreenCastSession& s, bool show_cursor, std::string& err);
void screencast_close(ScreenCastSession& s);

// Screenshot portal: returns path of a PNG file (portal-owned) or empty on failure.
std::string portal_screenshot(std::string& err);

bool session_is_wayland();

}  // namespace wr
