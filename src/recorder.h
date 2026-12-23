#pragma once
#include <gst/gst.h>
#include <functional>
#include <string>
#include "portal.h"
#include "click_sound.h"

namespace wr {

struct Rect {
  int x = 0, y = 0, w = 0, h = 0;
  bool valid() const { return w > 0 && h > 0; }
};

struct RecordOptions {
  int fps = 30;
  int quality = 1;             // 0 low, 1 medium, 2 high
  std::string format = "mp4";  // mp4 | mkv
  std::string path;
  bool show_cursor = true;
  Rect monitor;                // X11: geometry of the display to record
  Rect area;                   // optional region, screen coordinates (invalid = whole display)
  bool mic = false;
  std::string mic_device;
  bool system_audio = false;
  std::string system_device;
  bool click_sound = false;    // add synthesized mouse-click sounds
  int border_style = -1;       // -1 = no border
};

enum class RecState { Idle, Recording, Paused, Stopping };

class Recorder {
 public:
  Recorder() = default;
  ~Recorder();

  bool start(const RecordOptions& opts, std::string& err);
  void pause();
  void resume();
  void stop();

  void set_mic_muted(bool m);
  void set_system_muted(bool m);
  void trigger_click_sound();

  RecState state() const { return state_; }
  double elapsed() const;
  const std::string& path() const { return opts_.path; }

  std::function<void(RecState)> on_state;
  std::function<void(const std::string&)> on_error;
  std::function<void(const std::string&)> on_finished;  // path of the saved file

 private:
  static gboolean bus_cb(GstBus*, GstMessage* msg, gpointer self);
  static gboolean stop_timeout_cb(gpointer self);
  static gboolean click_timer_cb(gpointer self);
  void push_click_audio();
  void end_click_audio();
  void cleanup_click_audio();
  void handle_message(GstMessage* msg);
  void finish(bool ok, const std::string& err);
  void set_state(RecState s);
  std::string build_description(const RecordOptions& o, std::string& err);

  GstElement* pipeline_ = nullptr;
  GstElement* click_src_ = nullptr;
  guint bus_watch_ = 0;
  guint stop_timer_ = 0;
  guint click_timer_ = 0;
  int64_t click_samples_ = 0;
  ClickSynth click_synth_;
  RecState state_ = RecState::Idle;
  RecordOptions opts_;
  ScreenCastSession cast_;
  gint64 start_us_ = 0, paused_total_us_ = 0, pause_start_us_ = 0;
  bool wayland_ = false;
};

}  // namespace wr