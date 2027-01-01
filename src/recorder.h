#pragma once
#include <gst/gst.h>
#include <cairo.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include "portal.h"
#include "click_sound.h"
#include "blur_rule.h"
#include "laser_overlay.h"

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
  bool track_cursor = false;   // Wayland: request cursor metadata for smart zoom
  bool live_blur = false;      // blur selected screen areas in every frame while recording
  std::vector<BlurRule> live_blur_rules;  // normalized to the recorded screen area
  bool laser = false;          // draw glowing laser-pointer strokes while dragging
  bool laser_burn_in = true;   // false when the live screen overlay is captured instead
  int laser_duration_sec = 0;  // 0 = permanent until recording ends
  int laser_width = 8;         // trail thickness in output pixels
  Rect laser_area;             // logical screen area for X11 pointer mapping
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
  // Wayland: evdev left-button press/release for laser drawing.
  void laser_button(bool down);
  // Main window enables this only while pointer-safe Laser mode is active.
  void set_laser_drawing(bool on);
  // Wayland Laser mode: pointer state from the transparent input overlay.
  void set_laser_pointer(bool down, bool have, double nx, double ny);
  // Clears all laser strokes (on-screen live layer and recorded video layer).
  void clear_laser();
  // Draws the current live laser strokes for a live on-screen overlay.
  void draw_laser_live(cairo_t* cr, int width, int height) const;
  // Screen rectangle occupied by the floating laser toolbar; pointer input
  // over it must not create laser strokes.
  void set_laser_block_rect(const Rect& r) { laser_block_rect_ = r; }

  RecState state() const { return state_; }
  double elapsed() const;
  const std::string& path() const { return opts_.path; }
  bool cursor_metadata_active() const { return wayland_ && cast_.cursor_metadata; }
  // Latest cursor position on Wayland, normalized to the recorded frame.
  bool cursor_normalized(double& x, double& y) const;
  // Wayland: true only when the current buffer actually reported a cursor.
  bool cursor_visible_position(double& x, double& y) const;

  std::function<void(RecState)> on_state;
  std::function<void(const std::string&)> on_error;
  std::function<void(const std::string&)> on_finished;  // path of the saved file

 private:
  static gboolean bus_cb(GstBus*, GstMessage* msg, gpointer self);
  static gboolean stop_timeout_cb(gpointer self);
  static gboolean click_timer_cb(gpointer self);
  static gboolean laser_timer_cb(gpointer self);
  static void laser_draw_cb(GstElement*, cairo_t*, guint64, guint64, gpointer self);
  void laser_tick();
  void cleanup_laser();
  void push_click_audio();
  void end_click_audio();
  void cleanup_click_audio();
  void handle_message(GstMessage* msg);
  void finish(bool ok, const std::string& err);
  void set_state(RecState s);
  std::string build_description(const RecordOptions& o, bool want_cursor_metadata,
                                bool system_memory, std::string& err);

  static GstPadProbeReturn cursor_probe_cb(GstPad*, GstPadProbeInfo*, gpointer self);
  static void cursor_draw_cb(GstElement*, cairo_t*, guint64, guint64, gpointer self);
  void update_cursor_from_buffer(GstBuffer* buf);
  void attach_cursor_overlay();
  void cleanup_cursor_overlay();

  GstElement* pipeline_ = nullptr;
  std::string pipeline_desc_;
  bool in_start_pump_ = false;     // true while start() polls the bus for early errors
  bool early_failure_ = false;     // set by handle_message during that pump
  GstElement* click_src_ = nullptr;
  GstPad* cursor_probe_pad_ = nullptr;
  gulong cursor_probe_id_ = 0;
  guint bus_watch_ = 0;
  guint stop_timer_ = 0;
  guint click_timer_ = 0;
  guint laser_timer_ = 0;
  int64_t click_samples_ = 0;
  ClickSynth click_synth_;
  RecState state_ = RecState::Idle;
  RecordOptions opts_;
  ScreenCastSession cast_;
  gint64 start_us_ = 0, paused_total_us_ = 0, pause_start_us_ = 0;
  bool wayland_ = false;
  int crop_left_ = 0, crop_top_ = 0, crop_right_ = 0, crop_bottom_ = 0;
  mutable std::mutex cursor_mu_;
  bool have_cursor_ = false;
  bool cursor_visible_ = false;
  double cursor_nx_ = 0.5, cursor_ny_ = 0.5;
  int cursor_px_ = 0, cursor_py_ = 0;
  int cursor_frame_w_ = 0, cursor_frame_h_ = 0;
  LaserOverlay laser_overlay_;
  std::atomic<double> laser_now_sec_{0.0};
  std::atomic<bool> laser_drawing_{true};
  bool laser_wayland_button_down_ = false;
  bool laser_overlay_pointer_active_ = false;
  bool laser_overlay_pointer_down_ = false;
  bool laser_overlay_pointer_have_ = false;
  double laser_overlay_pointer_nx_ = 0.0;
  double laser_overlay_pointer_ny_ = 0.0;
  Rect laser_block_rect_;
};

}  // namespace wr