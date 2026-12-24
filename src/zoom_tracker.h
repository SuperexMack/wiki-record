#pragma once
#include <glib.h>
#include <functional>
#include <vector>
#include "recorder.h"

namespace wr {

struct PointerSample {
  double t = 0, x = 0, y = 0;
};

struct ClickEvent {
  double t = 0, x = 0, y = 0;
};

struct ZoomLog {
  std::vector<PointerSample> moves;
  std::vector<ClickEvent> clicks;
};

class ZoomTracker {
 public:
  using Clock = std::function<double()>;
  using Gate = std::function<bool()>;
  using ClickListener = std::function<void(const ClickEvent&)>;
  // X11 reads the pointer through GDK. On Wayland the recorder supplies the
  // cursor position from screen-cast metadata, normalized to the captured frame.
  using PointerProvider = std::function<bool(double& x, double& y)>;

  ZoomTracker() = default;
  ~ZoomTracker();
  ZoomTracker(const ZoomTracker&) = delete;
  ZoomTracker& operator=(const ZoomTracker&) = delete;

  bool start(const Rect& area, Clock clock, Gate gate);
  bool start_wayland(Clock clock, Gate gate, PointerProvider pointer);
  ZoomLog stop();
  bool running() const { return timer_ != 0; }
  ClickListener on_click;

  // Wayland: log a click using the latest cursor position from `pointer`.
  void note_click();

 private:
  static gboolean poll_cb(gpointer self);
  void poll();
  void poll_wayland();
  void reset_state();

  guint timer_ = 0;
  Rect area_;
  bool wayland_ = false;
  PointerProvider pointer_;
  Clock clock_;
  Gate gate_;
  ZoomLog log_;
  bool was_down_ = false;
  double last_move_t_ = -1;
  double last_x_ = -1, last_y_ = -1;
  double last_in_x_ = 0.5, last_in_y_ = 0.5;
  bool have_in_ = false;
};

}  // namespace wr