#include "laser_toolbar.h"
#include "portal.h"
#include <algorithm>
#include <cmath>
#ifdef WR_HAVE_X11
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#endif

namespace wr {

#ifdef WR_HAVE_X11
namespace {
// Keep the compositor rendering the transparent ARGB window instead of
// unredirecting it, which would turn its transparent pixels opaque black.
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

LaserToolbar::~LaserToolbar() {
  remove_root_filter();
  if (update_idle_) {
    g_source_remove(update_idle_);
    update_idle_ = 0;
  }
  if (win_) {
    gtk_widget_destroy(win_);
    win_ = nullptr;
  }
}

void LaserToolbar::build() {
  if (win_) return;
  GdkDisplay* display = gdk_display_get_default();
  x11_ = display && GDK_IS_X11_DISPLAY(display);

  win_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  GtkWindow* w = GTK_WINDOW(win_);
  gtk_window_set_title(w, "Wiki-Record laser controls");
  gtk_window_set_decorated(w, FALSE);
  gtk_window_set_resizable(w, TRUE);
  gtk_window_set_keep_above(w, TRUE);
  gtk_window_set_skip_taskbar_hint(w, TRUE);
  gtk_window_set_skip_pager_hint(w, TRUE);
  gtk_window_set_accept_focus(w, FALSE);
  gtk_window_set_focus_on_map(w, FALSE);
  gtk_window_set_type_hint(w, GDK_WINDOW_TYPE_HINT_UTILITY);
  gtk_window_stick(w);

  GdkScreen* screen = gtk_widget_get_screen(win_);
  GdkVisual* rgba = screen ? gdk_screen_get_rgba_visual(screen) : nullptr;
  if (rgba) gtk_widget_set_visual(win_, rgba);
  gtk_widget_set_app_paintable(win_, TRUE);
  gtk_style_context_add_class(gtk_widget_get_style_context(win_), "laser-toolbar-window");

  fixed_ = gtk_fixed_new();
  gtk_widget_set_app_paintable(fixed_, TRUE);
  gtk_container_add(GTK_CONTAINER(win_), fixed_);

  box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_style_context_add_class(gtk_widget_get_style_context(box_), "wr");
  gtk_style_context_add_class(gtk_widget_get_style_context(box_), "laser-toolbar");
  gtk_container_set_border_width(GTK_CONTAINER(box_), 6);

  grip_ = gtk_label_new("⋮⋮");
  gtk_style_context_add_class(gtk_widget_get_style_context(grip_), "laser-grip");
  gtk_widget_set_can_focus(grip_, FALSE);
  gtk_widget_set_tooltip_text(grip_, "Drag to move the laser bar anywhere on screen");

  toggle_btn_ = gtk_button_new_with_label("Pause laser");
  erase_btn_ = gtk_button_new_with_label("Erase all");
  gtk_widget_set_can_focus(toggle_btn_, FALSE);
  gtk_widget_set_can_focus(erase_btn_, FALSE);
  gtk_widget_set_tooltip_text(toggle_btn_,
      "Pause laser drawing and return the mouse to apps; click again to resume");
  gtk_widget_set_tooltip_text(erase_btn_,
      "Erase every laser trail from the screen and from this recording");
  g_signal_connect(toggle_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
    auto* self = static_cast<LaserToolbar*>(d);
    if (self->on_toggle_laser) self->on_toggle_laser();
  }), this);
  g_signal_connect(erase_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
    auto* self = static_cast<LaserToolbar*>(d);
    if (self->on_erase_all) self->on_erase_all();
  }), this);
  gtk_box_pack_start(GTK_BOX(box_), grip_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box_), toggle_btn_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box_), erase_btn_, FALSE, FALSE, 0);
  gtk_fixed_put(GTK_FIXED(fixed_), box_, 0, 0);

  g_signal_connect(win_, "draw", G_CALLBACK(on_draw), this);
  g_signal_connect(win_, "realize", G_CALLBACK(on_realize), this);
  g_signal_connect(win_, "configure-event", G_CALLBACK(on_configure), this);
  g_signal_connect(win_, "size-allocate", G_CALLBACK(on_size_allocate), this);
  g_signal_connect(win_, "map-event", G_CALLBACK(on_map), this);
  g_signal_connect(win_, "key-press-event", G_CALLBACK(on_key_press), this);
  g_signal_connect(win_, "delete-event", G_CALLBACK(on_delete), this);
  g_signal_connect(win_, "button-press-event", G_CALLBACK(on_button_press), this);
  g_signal_connect(win_, "motion-notify-event", G_CALLBACK(on_motion), this);
  g_signal_connect(win_, "button-release-event", G_CALLBACK(on_button_release), this);
  gtk_widget_add_events(win_,
                        GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                        GDK_POINTER_MOTION_MASK | GDK_BUTTON1_MOTION_MASK);
  set_laser_on(laser_on_);
}

void LaserToolbar::set_laser_on(bool on) {
  laser_on_ = on;
  if (!toggle_btn_) return;
  gtk_button_set_label(GTK_BUTTON(toggle_btn_), on ? "Pause laser" : "Resume laser");
  GtkStyleContext* sc = gtk_widget_get_style_context(toggle_btn_);
  if (on) gtk_style_context_remove_class(sc, "laser-paused");
  else gtk_style_context_add_class(sc, "laser-paused");
  gtk_widget_queue_draw(toggle_btn_);
  // "Resume laser" is wider than "Pause laser"; recenter the bar (if the user
  // has not moved it) and update its input region once the label changes.
  queue_update();
}

void LaserToolbar::show(const Rect& area, bool laser_on) {
  build();
  set_laser_on(laser_on);
  visible_ = true;
  dragging_ = false;
  moved_ = false;
  geometry_ = Rect{};
  local_ = Rect{};
  applied_ = Rect{};

  // Pick the monitor containing the recorded area and keep the toolbar at the
  // top centre of that monitor until the user drags it.
  GdkDisplay* d = gdk_display_get_default();
  GdkScreen* screen = gdk_screen_get_default();
  GdkRectangle mon{};
  int mon_idx = 0;
  if (d) {
    int n = gdk_display_get_n_monitors(d);
    if (n > 0 && area.valid()) {
      int cx = area.x + area.w / 2, cy = area.y + area.h / 2;
      bool found = false;
      for (int i = 0; i < n; ++i) {
        GdkMonitor* m = gdk_display_get_monitor(d, i);
        GdkRectangle g{};
        if (!m) continue;
        gdk_monitor_get_geometry(m, &g);
        if (cx >= g.x && cx < g.x + g.width && cy >= g.y && cy < g.y + g.height) {
          mon = g;
          mon_idx = i;
          found = true;
          break;
        }
      }
      if (!found) {
        GdkMonitor* m = gdk_display_get_monitor(d, 0);
        if (m) gdk_monitor_get_geometry(m, &mon);
      }
    } else if (n > 0) {
      GdkMonitor* m = gdk_display_get_monitor(d, 0);
      if (m) gdk_monitor_get_geometry(m, &mon);
    }
  }
  if (mon.width <= 0 || mon.height <= 0) {
    if (area.valid()) mon = GdkRectangle{area.x, area.y, area.w, area.h};
    else mon = GdkRectangle{0, 0, 1, 1};
  }
  monitor_ = mon;

  GtkRequisition min{}, nat{};
  gtk_widget_get_preferred_size(box_, &min, &nat);
  const int bw = std::max(1, nat.width);
  const int bh = std::max(1, nat.height);
  int lx = std::max(0, (mon.width - bw) / 2);
  int ly = 12;
  if (mon.height > 0) ly = std::max(0, std::min(ly, mon.height - bh));
  local_ = Rect{lx, ly, bw, bh};

  if (x11_) {
    // X11: a small override-redirect window holding only the bar. It sits at
    // the top centre of the monitor (or wherever the user drags it) and never
    // covers the rest of the screen. The pointer grab delivers clicks outside
    // this window to the root window, so apps stay protected while laser mode
    // is active.
    gtk_fixed_move(GTK_FIXED(fixed_), box_, 0, 0);
    gtk_window_set_default_size(GTK_WINDOW(win_), bw, bh);
    gtk_widget_show_all(win_);
    if (GdkWindow* gw = gtk_widget_get_window(win_)) gdk_window_raise(gw);
  } else if (screen) {
    // Wayland: compositors do not let clients position small top-level
    // windows, so use a transparent full-monitor overlay and place the bar
    // inside it. Its input region is restricted to the bar rectangle.
    gtk_fixed_move(GTK_FIXED(fixed_), box_, lx, ly);
    gtk_window_fullscreen_on_monitor(GTK_WINDOW(win_), screen, mon_idx);
    gtk_widget_show_all(win_);
  } else {
    gtk_fixed_move(GTK_FIXED(fixed_), box_, 0, 0);
    gtk_widget_show_all(win_);
  }

  gtk_widget_set_visible(box_, TRUE);
  gtk_widget_queue_draw(win_);
  update_geometry();
  update_input_region();
  queue_update();
}

void LaserToolbar::hide() {
  if (update_idle_) {
    g_source_remove(update_idle_);
    update_idle_ = 0;
  }
  if (!win_) return;
  remove_root_filter();
  dragging_ = false;
  visible_ = false;
  gtk_widget_hide(win_);
  local_ = Rect{};
  geometry_ = Rect{};
  applied_ = Rect{};
  if (on_geometry_changed) on_geometry_changed(geometry_);
}

gboolean LaserToolbar::on_draw(GtkWidget*, cairo_t* cr, gpointer) {
  // Keep everything outside the floating bar fully transparent on the ARGB
  // window. The GtkFixed/GtkBox children draw the actual controls.
  cairo_save(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_set_source_rgba(cr, 0, 0, 0, 0);
  cairo_paint(cr);
  cairo_restore(cr);
  return FALSE;
}

void LaserToolbar::on_realize(GtkWidget* widget, gpointer data) {
  auto* self = static_cast<LaserToolbar*>(data);
  if (!self) return;
#ifdef WR_HAVE_X11
  GdkWindow* gw = gtk_widget_get_window(widget);
  if (self->x11_ && gw && GDK_IS_X11_WINDOW(gw)) {
    gdk_window_set_override_redirect(gw, TRUE);
    disable_compositor_bypass(gw);
    GdkCursor* cur = gdk_cursor_new_for_display(gdk_window_get_display(gw), GDK_FLEUR);
    if (cur) {
      gdk_window_set_cursor(gw, cur);
      g_object_unref(cur);
    }
  }
#else
  (void)widget;
#endif
  gtk_widget_queue_draw(widget);
  self->update_input_region();
}

void LaserToolbar::update_input_region() {
  if (!win_ || !gtk_widget_get_realized(win_)) return;
  if (x11_) {
    // X11 toolbar window is already just the size of the bar, so its default
    // input shape is exactly what we want. Do not restrict it further.
    return;
  }
  if (local_.w <= 0 || local_.h <= 0) {
    cairo_region_t* empty = cairo_region_create();
    gtk_widget_input_shape_combine_region(win_, empty);
    cairo_region_destroy(empty);
    return;
  }
  int W = gtk_widget_get_allocated_width(win_);
  int H = gtk_widget_get_allocated_height(win_);
  const double sx = (W > 1 && monitor_.width > 0) ? double(W) / monitor_.width : 1.0;
  const double sy = (H > 1 && monitor_.height > 0) ? double(H) / monitor_.height : 1.0;
  const int x0 = int(std::floor(local_.x * sx));
  const int y0 = int(std::floor(local_.y * sy));
  const int x1 = int(std::ceil((local_.x + local_.w) * sx));
  const int y1 = int(std::ceil((local_.y + local_.h) * sy));
  cairo_rectangle_int_t r{x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)};
  cairo_region_t* region = cairo_region_create_rectangle(&r);
  gtk_widget_input_shape_combine_region(win_, region);
  cairo_region_destroy(region);
}

bool LaserToolbar::point_in_button(GtkWidget* button, double x, double y) const {
  if (!button || !win_ || !gtk_widget_get_realized(button)) return false;
  int bx = 0, by = 0;
  if (!gtk_widget_translate_coordinates(button, win_, 0, 0, &bx, &by)) return false;
  const int bw = gtk_widget_get_allocated_width(button);
  const int bh = gtk_widget_get_allocated_height(button);
  return x >= bx && x < bx + bw && y >= by && y < by + bh;
}

void LaserToolbar::update_geometry() {
  if (!visible_ || !win_ || updating_) return;
  updating_ = true;
  int W = gtk_widget_get_allocated_width(win_);
  int H = gtk_widget_get_allocated_height(win_);
  const int mon_w = x11_ ? monitor_.width : (W > 1 ? W : monitor_.width);
  const int mon_h = x11_ ? monitor_.height : (H > 1 ? H : monitor_.height);
  if (mon_w <= 1 || mon_h <= 1) {
    updating_ = false;
    return;
  }

  GtkRequisition min{}, nat{};
  gtk_widget_get_preferred_size(box_, &min, &nat);
  const int bw = std::max(1, nat.width);
  const int bh = std::max(1, nat.height);

  int lx = moved_ ? local_.x : (mon_w - bw) / 2;
  int ly = moved_ ? local_.y : 12;
  lx = std::clamp(lx, 0, std::max(0, mon_w - bw));
  ly = std::clamp(ly, 0, std::max(0, mon_h - bh));
  Rect nl{lx, ly, bw, bh};
  if (nl.x != local_.x || nl.y != local_.y ||
      nl.w != local_.w || nl.h != local_.h) {
    const bool moved = nl.x != local_.x || nl.y != local_.y;
    local_ = nl;
    if (x11_) {
      gtk_fixed_move(GTK_FIXED(fixed_), box_, 0, 0);
    } else {
      gtk_fixed_move(GTK_FIXED(fixed_), box_, lx, ly);
      if (moved) gtk_widget_queue_draw(win_);
    }
  }

  Rect ng;
  if (x11_) {
    ng = Rect{monitor_.x + local_.x, monitor_.y + local_.y,
              std::max(1, local_.w), std::max(1, local_.h)};
#ifdef WR_HAVE_X11
    GdkWindow* gw = gtk_widget_get_window(win_);
    if (gw && GDK_IS_X11_WINDOW(gw) && gtk_widget_get_mapped(win_)) {
      if (applied_.x != ng.x || applied_.y != ng.y ||
          applied_.w != ng.w || applied_.h != ng.h) {
        Display* xd = gdk_x11_display_get_xdisplay(gdk_window_get_display(gw));
        Window xw = gdk_x11_window_get_xid(gw);
        XMoveResizeWindow(xd, xw, ng.x, ng.y, ng.w, ng.h);
        XFlush(xd);
        applied_ = ng;
      }
    }
#endif
  } else {
    // GDK/Wayland monitor geometry is in logical desktop coordinates; the
    // overlay window uses the same logical size, but scale defensively in case
    // the compositor reports a different fullscreen size.
    const double sx = monitor_.width > 0 ? double(monitor_.width) / double(mon_w) : 1.0;
    const double sy = monitor_.height > 0 ? double(monitor_.height) / double(mon_h) : 1.0;
    ng = Rect{monitor_.x + int(std::lround(local_.x * sx)),
              monitor_.y + int(std::lround(local_.y * sy)),
              std::max(1, int(std::lround(local_.w * sx))),
              std::max(1, int(std::lround(local_.h * sy)))};
  }
  if (ng.x != geometry_.x || ng.y != geometry_.y ||
      ng.w != geometry_.w || ng.h != geometry_.h) {
    geometry_ = ng;
    if (on_geometry_changed) on_geometry_changed(geometry_);
  }
  update_input_region();
  updating_ = false;
}

void LaserToolbar::queue_update() {
  if (update_idle_ || !visible_) return;
  update_idle_ = g_idle_add(idle_update_cb, this);
}

gboolean LaserToolbar::idle_update_cb(gpointer data) {
  auto* self = static_cast<LaserToolbar*>(data);
  if (!self) return G_SOURCE_REMOVE;
  self->update_idle_ = 0;
  self->update_geometry();
  return G_SOURCE_REMOVE;
}

gboolean LaserToolbar::on_configure(GtkWidget*, GdkEvent*, gpointer data) {
  auto* self = static_cast<LaserToolbar*>(data);
  self->update_geometry();
  gtk_widget_queue_draw(self->win_);
  return FALSE;
}

gboolean LaserToolbar::on_size_allocate(GtkWidget*, GdkRectangle*, gpointer data) {
  static_cast<LaserToolbar*>(data)->update_geometry();
  return FALSE;
}

gboolean LaserToolbar::on_map(GtkWidget* widget, GdkEvent*, gpointer data) {
  auto* self = static_cast<LaserToolbar*>(data);
  if (!self) return FALSE;
  self->applied_ = Rect{};
  gtk_widget_queue_draw(widget);
  self->update_geometry();
  self->update_input_region();
  if (self->x11_) {
    if (GdkWindow* gw = gtk_widget_get_window(widget)) gdk_window_raise(gw);
  }
  return FALSE;
}

gboolean LaserToolbar::on_key_press(GtkWidget*, GdkEventKey* event, gpointer data) {
  auto* self = static_cast<LaserToolbar*>(data);
  if (event && event->keyval == GDK_KEY_Escape) {
    if (self->on_escape) self->on_escape();
    return TRUE;
  }
  return FALSE;
}

gboolean LaserToolbar::on_button_press(GtkWidget*, GdkEventButton* event, gpointer data) {
  auto* self = static_cast<LaserToolbar*>(data);
  if (!self || !event || event->type != GDK_BUTTON_PRESS || event->button != 1)
    return FALSE;
  // Let the real buttons handle their own clicks; dragging starts on the bar
  // background or the grip handle.
  if (self->point_in_button(self->toggle_btn_, event->x, event->y) ||
      self->point_in_button(self->erase_btn_, event->x, event->y))
    return FALSE;
  if (!self->visible_) return FALSE;
  self->dragging_ = true;
  self->drag_press_x_ = self->x11_ ? event->x_root : event->x;
  self->drag_press_y_ = self->x11_ ? event->y_root : event->y;
  self->drag_start_ = self->local_;
  if (self->x11_) self->install_root_filter();
  // While dragging, treat the whole recorded area as the toolbar so a fast
  // drag never leaves a laser stroke behind the bar.
  if (self->on_geometry_changed) self->on_geometry_changed(self->geometry_);
  return TRUE;
}

void LaserToolbar::move_drag(double cur_x, double cur_y) {
  if (!dragging_) return;
  const int bw = std::max(1, local_.w);
  const int bh = std::max(1, local_.h);
  int nx = int(std::lround(drag_start_.x + (cur_x - drag_press_x_)));
  int ny = int(std::lround(drag_start_.y + (cur_y - drag_press_y_)));
  nx = std::clamp(nx, 0, std::max(0, monitor_.width - bw));
  ny = std::clamp(ny, 0, std::max(0, monitor_.height - bh));
  if (nx != local_.x || ny != local_.y) {
    moved_ = true;
    local_.x = nx;
    local_.y = ny;
    update_geometry();
    gtk_widget_queue_draw(win_);
  }
}

void LaserToolbar::finish_drag() {
  if (!dragging_) return;
  remove_root_filter();
  dragging_ = false;
  update_geometry();
  if (on_geometry_changed) on_geometry_changed(geometry_);
}

void LaserToolbar::install_root_filter() {
  if (root_filter_installed_) return;
  if (GdkWindow* root = gdk_get_default_root_window()) {
    gdk_window_add_filter(root, x11_root_filter, this);
    root_filter_installed_ = true;
  }
}

void LaserToolbar::remove_root_filter() {
  if (!root_filter_installed_) return;
  if (GdkWindow* root = gdk_get_default_root_window())
    gdk_window_remove_filter(root, x11_root_filter, this);
  root_filter_installed_ = false;
}

GdkFilterReturn LaserToolbar::x11_root_filter(GdkXEvent* xevent, GdkEvent*, gpointer data) {
  auto* self = static_cast<LaserToolbar*>(data);
  if (!self || !self->dragging_) return GDK_FILTER_CONTINUE;
#ifdef WR_HAVE_X11
  auto* ev = static_cast<XEvent*>(xevent);
  if (ev->type == MotionNotify) {
    self->move_drag(ev->xmotion.x_root, ev->xmotion.y_root);
    return GDK_FILTER_CONTINUE;
  }
  if (ev->type == ButtonRelease && ev->xbutton.button == 1) {
    self->finish_drag();
    return GDK_FILTER_REMOVE;
  }
#endif
  return GDK_FILTER_CONTINUE;
}

gboolean LaserToolbar::on_motion(GtkWidget*, GdkEventMotion* event, gpointer data) {
  auto* self = static_cast<LaserToolbar*>(data);
  if (!self || !event || !self->dragging_) return FALSE;
  self->move_drag(self->x11_ ? event->x_root : event->x,
                  self->x11_ ? event->y_root : event->y);
  return TRUE;
}

gboolean LaserToolbar::on_button_release(GtkWidget*, GdkEventButton* event, gpointer data) {
  auto* self = static_cast<LaserToolbar*>(data);
  if (!self || !event || event->button != 1 || !self->dragging_) return FALSE;
  self->finish_drag();
  return TRUE;
}

gboolean LaserToolbar::on_delete(GtkWidget*, GdkEvent*, gpointer) {
  return TRUE;
}

}  // namespace wr
