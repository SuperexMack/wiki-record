#pragma once
#include <gtk/gtk.h>
#include <functional>
#include <string>
#include "recorder.h"   // Rect

namespace wr {

// Full-screen overlay for drawing / moving / resizing a rectangle.
// It never starts anything: the caller's callback runs only after the user
// presses the explicit confirm button (or with ok=false on Cancel / Esc).
// The rectangle is returned in logical (GDK) screen coordinates.
// On the Wayland portal-backdrop fallback, `prefetched_screenshot` is the path
// of the full-desktop PNG already captured for the backdrop (caller owns it),
// so an immediate screenshot does not trigger a second portal capture/shutter.
class RegionSelector {
 public:
  using Done = std::function<void(bool ok, Rect logical_rect,
                                  const std::string& prefetched_screenshot)>;
  static void run(int monitor_index, const char* title, const char* confirm_label, Rect initial,
                  Done done);
};

}  // namespace wr
