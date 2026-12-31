#include "laser_capture.h"
#include "portal.h"
#include <algorithm>
#include <gdk/gdk.h>
#ifdef WR_HAVE_X11
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#endif

namespace wr {

#ifdef WR_HAVE_X11
namespace {

bool g_x11_error = false;
int on_x11_error(Display*, XErrorEvent*) {
  g_x11_error = true;
  return 0;
}

// Ask the compositor not to unredirect this transparent fullscreen window.
// Some compositors bypass compositing for fullscreen windows; an ARGB window
// whose transparent pixels are all zero would then show up opaque black and
// cover the desktop below it.
void disable_compositor_bypass(GdkWindow* gw) {
  if (!gw || !GDK_IS_X11_WINDOW(gw)) return;
  GdkDisplay* d = gdk_window_get_display(gw);
  Display* xd = GDK_DISPLAY_XDISPLAY(d);
  Window xw = GDK_WINDOW_XID(gw);
  if (!xd || !xw) return;
  Atom atom = XInternAtom(xd, "_NET_WM_BYPASS_COMPOSITOR", False);
  if (!atom) return;
  unsigned long value = 0;
  XChangeProperty(xd, xw, atom, XA_CARDINAL, 32, PropModeReplace,
                  reinterpret_cast<const unsigned char*>(&value), 1);
  XFlush(xd);
}

}  // namespace
#endif

LaserCapture::~LaserCapture() {
  stop();
  stop_live();
  if (overlay_) {
    gtk_widget_destroy(overlay_);
    overlay_ = nullptr;
  }
  if (live_) {
    gtk_widget_destroy(live_);
    live_ = nullptr;
  }
}

void LaserCapture::pick_monitor(const Rect& area, GdkRectangle& mon, int& idx) {
  GdkDisplay* d = gdk_display_get_default();
  int n = d ? gdk_display_get_n_monitors(d) : 0;
  idx = 0;
  mon = GdkRectangle{};
  if (n <= 0) return;
  if (area.valid()) {
    int cx = area.x + area.w / 2, cy = area.y + area.h / 2;
    for (int i = 0; i < n; ++i) {
      GdkMonitor* m = gdk_display_get_monitor(d, i);
      GdkRectangle g{};
      if (!m) continue;
      gdk_monitor_get_geometry(m, &g);
      if (cx >= g.x && cx < g.x + g.width && cy >= g.y && cy < g.y + g.height) {
        idx = i;
        mon = g;
        return;
      }
    }
  }
  idx = std::clamp(idx, 0, std::max(0, n - 1));
  GdkMonitor* m = gdk_display_get_monitor(d, idx);
  if (m) gdk_monitor_get_geometry(m, &mon);
}

bool LaserCapture::live_supported(std::string& err) const {
  GdkDisplay* d = gdk_display_get_default();
  GdkScreen* screen = gdk_screen_get_default();
  if (!d || !screen) {
    err = "No display available for the live laser overlay";
    return false;
  }
  if (!gdk_screen_is_composited(screen)) {
    err = "The desktop compositor is needed for the live laser overlay";
    return false;
  }
  if (!gdk_screen_get_rgba_visual(screen)) {
    err = "The desktop does not provide a transparent overlay visual";
    return false;
  }
  return true;
}

bool LaserCapture::start_live(const Rect& area, std::string& err) {
  stop_live();
  if (!area.valid()) {
    err = "No display geometry available for the live laser overlay";
    return false;
  }
  if (!live_supported(err)) return false;
  GdkDisplay* d = gdk_display_get_default();
  GdkScreen* screen = gdk_screen_get_default();
  GdkVisual* rgba = gdk_screen_get_rgba_visual(screen);

  int mon_idx = 0;
  GdkRectangle mon{};
  pick_monitor(area, mon, mon_idx);
  live_monitor_ = mon;
  live_area_ = area;
  const bool x11 = GDK_IS_X11_DISPLAY(d);

  if (!live_) {
    live_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(live_), "Wiki-Record live laser");
    gtk_window_set_decorated(GTK_WINDOW(live_), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(live_), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(live_), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(live_), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(live_), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(live_), FALSE);
    gtk_window_set_focus_on_map(GTK_WINDOW(live_), FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(live_), GDK_WINDOW_TYPE_HINT_UTILITY);
    gtk_window_stick(GTK_WINDOW(live_));
    gtk_style_context_add_class(gtk_widget_get_style_context(live_), "laser-overlay-window");
    gtk_widget_set_app_paintable(live_, TRUE);
    gtk_widget_set_visual(live_, rgba);
    gtk_widget_set_can_focus(live_, FALSE);
    g_signal_connect(live_, "draw", G_CALLBACK(live_draw_cb), this);
    g_signal_connect(live_, "realize", G_CALLBACK(live_realize_cb), this);
    g_signal_connect(live_, "delete-event", G_CALLBACK(overlay_delete_cb), nullptr);
    g_signal_connect(live_, "map-event", G_CALLBACK(+[](GtkWidget* widget, GdkEvent*, gpointer) {
      gtk_widget_queue_draw(widget);
      return FALSE;
    }), nullptr);
  }

  if (x11) {
    gtk_window_set_default_size(GTK_WINDOW(live_), mon.width, mon.height);
    gtk_widget_show_all(live_);
    gtk_window_move(GTK_WINDOW(live_), mon.x, mon.y);
    gtk_window_resize(GTK_WINDOW(live_), mon.width, mon.height);
    make_click_through(live_);
  } else {
    gtk_window_fullscreen_on_monitor(GTK_WINDOW(live_), screen, mon_idx);
    gtk_widget_show_all(live_);
    make_click_through(live_);
  }

  live_ok_ = true;
  if (!draw_timer_) draw_timer_ = g_timeout_add(16, draw_tick_cb, this);
  gtk_widget_queue_draw(live_);
  return true;
}

void LaserCapture::stop_live() {
  live_ok_ = false;
  if (draw_timer_) {
    g_source_remove(draw_timer_);
    draw_timer_ = 0;
  }
  if (live_) gtk_widget_hide(live_);
}

void LaserCapture::make_click_through(GtkWidget* widget) {
  if (!widget) return;
  cairo_region_t* empty = cairo_region_create();
  gtk_widget_input_shape_combine_region(widget, empty);
  cairo_region_destroy(empty);
}

void LaserCapture::live_realize_cb(GtkWidget* widget, gpointer data) {
  auto* self = static_cast<LaserCapture*>(data);
  if (!self) return;
#ifdef WR_HAVE_X11
  GdkWindow* gw = gtk_widget_get_window(widget);
  if (gw && GDK_IS_X11_WINDOW(gw)) {
    // Bypass the window manager so the overlay covers the full monitor,
    // including the top panel area, and cannot be repositioned/clamped.
    gdk_window_set_override_redirect(gw, TRUE);
    gdk_window_set_pass_through(gw, TRUE);
    disable_compositor_bypass(gw);
  }
#else
  (void)self;
#endif
  make_click_through(widget);
  gtk_widget_queue_draw(widget);
}

bool LaserCapture::start(const Rect& area, std::string& err) {
  stop();
  if (session_is_wayland()) return start_wayland(area, err);
  return start_x11(err);
}

bool LaserCapture::start_x11(std::string& err) {
#ifdef WR_HAVE_X11
  GdkDisplay* d = gdk_display_get_default();
  if (!d || !GDK_IS_X11_DISPLAY(d)) {
    err = "X11 pointer capture is unavailable on this display";
    return false;
  }
  Display* xd = gdk_x11_display_get_xdisplay(d);
  if (!xd) {
    err = "X11 display connection is unavailable";
    return false;
  }
  Window root = DefaultRootWindow(xd);
  Cursor cursor = XCreateFontCursor(xd, XC_crosshair);

  g_x11_error = false;
  XErrorHandler old = XSetErrorHandler(on_x11_error);
  const unsigned ptr_mask = ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
  // owner_events=True lets our own floating laser toolbar receive clicks while
  // pointer events on every other application are delivered to the root grab
  // window and never reach those apps.
  int prc = XGrabPointer(xd, root, True, ptr_mask, GrabModeAsync, GrabModeAsync,
                         None, cursor, CurrentTime);
  XSync(xd, False);
  bool pointer_ok = (prc == GrabSuccess) && !g_x11_error;
  int krc = GrabSuccess;
  if (pointer_ok) {
    g_x11_error = false;
    krc = XGrabKeyboard(xd, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    XSync(xd, False);
    if (krc != GrabSuccess || g_x11_error) {
      XUngrabPointer(xd, CurrentTime);
      XSync(xd, False);
      pointer_ok = false;
    }
  }
  XSetErrorHandler(old);

  if (!pointer_ok) {
    if (cursor != None) XFreeCursor(xd, cursor);
    err = "Another program is holding the pointer or keyboard; try again";
    return false;
  }

  xdisplay_ = xd;
  xcursor_ = cursor;
  x11_ = true;
  x11_filter_installed_ = true;
  gdk_window_add_filter(gdk_get_default_root_window(), x11_filter, this);
  active_ = true;
  return true;
#else
  (void)err;
  return false;
#endif
}

void LaserCapture::stop_x11() {
#ifdef WR_HAVE_X11
  if (x11_filter_installed_) {
    gdk_window_remove_filter(gdk_get_default_root_window(), x11_filter, this);
    x11_filter_installed_ = false;
  }
  if (xdisplay_) {
    Display* xd = static_cast<Display*>(xdisplay_);
    XUngrabKeyboard(xd, CurrentTime);
    XUngrabPointer(xd, CurrentTime);
    XSync(xd, False);
    if (xcursor_ != 0) XFreeCursor(xd, static_cast<Cursor>(xcursor_));
  }
#endif
  xdisplay_ = nullptr;
  xcursor_ = 0;
  x11_ = false;
}

bool LaserCapture::start_wayland(const Rect& area, std::string& err) {
  GdkDisplay* d = gdk_display_get_default();
  GdkScreen* screen = gdk_screen_get_default();
  if (!d || !screen || !gdk_screen_is_composited(screen)) {
    err = "The desktop compositor does not allow input capture";
    return false;
  }
  GdkVisual* rgba = gdk_screen_get_rgba_visual(screen);
  if (!rgba) {
    err = "The desktop does not provide a transparent overlay visual";
    return false;
  }

  if (!overlay_) {
    overlay_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(overlay_), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(overlay_), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(overlay_), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(overlay_), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(overlay_), TRUE);
    gtk_window_set_focus_on_map(GTK_WINDOW(overlay_), TRUE);
    gtk_window_set_title(GTK_WINDOW(overlay_), "Wiki-Record laser mode");
    gtk_widget_set_app_paintable(overlay_, TRUE);
    gtk_widget_set_visual(overlay_, rgba);
    gtk_widget_set_can_focus(overlay_, TRUE);
    gtk_widget_add_events(overlay_,
                          GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                          GDK_POINTER_MOTION_MASK | GDK_ENTER_NOTIFY_MASK |
                          GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(overlay_, "draw", G_CALLBACK(overlay_draw_cb), this);
    g_signal_connect(overlay_, "key-press-event", G_CALLBACK(overlay_key_cb), this);
    g_signal_connect(overlay_, "delete-event", G_CALLBACK(overlay_delete_cb), this);
    g_signal_connect(overlay_, "motion-notify-event", G_CALLBACK(overlay_motion_cb), this);
    g_signal_connect(overlay_, "button-press-event", G_CALLBACK(overlay_button_cb), this);
    g_signal_connect(overlay_, "button-release-event", G_CALLBACK(overlay_button_cb), this);
    g_signal_connect(overlay_, "enter-notify-event", G_CALLBACK(overlay_enter_cb), this);
    g_signal_connect(overlay_, "leave-notify-event", G_CALLBACK(overlay_leave_cb), this);
    g_signal_connect(overlay_, "configure-event", G_CALLBACK(overlay_configure_cb), this);
  }

  int mon_idx = 0;
  GdkRectangle mon{};
  pick_monitor(area, mon, mon_idx);
  monitor_ = mon;
  area_ = area.valid() ? area : Rect{mon.x, mon.y, mon.width, mon.height};
  wayland_down_ = false;
  gtk_window_fullscreen_on_monitor(GTK_WINDOW(overlay_), screen, mon_idx);
  gtk_widget_show_all(overlay_);
  gtk_window_present(GTK_WINDOW(overlay_));
  update_wayland_input_region();
  if (GdkWindow* gw = gtk_widget_get_window(overlay_)) {
    GdkCursor* cur = gdk_cursor_new_for_display(d, GDK_CROSSHAIR);
    gdk_window_set_cursor(gw, cur);
    g_object_unref(cur);
  }
  active_ = true;
  gtk_widget_queue_draw(overlay_);
  return true;
}

void LaserCapture::update_wayland_input_region() {
  if (!overlay_) return;
  GtkWidget* w = overlay_;
  int W = gtk_widget_get_allocated_width(w);
  int H = gtk_widget_get_allocated_height(w);
  if (W <= 1 && monitor_.width > 0) W = monitor_.width;
  if (H <= 1 && monitor_.height > 0) H = monitor_.height;
  if (W <= 1 || H <= 1) return;
  // The input overlay covers the whole monitor except the floating toolbar
  // rectangle, so toolbar clicks/drags go to the toolbar window above it.
  cairo_rectangle_int_t full{0, 0, W, H};
  cairo_region_t* region = cairo_region_create_rectangle(&full);
  if (block_rect_.valid() && monitor_.width > 0 && monitor_.height > 0) {
    const double sx = double(W) / double(monitor_.width);
    const double sy = double(H) / double(monitor_.height);
    const int x0 = int((block_rect_.x - monitor_.x) * sx);
    const int y0 = int((block_rect_.y - monitor_.y) * sy);
    const int x1 = int((block_rect_.x + block_rect_.w - monitor_.x) * sx);
    const int y1 = int((block_rect_.y + block_rect_.h - monitor_.y) * sy);
    cairo_rectangle_int_t cut{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
    if (cut.width > 0 && cut.height > 0) cairo_region_subtract_rectangle(region, &cut);
  }
  gtk_widget_input_shape_combine_region(w, region);
  cairo_region_destroy(region);
}

void LaserCapture::stop_wayland() {
  wayland_down_ = false;
  if (overlay_) gtk_widget_hide(overlay_);
}

void LaserCapture::stop() {
  if (escape_idle_) {
    g_source_remove(escape_idle_);
    escape_idle_ = 0;
  }
  active_ = false;
  const bool was_x11 = x11_;
  if (was_x11) stop_x11();
  stop_wayland();
  if (x11_) stop_x11();
}

void LaserCapture::set_pointer_block_rect(const Rect& r) {
  block_rect_ = r;
  if (active_ && overlay_) update_wayland_input_region();
}

void LaserCapture::refresh() {
  if (live_) gtk_widget_queue_draw(live_);
  if (overlay_) gtk_widget_queue_draw(overlay_);
}

gboolean LaserCapture::draw_tick_cb(gpointer data) {
  auto* self = static_cast<LaserCapture*>(data);
  if (self && self->live_ok_ && self->live_) gtk_widget_queue_draw(self->live_);
  return G_SOURCE_CONTINUE;
}

void LaserCapture::queue_escape() {
  if (!active_ || escape_idle_) return;
  escape_idle_ = g_idle_add(+[](gpointer data) -> gboolean {
    auto* self = static_cast<LaserCapture*>(data);
    self->escape_idle_ = 0;
    if (self->active_ && self->on_escape) self->on_escape();
    return G_SOURCE_REMOVE;
  }, this);
}

GdkFilterReturn LaserCapture::x11_filter(GdkXEvent* xevent, GdkEvent*, gpointer data) {
  auto* self = static_cast<LaserCapture*>(data);
  if (!self || !self->active_ || !self->x11_) return GDK_FILTER_CONTINUE;
#ifdef WR_HAVE_X11
  auto* ev = static_cast<XEvent*>(xevent);
  if (ev->type == ButtonPress && ev->xbutton.button == 3) {
    self->queue_escape();
    return GDK_FILTER_REMOVE;
  }
  if (ev->type == KeyPress && self->xdisplay_) {
    Display* xd = static_cast<Display*>(self->xdisplay_);
    if (ev->xkey.keycode == XKeysymToKeycode(xd, XK_Escape)) {
      self->queue_escape();
      return GDK_FILTER_REMOVE;
    }
  }
#endif
  return GDK_FILTER_CONTINUE;
}

gboolean LaserCapture::live_draw_cb(GtkWidget* widget, cairo_t* cr, gpointer data) {
  auto* self = static_cast<LaserCapture*>(data);
  cairo_save(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_set_source_rgba(cr, 0, 0, 0, 0);
  cairo_paint(cr);
  cairo_restore(cr);
  if (!self || !self->live_ok_ || !self->on_draw || !self->live_area_.valid() ||
      !(self->live_monitor_.width > 0 && self->live_monitor_.height > 0))
    return TRUE;
  const int W = gtk_widget_get_allocated_width(widget);
  const int H = gtk_widget_get_allocated_height(widget);
  if (W <= 0 || H <= 0 || self->live_monitor_.width <= 0 || self->live_monitor_.height <= 0) return TRUE;
  cairo_save(cr);
  cairo_scale(cr, double(W) / self->live_monitor_.width, double(H) / self->live_monitor_.height);
  cairo_translate(cr, self->live_area_.x - self->live_monitor_.x,
                  self->live_area_.y - self->live_monitor_.y);
  self->on_draw(cr, self->live_area_.w, self->live_area_.h);
  cairo_restore(cr);
  return TRUE;
}

gboolean LaserCapture::overlay_draw_cb(GtkWidget*, cairo_t* cr, gpointer) {
  // The Wayland input overlay is always fully transparent; the floating
  // toolbar is a separate window.
  cairo_save(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_set_source_rgba(cr, 0, 0, 0, 0);
  cairo_paint(cr);
  cairo_restore(cr);
  return TRUE;
}

gboolean LaserCapture::overlay_configure_cb(GtkWidget*, GdkEvent*, gpointer data) {
  auto* self = static_cast<LaserCapture*>(data);
  if (self) self->update_wayland_input_region();
  return FALSE;
}

gboolean LaserCapture::overlay_key_cb(GtkWidget*, GdkEventKey* event, gpointer data) {
  auto* self = static_cast<LaserCapture*>(data);
  if (!self || !self->active_) return FALSE;  // paused-controls: don't eat keys
  if (event && event->keyval == GDK_KEY_Escape) self->queue_escape();
  // Laser mode owns keyboard input; swallow keys so they cannot reach apps.
  return TRUE;
}

gboolean LaserCapture::overlay_delete_cb(GtkWidget*, GdkEvent*, gpointer) {
  return TRUE;
}

void LaserCapture::emit_wayland_pointer(double x, double y, bool down) {
  if (!on_pointer) return;
  double nx = 0.0, ny = 0.0;
  bool have = false;
  const double sx = monitor_.x + x;
  const double sy = monitor_.y + y;
  const bool over_toolbar = block_rect_.valid() && sx >= block_rect_.x &&
                            sx < block_rect_.x + block_rect_.w &&
                            sy >= block_rect_.y &&
                            sy < block_rect_.y + block_rect_.h;
  if (!over_toolbar && area_.w > 0 && area_.h > 0) {
    nx = (sx - area_.x) / double(area_.w);
    ny = (sy - area_.y) / double(area_.h);
    have = nx >= 0.0 && nx <= 1.0 && ny >= 0.0 && ny <= 1.0;
  }
  on_pointer(down && have, have, nx, ny);
}

gboolean LaserCapture::overlay_motion_cb(GtkWidget*, GdkEventMotion* event, gpointer data) {
  auto* self = static_cast<LaserCapture*>(data);
  if (self && self->active_ && event)
    self->emit_wayland_pointer(event->x, event->y, self->wayland_down_);
  return TRUE;
}

gboolean LaserCapture::overlay_button_cb(GtkWidget*, GdkEventButton* event, gpointer data) {
  auto* self = static_cast<LaserCapture*>(data);
  if (!self || !event) return TRUE;
  if (!self->active_) return TRUE;
  if (event->button == 3) {
    // Right-click is a safety exit if the compositor did not give the overlay
    // keyboard focus for Escape.
    if (event->type == GDK_BUTTON_PRESS) self->queue_escape();
    return TRUE;
  }
  if (event->button != 1) return TRUE;
  if (event->type == GDK_BUTTON_PRESS) {
    self->wayland_down_ = true;
    self->emit_wayland_pointer(event->x, event->y, true);
  } else if (event->type == GDK_BUTTON_RELEASE) {
    self->wayland_down_ = false;
    self->emit_wayland_pointer(event->x, event->y, false);
  }
  return TRUE;
}

gboolean LaserCapture::overlay_enter_cb(GtkWidget*, GdkEventCrossing* event, gpointer data) {
  auto* self = static_cast<LaserCapture*>(data);
  if (self && self->active_ && event)
    self->emit_wayland_pointer(event->x, event->y, self->wayland_down_);
  return TRUE;
}

gboolean LaserCapture::overlay_leave_cb(GtkWidget*, GdkEventCrossing*, gpointer data) {
  auto* self = static_cast<LaserCapture*>(data);
  if (!self) return TRUE;
  if (!self->active_) return TRUE;
  self->wayland_down_ = false;
  if (self->on_pointer) self->on_pointer(false, false, 0.0, 0.0);
  return TRUE;
}

}  // namespace wr
