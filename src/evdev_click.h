#pragma once
#include <glib.h>
#include <functional>
#include <string>
#include <vector>

namespace wr {

// Reads mouse-button presses directly from Linux evdev (/dev/input/event*).
// Used on Wayland, where apps cannot poll the global pointer through GDK, to
// trigger the click sound and log click timing for Smart Zoom. Only button
// timing is reported here; pointer positions come from screen-cast cursor
// metadata.
class EvdevClickWatcher {
 public:
  using ClickListener = std::function<void()>;
  using LeftButtonListener = std::function<void(bool pressed)>;

  EvdevClickWatcher() = default;
  ~EvdevClickWatcher();
  EvdevClickWatcher(const EvdevClickWatcher&) = delete;
  EvdevClickWatcher& operator=(const EvdevClickWatcher&) = delete;

  // Probes whether at least one pointer event device is readable right now.
  static bool available();

  // Opens readable pointer devices and starts watching for hotplugged ones.
  // Returns false if no readable pointer device was found.
  bool start();
  void stop();
  bool running() const { return rescan_timer_ != 0; }
  bool has_device() const;

  ClickListener on_click;
  // Left-button press/release state for the live laser trail (Wayland).
  LeftButtonListener on_left_button;

 private:
  struct Device {
    EvdevClickWatcher* self = nullptr;
    std::string path;
    int fd = -1;
    guint watch = 0;
    bool dead = false;
    std::vector<unsigned char> pending;
  };

  static int open_pointer_device(const std::string& path);
  static gboolean io_cb(GIOChannel* ch, GIOCondition cond, gpointer data);
  static gboolean rescan_cb(gpointer self);
  void rescan();
  void add_device(const std::string& path);
  void drain_device(Device* d);
  void mark_dead(Device* d);
  void delete_device(Device* d);
  void emit_button(int code, bool pressed);
  void emit_click(int code);

  std::vector<Device*> devices_;
  guint rescan_timer_ = 0;
  gint64 last_button_us_ = 0;
  int last_button_code_ = 0;
  bool last_button_pressed_ = false;
  gint64 last_click_us_ = 0;
  int last_click_code_ = 0;
};

}  // namespace wr
