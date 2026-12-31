#pragma once
#include <functional>
#include "recorder.h"

namespace wr {

// Status-area icon (StatusNotifier / AppIndicator). `available()` is false when the
// library is missing; the desktop may still not display it (e.g. GNOME needs the
// AppIndicator extension), so the app never relies on it exclusively.
class Tray {
 public:
  Tray();
  bool available() const { return available_; }
  void set_state(RecState s);
  void set_laser_active(bool on);
  std::function<void(const char* action)> on_action;

 private:
  bool available_ = false;
  void* indicator_ = nullptr;
  void* items_[7] = {};
  bool laser_active_ = false;
};

}  // namespace wr
