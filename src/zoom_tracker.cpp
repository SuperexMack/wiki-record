#include "zoom_tracker.h"
#include <gdk/gdk.h>
#include <algorithm>
#include <utility>

namespace wr {

ZoomTracker::~ZoomTracker() {
  if (timer_) g_source_remove(timer_);
}

void ZoomTracker::reset_state() {
  log_ = ZoomLog();
  was_down_ = false;
  last_move_t_ = -1;
  last_x_ = last_y_ = -1;
  last_in_x_ = last_in_y_ = 0.5;
  have_in_ = false;
}

bool ZoomTracker::start(const Rect& area, Clock clock, Gate gate) {
  stop();
  if (!area.valid() || session_is_wayland()) return false;
  GdkDisplay* d = gdk_display_get_default();
  if (!d || !gdk_display_get_default_seat(d)) return false;
  area_ = area;
  wayland_ = false;
  pointer_ = nullptr;
  clock_ = std::move(clock);
  gate_ = std::move(gate);
  reset_state();
  timer_ = g_timeout_add(10, poll_cb, this);
  return true;
}

bool ZoomTracker::start_wayland(Clock clock, Gate gate, PointerProvider pointer) {
  stop();
  if (!clock || !gate || !pointer) return false;
  wayland_ = true;
  pointer_ = std::move(pointer);
  clock_ = std::move(clock);
  gate_ = std::move(gate);
  reset_state();
  timer_ = g_timeout_add(10, poll_cb, this);
  return true;
}

ZoomLog ZoomTracker::stop() {
  if (timer_) {
    g_source_remove(timer_);
    timer_ = 0;
  }
  wayland_ = false;
  pointer_ = nullptr;
  ZoomLog out = std::move(log_);
  log_ = ZoomLog();
  return out;
}

gboolean ZoomTracker::poll_cb(gpointer self) {
  static_cast<ZoomTracker*>(self)->poll();
  return G_SOURCE_CONTINUE;
}

void ZoomTracker::poll() {
  if (wayland_) {
    poll_wayland();
    return;
  }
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
  if (inside) {
    last_in_x_ = std::clamp(nx, 0.0, 1.0);
    last_in_y_ = std::clamp(ny, 0.0, 1.0);
    have_in_ = true;
  }
  if (inside && down && !was_down_) {
    ClickEvent c{t, last_in_x_, last_in_y_};
    log_.clicks.push_back(c);
    if (on_click) on_click(c);
  }
  was_down_ = down;
  if (!have_in_) return;
  // If the pointer leaves the recorded area, keep the camera at the last
  // in-frame position instead of dragging it toward an edge.
  double cx = last_in_x_;
  double cy = last_in_y_;
  bool moved = cx != last_x_ || cy != last_y_;
  // Stationary keepalive only every 2s: the old 200ms sample grew the log
  // (and export-time scans) for the whole recording with no benefit.
  if ((moved && t - last_move_t_ >= 0.016) || t - last_move_t_ >= 2.0) {
    log_.moves.push_back({t, cx, cy});
    last_move_t_ = t;
    last_x_ = cx;
    last_y_ = cy;
  }
}

void ZoomTracker::poll_wayland() {
  if (!clock_ || !gate_ || !pointer_) return;
  if (!gate_()) return;
  double nx = 0, ny = 0;
  if (!pointer_(nx, ny)) return;
  double t = clock_();
  bool inside = nx >= 0 && nx <= 1 && ny >= 0 && ny <= 1;
  if (inside) {
    last_in_x_ = std::clamp(nx, 0.0, 1.0);
    last_in_y_ = std::clamp(ny, 0.0, 1.0);
    have_in_ = true;
  }
  if (!have_in_) return;
  double cx = last_in_x_;
  double cy = last_in_y_;
  bool moved = cx != last_x_ || cy != last_y_;
  if ((moved && t - last_move_t_ >= 0.016) || t - last_move_t_ >= 2.0) {
    log_.moves.push_back({t, cx, cy});
    last_move_t_ = t;
    last_x_ = cx;
    last_y_ = cy;
  }
}

void ZoomTracker::note_click() {
  if (!timer_ || !wayland_ || !clock_ || !gate_ || !pointer_) return;
  if (!gate_()) return;
  double nx = 0, ny = 0;
  if (!pointer_(nx, ny)) return;
  if (nx < 0 || nx > 1 || ny < 0 || ny > 1) return;
  double t = clock_();
  // Click sound is handled by the evdev watcher on Wayland; only log the
  // click position here so smart zoom starts its segment at the right spot.
  log_.clicks.push_back({t, nx, ny});
}

}  // namespace wr