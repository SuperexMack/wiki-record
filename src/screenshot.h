#pragma once
#include <string>
#include "recorder.h"   // Rect

namespace wr {

// Captures a PNG. `area` invalid => whole `monitor`. Rects are in device pixels (X11)
// or logical coordinates (Wayland portal path; scaled internally).
// `prefetched_full` optionally names a full-desktop portal capture to reuse (and
// delete) instead of requesting a second portal screenshot; used by the region
// selector fallback so it does not trigger two shutter sounds.
bool take_screenshot(const Rect& monitor, const Rect& area, bool show_cursor, const std::string& path,
                     std::string& err, const std::string& prefetched_full = {});

}  // namespace wr
