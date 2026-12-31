#pragma once
#include <gtk/gtk.h>
#include <functional>
#include <string>
#include "recorder.h"

namespace wr {

// Captures pointer input for the duration of "Laser mode" so left-button drags
// draw the laser trail without selecting text, dragging links, or clicking
// controls in the underlying applications.
//
// X11: grabs the pointer and keyboard on the root window and shows a crosshair
// cursor. Escape (or the global shortcut) releases the grab.
// Wayland: maps a transparent fullscreen overlay window that receives pointer
// input while keeping the composited desktop (and recording) visually unchanged.
// Pointer coordinates from that overlay drive the laser trail directly.
//
// A separate click-through live overlay window shows the current laser strokes
// on the physical screen while recording. It is also visible while Laser mode
// is paused or off, so permanent trails stay consistent with the recording.
class LaserCapture {
 public:
  LaserCapture() = default;
  ~LaserCapture();
  LaserCapture(const LaserCapture&) = delete;
  LaserCapture& operator=(const LaserCapture&) = delete;

  bool start(const Rect& area, std::string& err);
  void stop();
  bool active() const { return active_; }

  // Checks whether a transparent live overlay can be created on this display
  // without mapping it yet (used on Wayland before the portal picker opens).
  bool live_supported(std::string& err) const;
  // Creates/shows the click-through live laser overlay for this recording.
  bool start_live(const Rect& area, std::string& err);
  void stop_live();
  bool live_active() const { return live_ok_; }

  // Called on the main loop after Escape is pressed while capture is active.
  std::function<void()> on_escape;
  // Wayland: pointer events captured by the transparent overlay, mapped to
  // normalized coordinates inside the recorded area.
  std::function<void(bool down, bool have, double nx, double ny)> on_pointer;
  // Draws the current live laser strokes into the live overlay.
  std::function<void(cairo_t* cr, int width, int height)> on_draw;
  // Screen rectangle occupied by the floating laser toolbar. Input there is
  // left to the toolbar and must not create laser strokes.
  void set_pointer_block_rect(const Rect& r);
  void refresh();

 private:
  bool start_x11(std::string& err);
  void stop_x11();
  bool start_wayland(const Rect& area, std::string& err);
  void stop_wayland();
  void queue_escape();
  void update_wayland_input_region();
  static void pick_monitor(const Rect& area, GdkRectangle& mon, int& idx);

  static GdkFilterReturn x11_filter(GdkXEvent* xevent, GdkEvent* event, gpointer data);
  static gboolean live_draw_cb(GtkWidget* widget, cairo_t* cr, gpointer data);
  static gboolean overlay_draw_cb(GtkWidget* widget, cairo_t* cr, gpointer data);
  static gboolean draw_tick_cb(gpointer data);
  static gboolean overlay_key_cb(GtkWidget* widget, GdkEventKey* event, gpointer data);
  static gboolean overlay_delete_cb(GtkWidget* widget, GdkEvent* event, gpointer data);
  static gboolean overlay_motion_cb(GtkWidget* widget, GdkEventMotion* event, gpointer data);
  static gboolean overlay_button_cb(GtkWidget* widget, GdkEventButton* event, gpointer data);
  static gboolean overlay_enter_cb(GtkWidget* widget, GdkEventCrossing* event, gpointer data);
  static gboolean overlay_leave_cb(GtkWidget* widget, GdkEventCrossing* event, gpointer data);
  static gboolean overlay_configure_cb(GtkWidget* widget, GdkEvent* event, gpointer data);
  static void live_realize_cb(GtkWidget* widget, gpointer data);
  static void make_click_through(GtkWidget* widget);
  void emit_wayland_pointer(double x, double y, bool down);

  bool active_ = false;
  bool x11_ = false;
  void* xdisplay_ = nullptr;
  unsigned long xcursor_ = 0;
  bool x11_filter_installed_ = false;
  GtkWidget* overlay_ = nullptr;   // Wayland input-only overlay
  GtkWidget* live_ = nullptr;      // click-through live laser window
  guint escape_idle_ = 0;
  GdkRectangle monitor_{};         // monitor for input overlay
  Rect area_{};                    // recorded area for input mapping
  GdkRectangle live_monitor_{};
  Rect live_area_{};
  Rect block_rect_;
  bool wayland_down_ = false;
  bool live_ok_ = false;
  guint draw_timer_ = 0;
};

}  // namespace wr
