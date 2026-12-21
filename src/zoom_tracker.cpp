#include "zoom_tracker.h"
#include <gdk/gdk.h>
#include <algorithm>

namespace wr {

ZoomTracker::~ZoomTracker() {
  if (timer_) g_source_remove(timer_);
}

bool ZoomTracker::start(const Rect& area, Clock clock, Gate gate) {
  stop();
  if (!area.valid() || session_is_wayland()) return false;
  GdkDisplay* d = gdk_display_get_default();
  if (!d || !gdk_display_get_default_seat(d)) return false;
  area_ = area;
  clock_ = std::move(clock);
  gate_ = std::move(gate);
  log_ = ZoomLog();
  was_down_ = false;
  last_move_t_ = -1;
  last_x_ = last_y_ = -1;
  timer_ = g_timeout_add(12, poll_cb, this);
  return true;
}

ZoomLog ZoomTracker::stop() {
  if (timer_) {
    g_source_remove(timer_);
    timer_ = 0;
  }
  ZoomLog out = std::move(log_);
  log_ = ZoomLog();
  return out;
}

gboolean ZoomTracker::poll_cb(gpointer self) {
  static_cast<ZoomTracker*>(self)->poll();
  return G_SOURCE_CONTINUE;
}

void ZoomTracker::poll() {
  if (!clock_ || !gate_) return;
  GdkDisplay* d = gdk_display_get_default();
  if (!d) return;
  GdkSeat* seat = gdk_display_get_default_seat(d);
  if (!seat) return;
  GdkDevice* ptr = gdk_seat_get_pointer(seat);
  if (!ptr) return;
  gdouble x = 0, y = 0;
  GdkModifierType mask = GdkModifierType(0);
  gdk_window_get_device_position_double(gdk_get_default_root_window(), ptr, &x, &y, &mask);
  bool down = (mask & (GDK_BUTTON1_MASK | GDK_BUTTON2_MASK | GDK_BUTTON3_MASK)) != 0;
  if (!gate_()) {
    was_down_ = down;
    return;
  }
  double t = clock_();
  double nx = (x - area_.x) / area_.w;
  double ny = (y - area_.y) / area_.h;
  bool inside = nx >= 0 && nx <= 1 && ny >= 0 && ny <= 1;
  double cx = std::clamp(nx, 0.0, 1.0);
  double cy = std::clamp(ny, 0.0, 1.0);
  if (down && !was_down_ && inside) log_.clicks.push_back({t, cx, cy});
  was_down_ = down;
  bool moved = cx != last_x_ || cy != last_y_;
  if ((moved && t - last_move_t_ >= 0.03) || t - last_move_t_ >= 0.25) {
    log_.moves.push_back({t, cx, cy});
    last_move_t_ = t;
    last_x_ = cx;
    last_y_ = cy;
  }
}

}  // namespace wr