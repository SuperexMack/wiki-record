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

  ZoomTracker() = default;
  ~ZoomTracker();
  ZoomTracker(const ZoomTracker&) = delete;
  ZoomTracker& operator=(const ZoomTracker&) = delete;

  bool start(const Rect& area, Clock clock, Gate gate);
  ZoomLog stop();
  bool running() const { return timer_ != 0; }
  ClickListener on_click;

 private:
  static gboolean poll_cb(gpointer self);
  void poll();

  guint timer_ = 0;
  Rect area_;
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