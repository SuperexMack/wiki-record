#pragma once
#include <cairo.h>
#include <mutex>
#include <vector>

namespace wr {

// Stores live laser-pointer strokes in normalized recorded-frame coordinates
// and draws them with Cairo. Thread-safe: the recorder samples pointer input
// on the main loop while GStreamer draws frames on a streaming thread.
class LaserOverlay {
 public:
  LaserOverlay() = default;

  // width_px is the trail thickness in output-frame pixels.
  // duration_sec <= 0 means trails stay until the recording ends.
  void configure(double duration_sec, int width_px);
  void reset();

  // Adds/extends the current stroke while `down` is true. A stroke remains for
  // `duration_sec` after the button is released.
  void sample(double now_sec, bool down, bool have_pos, double nx, double ny);
  void finish_active(double now_sec);

  // Draws into a Cairo target of the given size (used by GStreamer frames and
  // by the live screen overlay). width/height must be positive.
  void draw(cairo_t* cr, double now_sec, int width, int height) const;
  // Convenience overload for image surfaces (GStreamer cairooverlay frames).
  void draw(cairo_t* cr, double now_sec) const;

 private:
  struct Point {
    double t = 0, x = 0, y = 0;
  };
  struct Stroke {
    std::vector<Point> pts;
    double ended_at = -1.0;
    bool active = false;
  };

  void prune_locked(double now_sec);

  mutable std::mutex mu_;
  std::vector<Stroke> strokes_;
  int active_ = -1;
  double duration_sec_ = 0.0;  // 0 = permanent until recording ends
  int width_px_ = 8;
};

}  // namespace wr
