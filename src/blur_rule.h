#pragma once
#include <algorithm>

namespace wr {

// A post-recording blur rule. x/y/w/h are normalized (0..1) to the video
// frame, start/end are in seconds.
struct BlurRule {
  double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
  double start = 0.0, end = 0.0;

  bool rect_valid() const { return w > 0.0 && h > 0.0; }
  // frame_duration > 0 makes the rule also cover the frame that is on screen
  // during a very narrow window (e.g. a 1-2 ms window between frame PTSs).
  bool active_at(double t, double frame_duration = 0.0) const {
    if (!rect_valid()) return false;
    if (frame_duration > 0.0)
      return t + frame_duration > start + 1e-12 && t < end;
    return t + 1e-9 >= start && t < end;
  }
};

}  // namespace wr
