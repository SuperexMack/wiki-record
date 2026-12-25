#pragma once
#include <algorithm>

namespace wr {

// A post-recording blur rule. x/y/w/h are normalized (0..1) to the video
// frame, start/end are in seconds.
struct BlurRule {
  double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
  double start = 0.0, end = 0.0;

  bool rect_valid() const { return w > 0.0 && h > 0.0; }
  bool active_at(double t) const {
    return rect_valid() && t + 1e-9 >= start && t < end;
  }
};

}  // namespace wr
