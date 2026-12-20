#pragma once
#include <string>
#include "recorder.h"   // Rect

namespace wr {

// Captures a PNG. `area` invalid => whole `monitor`. Rects are in device pixels (X11)
// or logical coordinates (Wayland portal path; scaled internally).
// `desktop` is the union of all monitors in the same logical coordinates as `monitor`.
bool take_screenshot(const Rect& monitor, const Rect& area, bool show_cursor, const std::string& path,
                     std::string& err);

}  // namespace wr
