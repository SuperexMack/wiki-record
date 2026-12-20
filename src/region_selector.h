#pragma once
#include <gtk/gtk.h>
#include <functional>
#include "recorder.h"   // Rect

namespace wr {

// Full-screen overlay for drawing / moving / resizing a rectangle.
// It never starts anything: the caller's callback runs only after the user
// presses the explicit confirm button (or with ok=false on Cancel / Esc).
// The rectangle is returned in logical (GDK) screen coordinates.
class RegionSelector {
 public:
  using Done = std::function<void(bool ok, Rect logical_rect)>;
  static void run(int monitor_index, const char* title, const char* confirm_label, Rect initial,
                  Done done);
};

}  // namespace wr
