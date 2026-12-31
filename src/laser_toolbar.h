#pragma once
#include <gtk/gtk.h>
#include <functional>
#include "recorder.h"

namespace wr {

// Floating control bar shown while a laser-enabled recording is running. It
// contains a drag grip plus Pause/Resume laser and Erase all buttons.
//
// On X11 the bar is its own small override-redirect window so it never paints
// a full-screen transparent surface; on Wayland it lives inside a transparent
// full-monitor overlay window whose input region is restricted to the bar.
// Every click outside the bar passes through to the apps underneath on both
// backends. Drag the grip/bar background to move it anywhere on the monitor.
class LaserToolbar {
 public:
  LaserToolbar() = default;
  ~LaserToolbar();
  LaserToolbar(const LaserToolbar&) = delete;
  LaserToolbar& operator=(const LaserToolbar&) = delete;

  void show(const Rect& area, bool laser_on);
  void hide();
  bool visible() const { return visible_; }
  bool dragging() const { return dragging_; }
  void set_laser_on(bool on);
  Rect geometry() const { return geometry_; }

  std::function<void()> on_toggle_laser;
  std::function<void()> on_erase_all;
  std::function<void()> on_escape;
  std::function<void(const Rect&)> on_geometry_changed;

 private:
  void build();
  void update_geometry();
  void update_input_region();
  void queue_update();
  void move_drag(double cur_x, double cur_y);
  void finish_drag();
  void install_root_filter();
  void remove_root_filter();
  bool point_in_button(GtkWidget* button, double x, double y) const;
  static gboolean idle_update_cb(gpointer data);
  static gboolean on_draw(GtkWidget*, cairo_t* cr, gpointer data);
  static void on_realize(GtkWidget*, gpointer data);
  static gboolean on_configure(GtkWidget*, GdkEvent*, gpointer data);
  static gboolean on_size_allocate(GtkWidget*, GdkRectangle*, gpointer data);
  static gboolean on_map(GtkWidget*, GdkEvent*, gpointer data);
  static gboolean on_key_press(GtkWidget*, GdkEventKey*, gpointer data);
  static gboolean on_button_press(GtkWidget*, GdkEventButton*, gpointer data);
  static gboolean on_motion(GtkWidget*, GdkEventMotion*, gpointer data);
  static gboolean on_button_release(GtkWidget*, GdkEventButton*, gpointer data);
  static gboolean on_delete(GtkWidget*, GdkEvent*, gpointer data);
  static GdkFilterReturn x11_root_filter(GdkXEvent*, GdkEvent*, gpointer data);

  GtkWidget* win_ = nullptr;
  GtkWidget* fixed_ = nullptr;
  GtkWidget* box_ = nullptr;
  GtkWidget* grip_ = nullptr;
  GtkWidget* toggle_btn_ = nullptr;
  GtkWidget* erase_btn_ = nullptr;
  GdkRectangle monitor_{};
  Rect local_{};
  Rect geometry_{};
  Rect applied_{};
  guint update_idle_ = 0;
  bool visible_ = false;
  bool laser_on_ = false;
  bool x11_ = false;
  bool moved_ = false;
  bool dragging_ = false;
  bool updating_ = false;
  bool root_filter_installed_ = false;
  double drag_press_x_ = 0.0;
  double drag_press_y_ = 0.0;
  Rect drag_start_{};
};

}  // namespace wr
