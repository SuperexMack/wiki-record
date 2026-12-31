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
  bool cursor_metadata = false;  // stream provides cursor position metadata
};

// `cursor_metadata` requests cursor position metadata instead of embedding the
// cursor (Smart Zoom, and the laser pointer input fallback on Wayland). Falls back to
// show_cursor if unsupported.
bool screencast_open(ScreenCastSession& s, bool show_cursor, bool cursor_metadata,
                     std::string& err);
void screencast_close(ScreenCastSession& s);

// Screenshot portal: returns path of a PNG file (portal-owned) or empty on failure.
std::string portal_screenshot(std::string& err);

bool session_is_wayland();

}  // namespace wr
