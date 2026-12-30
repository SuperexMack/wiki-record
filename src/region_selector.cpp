#include "region_selector.h"
#include "portal.h"
#include <gdk/gdkkeysyms.h>
#include <glib/gstdio.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

#if defined(WR_HAVE_X11) && defined(WR_HAVE_CAIRO_XLIB)
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <cairo/cairo-xlib.h>
#include <glib-unix.h>
#endif

namespace wr {
namespace {

enum Hit { NoHit, Move, NW, N, NE, E, SE, S, SW, WW, Draw };

constexpr double kHandle = 9;
constexpr double kMinSel = 8;

void normalize_coords(double x0, double y0, double x1, double y1,
                      double& l, double& t, double& r, double& b) {
  l = std::min(x0, x1); r = std::max(x0, x1);
  t = std::min(y0, y1); b = std::max(y0, y1);
}

Hit hit_test_coords(bool has, double x0, double y0, double x1, double y1, double x, double y) {
  if (!has) return Draw;
  double l, t, r, b;
  normalize_coords(x0, y0, x1, y1, l, t, r, b);
  double cx = (l + r) / 2, cy = (t + b) / 2;
  auto near = [&](double px, double py) { return std::fabs(x - px) <= kHandle && std::fabs(y - py) <= kHandle; };
  if (near(l, t)) return NW;
  if (near(r, t)) return NE;
  if (near(r, b)) return SE;
  if (near(l, b)) return SW;
  if (near(cx, t)) return N;
  if (near(cx, b)) return S;
  if (near(l, cy)) return WW;
  if (near(r, cy)) return E;
  if (x > l && x < r && y > t && y < b) return Move;
  return Draw;
}

void draw_selection(cairo_t* cr, double W, double H, bool has,
                    double x0, double y0, double x1, double y1, bool hit_fill) {
  cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
  double l, t, r, b;
  normalize_coords(x0, y0, x1, y1, l, t, r, b);
  cairo_set_source_rgba(cr, 0, 0, 0, 0.5);
  cairo_rectangle(cr, 0, 0, W, H);
  if (has) cairo_rectangle(cr, l, t, r - l, b - t);
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_fill(cr);
  if (!has) return;

  if (hit_fill) {
    // Near-invisible fill keeps the area clickable on compositors that pass clicks through alpha 0.
    cairo_set_source_rgba(cr, 0, 0, 0, 0.01);
    cairo_rectangle(cr, l, t, r - l, b - t);
    cairo_fill(cr);
  }
  cairo_set_source_rgb(cr, 0.37, 0.42, 0.82);
  cairo_set_line_width(cr, 2);
  cairo_rectangle(cr, l, t, r - l, b - t);
  cairo_stroke(cr);
  double cx = (l + r) / 2, cy = (t + b) / 2;
  double pts[8][2] = {{l, t}, {cx, t}, {r, t}, {r, cy}, {r, b}, {cx, b}, {l, b}, {l, cy}};
  for (auto& p : pts) {
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, p[0] - 4, p[1] - 4, 8, 8);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0.37, 0.42, 0.82);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
  }
  gchar* txt = g_strdup_printf("%d × %d", int(std::lround(r - l)), int(std::lround(b - t)));
  cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, 12);
  cairo_text_extents_t ext;
  cairo_text_extents(cr, txt, &ext);
  double ty = t > 28 ? t - 8 : t + ext.height + 10;
  cairo_set_source_rgba(cr, 0.06, 0.06, 0.07, 0.9);
  cairo_rectangle(cr, l, ty - ext.height - 6, ext.width + 12, ext.height + 12);
  cairo_fill(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_move_to(cr, l + 6, ty);
  cairo_show_text(cr, txt);
  g_free(txt);
}

void apply_drag(Hit drag, double dx, double dy, double x, double y, double W, double H,
                double ox0, double oy0, double ox1, double oy1,
                double& x0, double& y0, double& x1, double& y1) {
  switch (drag) {
    case Move: {
      double w0 = ox1 - ox0, h0 = oy1 - oy0;
      double nx = std::clamp(ox0 + dx, 0.0, W - w0), ny = std::clamp(oy0 + dy, 0.0, H - h0);
      x0 = nx; y0 = ny; x1 = nx + w0; y1 = ny + h0;
      break;
    }
    case NW: x0 = x; y0 = y; break;
    case N: y0 = y; break;
    case NE: x1 = x; y0 = y; break;
    case E: x1 = x; break;
    case SE: x1 = x; y1 = y; break;
    case S: y1 = y; break;
    case SW: x0 = x; y1 = y; break;
    case WW: x0 = x; break;
    default: break;
  }
}

#if defined(WR_HAVE_X11) && defined(WR_HAVE_CAIRO_XLIB)

struct BoxD {
  double x = 0, y = 0, w = 0, h = 0;
  bool contains(double px, double py) const {
    return px >= x && px <= x + w && py >= y && py <= y + h;
  }
};

enum Btn { BtnNone, BtnCancel, BtnOk };

struct XSel {
  Display* dpy = nullptr;
  Window win = 0;
  Colormap cmap = 0;
  cairo_surface_t* win_surf = nullptr;
  cairo_surface_t* buf_surf = nullptr;
  cairo_t* cr = nullptr;
  guint fd_watch = 0;
  bool pgrabbed = false;
  bool kgrabbed = false;
  bool finished = false;

  Cursor cursors[12]{};  // indexed by Hit (0..10), plus 11 = arrow for toolbar
  int last_cur = -1;

  GdkRectangle mon{};
  double sx = 1.0, sy = 1.0;

  std::string title;
  std::string confirm_label;
  BoxD bar{}, cancel_btn{}, ok_btn{};
  double title_x = 0, dims_x = 0, text_baseline = 0;

  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // logical monitor coordinates
  bool has = false;
  Hit drag = NoHit;
  Btn hover = BtnNone, pressed = BtnNone;
  double gx = 0, gy = 0;
  double ox0 = 0, oy0 = 0, ox1 = 0, oy1 = 0;
  RegionSelector::Done done;
};

void rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) {
  r = std::min(r, std::min(w, h) / 2.0);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

bool x_can_confirm(const XSel* s) {
  double l, t, r, b;
  normalize_coords(s->x0, s->y0, s->x1, s->y1, l, t, r, b);
  return s->has && (r - l) >= kMinSel && (b - t) >= kMinSel;
}

void x_layout_toolbar(XSel* s) {
  cairo_t* cr = s->cr;
  cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_font_size(cr, 13);
  cairo_text_extents_t te, de, ce;
  cairo_text_extents(cr, s->title.c_str(), &te);
  cairo_text_extents(cr, "Drag to select an area", &de);
  cairo_text_extents(cr, "Cancel", &ce);
  cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, 13);
  cairo_text_extents_t oe;
  cairo_text_extents(cr, s->confirm_label.c_str(), &oe);

  const double pad_x = 10, pad_y = 8, gap = 12, btn_px = 14, btn_h = 34;
  const double title_w = te.x_advance + 4;
  const double dims_w = std::max(150.0, de.x_advance + 4);
  const double cancel_w = std::max(72.0, ce.x_advance + 2 * btn_px);
  const double ok_w = std::max(96.0, oe.x_advance + 2 * btn_px);
  const double bar_w = pad_x + 6 + title_w + gap + dims_w + gap + cancel_w + gap + ok_w + pad_x;
  const double bar_h = btn_h + 2 * pad_y;
  const double bx = std::max(0.0, (s->mon.width - bar_w) / 2.0);
  const double by = 24.0;

  s->bar = {bx, by, bar_w, bar_h};
  s->title_x = bx + pad_x + 6;
  s->dims_x = s->title_x + title_w + gap;
  s->cancel_btn = {s->dims_x + dims_w + gap, by + pad_y, cancel_w, btn_h};
  s->ok_btn = {s->cancel_btn.x + cancel_w + gap, by + pad_y, ok_w, btn_h};
  s->text_baseline = by + bar_h / 2.0 + 4.5;
}

void x_draw_button(cairo_t* cr, const BoxD& b, const char* label,
                   bool primary, bool hovered, bool enabled) {
  rounded_rect(cr, b.x, b.y, b.w, b.h, 8);
  if (primary) {
    if (!enabled) cairo_set_source_rgb(cr, 0x2a / 255.0, 0x2d / 255.0, 0x4a / 255.0);
    else if (hovered) cairo_set_source_rgb(cr, 0x6e / 255.0, 0x7a / 255.0, 0xe0 / 255.0);
    else cairo_set_source_rgb(cr, 0x5e / 255.0, 0x6a / 255.0, 0xd2 / 255.0);
  } else {
    if (hovered) cairo_set_source_rgb(cr, 0x25 / 255.0, 0x26 / 255.0, 0x2b / 255.0);
    else cairo_set_source_rgb(cr, 0x1d / 255.0, 0x1e / 255.0, 0x22 / 255.0);
  }
  cairo_fill_preserve(cr);
  if (primary) {
    if (!enabled) cairo_set_source_rgb(cr, 0x2a / 255.0, 0x2d / 255.0, 0x4a / 255.0);
    else cairo_set_source_rgb(cr, 0x5e / 255.0, 0x6a / 255.0, 0xd2 / 255.0);
  } else {
    cairo_set_source_rgb(cr, 0x2a / 255.0, 0x2c / 255.0, 0x32 / 255.0);
  }
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);

  cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL,
                         primary ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_font_size(cr, 13);
  cairo_text_extents_t ext;
  cairo_text_extents(cr, label, &ext);
  if (primary) {
    if (!enabled) cairo_set_source_rgb(cr, 0x6b / 255.0, 0x6f / 255.0, 0x99 / 255.0);
    else cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
  } else {
    cairo_set_source_rgb(cr, 0xe6 / 255.0, 0xe6 / 255.0, 0xe8 / 255.0);
  }
  cairo_move_to(cr, b.x + (b.w - ext.width) / 2.0 - ext.x_bearing,
                b.y + (b.h - ext.height) / 2.0 - ext.y_bearing);
  cairo_show_text(cr, label);
}

void x_draw(XSel* s) {
  cairo_t* cr = s->cr;
  cairo_save(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_set_source_rgba(cr, 0, 0, 0, 0);
  cairo_paint(cr);

  cairo_scale(cr, s->sx, s->sy);
  draw_selection(cr, s->mon.width, s->mon.height, s->has, s->x0, s->y0, s->x1, s->y1, false);

  // Floating toolbar matching the GTK selector styling.
  rounded_rect(cr, s->bar.x, s->bar.y, s->bar.w, s->bar.h, 10);
  cairo_set_source_rgb(cr, 0x15 / 255.0, 0x16 / 255.0, 0x1a / 255.0);
  cairo_fill_preserve(cr);
  cairo_set_source_rgb(cr, 0x2a / 255.0, 0x2c / 255.0, 0x32 / 255.0);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);

  cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_font_size(cr, 13);
  cairo_set_source_rgb(cr, 0x8b / 255.0, 0x8d / 255.0, 0x94 / 255.0);
  cairo_move_to(cr, s->title_x, s->text_baseline);
  cairo_show_text(cr, s->title.c_str());

  double l, t, r, b;
  normalize_coords(s->x0, s->y0, s->x1, s->y1, l, t, r, b);
  gchar* txt = s->has ? g_strdup_printf("%d × %d", int(std::lround(r - l)), int(std::lround(b - t)))
                      : g_strdup("Drag to select an area");
  cairo_set_source_rgb(cr, 0xe6 / 255.0, 0xe6 / 255.0, 0xe8 / 255.0);
  cairo_move_to(cr, s->dims_x, s->text_baseline);
  cairo_show_text(cr, txt);
  g_free(txt);

  bool ok_enabled = x_can_confirm(s);
  x_draw_button(cr, s->cancel_btn, "Cancel", false, s->hover == BtnCancel, true);
  x_draw_button(cr, s->ok_btn, s->confirm_label.c_str(), true, ok_enabled && s->hover == BtnOk, ok_enabled);
  cairo_restore(cr);

  // Blit offscreen ARGB pixmap to the window in one pass so dragging does not flicker.
  cairo_t* wcr = cairo_create(s->win_surf);
  cairo_set_operator(wcr, CAIRO_OPERATOR_SOURCE);
  cairo_set_source_surface(wcr, s->buf_surf, 0, 0);
  cairo_paint(wcr);
  cairo_destroy(wcr);
  cairo_surface_flush(s->win_surf);
}

void x_set_cursor(XSel* s, int idx) {
  if (idx == s->last_cur || idx < 0 || idx > 11) return;
  if (s->cursors[idx]) {
    XDefineCursor(s->dpy, s->win, s->cursors[idx]);
    s->last_cur = idx;
  }
}

void x_try_grabs(XSel* s) {
  if (!s->pgrabbed) {
    int st = XGrabPointer(s->dpy, s->win, True,
                          ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                          GrabModeAsync, GrabModeAsync, s->win, 0, CurrentTime);
    s->pgrabbed = (st == GrabSuccess);
  }
  if (!s->kgrabbed) {
    int st = XGrabKeyboard(s->dpy, s->win, True, GrabModeAsync, GrabModeAsync, CurrentTime);
    s->kgrabbed = (st == GrabSuccess);
  }
}

void x_finish(XSel* s, bool ok, bool remove_watch = true,
              bool win_alive = true, bool dpy_alive = true) {
  if (s->finished) return;
  s->finished = true;
  double l, t, r, b;
  normalize_coords(s->x0, s->y0, s->x1, s->y1, l, t, r, b);
  Rect out{s->mon.x + int(std::lround(l)), s->mon.y + int(std::lround(t)),
           int(std::lround(r - l)), int(std::lround(b - t))};
  auto done = std::move(s->done);

  if (remove_watch && s->fd_watch) {
    g_source_remove(s->fd_watch);
    s->fd_watch = 0;
  }
  // Skip Xlib calls if the X connection dropped, and skip window grabs/destroy if
  // the window is already gone, so Xlib's default error handler cannot abort the app.
  if (dpy_alive && s->dpy) {
    if (win_alive) {
      if (s->kgrabbed) XUngrabKeyboard(s->dpy, CurrentTime);
      if (s->pgrabbed) XUngrabPointer(s->dpy, CurrentTime);
    }
    for (Cursor c : s->cursors) if (c) XFreeCursor(s->dpy, c);
    if (s->cr) cairo_destroy(s->cr);
    if (s->buf_surf) cairo_surface_destroy(s->buf_surf);
    if (s->win_surf) cairo_surface_destroy(s->win_surf);
    if (win_alive && s->win) XDestroyWindow(s->dpy, s->win);
    if (s->cmap) XFreeColormap(s->dpy, s->cmap);
    XFlush(s->dpy);
    XCloseDisplay(s->dpy);
  }
  delete s;
  if (done) done(ok, out);
}

// Drains queued X11 events. Returns false if `s` was finished and deleted.
bool x_process_events(XSel* s, bool force_draw = false) {
  bool dirty = force_draw;
  while (!s->finished && XPending(s->dpy)) {
    XEvent ev;
    XNextEvent(s->dpy, &ev);
    switch (ev.type) {
      case Expose:
        dirty = true;
        break;
      case MapNotify:
        x_try_grabs(s);
        dirty = true;
        break;
      case DestroyNotify:
        x_finish(s, false, false, false, true);
        return false;
      case ButtonPress: {
        if (ev.xbutton.button != Button1) break;
        double x = ev.xbutton.x / s->sx;
        double y = ev.xbutton.y / s->sy;
        if (s->cancel_btn.contains(x, y)) {
          s->pressed = BtnCancel;
          dirty = true;
          break;
        }
        if (s->ok_btn.contains(x, y)) {
          if (x_can_confirm(s)) { s->pressed = BtnOk; dirty = true; }
          break;
        }
        if (s->bar.contains(x, y)) break;
        s->drag = hit_test_coords(s->has, s->x0, s->y0, s->x1, s->y1, x, y);
        s->gx = x; s->gy = y;
        if (s->drag == Draw) {
          s->x0 = s->x1 = x; s->y0 = s->y1 = y;
          s->has = true;
          s->drag = SE;
          s->ox0 = x; s->oy0 = y; s->ox1 = x; s->oy1 = y;
        } else {
          double l, t, r, b;
          normalize_coords(s->x0, s->y0, s->x1, s->y1, l, t, r, b);
          s->x0 = l; s->y0 = t; s->x1 = r; s->y1 = b;
          s->ox0 = l; s->oy0 = t; s->ox1 = r; s->oy1 = b;
        }
        dirty = true;
        break;
      }
      case MotionNotify: {
        double raw_x = ev.xmotion.x / s->sx;
        double raw_y = ev.xmotion.y / s->sy;
        double x = std::clamp(raw_x, 0.0, double(s->mon.width));
        double y = std::clamp(raw_y, 0.0, double(s->mon.height));
        if (s->drag == NoHit) {
          Btn nh = s->cancel_btn.contains(raw_x, raw_y) ? BtnCancel
                 : s->ok_btn.contains(raw_x, raw_y) ? BtnOk : BtnNone;
          if (nh != s->hover) { s->hover = nh; dirty = true; }
          if (s->bar.contains(raw_x, raw_y)) {
            x_set_cursor(s, 11);
          } else {
            Hit h = hit_test_coords(s->has, s->x0, s->y0, s->x1, s->y1, raw_x, raw_y);
            x_set_cursor(s, int(h));
          }
        } else {
          apply_drag(s->drag, x - s->gx, y - s->gy, x, y, s->mon.width, s->mon.height,
                     s->ox0, s->oy0, s->ox1, s->oy1, s->x0, s->y0, s->x1, s->y1);
          dirty = true;
        }
        break;
      }
      case ButtonRelease: {
        if (ev.xbutton.button != Button1) break;
        double x = ev.xbutton.x / s->sx;
        double y = ev.xbutton.y / s->sy;
        if (s->pressed == BtnCancel && s->cancel_btn.contains(x, y)) {
          x_finish(s, false, false);
          return false;
        }
        if (s->pressed == BtnOk && s->ok_btn.contains(x, y) && x_can_confirm(s)) {
          x_finish(s, true, false);
          return false;
        }
        s->pressed = BtnNone;
        s->drag = NoHit;
        dirty = true;
        break;
      }
      case KeyPress: {
        KeySym ks = XLookupKeysym(&ev.xkey, 0);
        if (ks == XK_Escape) {
          x_finish(s, false, false);
          return false;
        }
        if ((ks == XK_Return || ks == XK_KP_Enter) && x_can_confirm(s)) {
          x_finish(s, true, false);
          return false;
        }
        break;
      }
      default:
        break;
    }
  }
  if (!s->finished) {
    if (dirty) x_draw(s);
    XFlush(s->dpy);
  }
  return true;
}

gboolean on_x_fd(gint, GIOCondition cond, gpointer data) {
  auto* s = static_cast<XSel*>(data);
  if (cond & (G_IO_HUP | G_IO_ERR)) {
    x_finish(s, false, false, false, false);
    return G_SOURCE_REMOVE;
  }
  return x_process_events(s) ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

bool try_run_xwayland(GdkDisplay* disp, const GdkRectangle& mon,
                      const char* title, const char* confirm_label,
                      Rect initial, RegionSelector::Done& done) {
  const char* disp_env = g_getenv("DISPLAY");
  if (!disp_env || !*disp_env) return false;
  int n = gdk_display_get_n_monitors(disp);
  if (n <= 0 || mon.width <= 0 || mon.height <= 0) return false;

  Display* dpy = XOpenDisplay(nullptr);
  if (!dpy) return false;
  int scr = DefaultScreen(dpy);
  int root_w = DisplayWidth(dpy, scr), root_h = DisplayHeight(dpy, scr);
  XVisualInfo vinfo{};
  if (root_w <= 0 || root_h <= 0 || !XMatchVisualInfo(dpy, scr, 32, TrueColor, &vinfo)) {
    XCloseDisplay(dpy);
    return false;
  }

  // Map logical monitor coordinates to XWayland's root coordinate space.
  int minx = 1 << 30, miny = 1 << 30, maxx = -(1 << 30), maxy = -(1 << 30);
  for (int i = 0; i < n; ++i) {
    GdkRectangle g{};
    gdk_monitor_get_geometry(gdk_display_get_monitor(disp, i), &g);
    minx = std::min(minx, g.x); miny = std::min(miny, g.y);
    maxx = std::max(maxx, g.x + g.width); maxy = std::max(maxy, g.y + g.height);
  }
  double sx = double(root_w) / std::max(1, maxx - minx);
  double sy = double(root_h) / std::max(1, maxy - miny);
  int wx = int(std::lround((mon.x - minx) * sx));
  int wy = int(std::lround((mon.y - miny) * sy));
  int ww = std::max(1, int(std::lround(mon.width * sx)));
  int wh = std::max(1, int(std::lround(mon.height * sy)));

  Window root = RootWindow(dpy, scr);
  auto* s = new XSel;
  s->dpy = dpy;
  s->mon = mon;
  s->sx = sx;
  s->sy = sy;
  s->title = title ? title : "";
  s->confirm_label = confirm_label ? confirm_label : "OK";
  s->done = std::move(done);

  s->cmap = XCreateColormap(dpy, root, vinfo.visual, AllocNone);
  XSetWindowAttributes attrs{};
  attrs.colormap = s->cmap;
  attrs.background_pixel = 0;
  attrs.border_pixel = 0;
  // Override-redirect avoids _NET_WM_STATE_FULLSCREEN so GNOME/Mutter keeps the window transparent
  // instead of drawing a black backdrop, while still covering the top bar and dock.
  attrs.override_redirect = True;
  attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                     PointerMotionMask | KeyPressMask | StructureNotifyMask;

  s->win = XCreateWindow(dpy, root, wx, wy, unsigned(ww), unsigned(wh), 0,
                         vinfo.depth, InputOutput, vinfo.visual,
                         CWColormap | CWBackPixel | CWBorderPixel |
                         CWOverrideRedirect | CWEventMask, &attrs);
  s->win_surf = cairo_xlib_surface_create(dpy, s->win, vinfo.visual, ww, wh);
  s->buf_surf = cairo_surface_create_similar(s->win_surf, CAIRO_CONTENT_COLOR_ALPHA, ww, wh);
  s->cr = cairo_create(s->buf_surf);

  s->cursors[NoHit] = XCreateFontCursor(dpy, XC_crosshair);
  s->cursors[Draw] = XCreateFontCursor(dpy, XC_crosshair);
  s->cursors[Move] = XCreateFontCursor(dpy, XC_fleur);
  s->cursors[NW] = XCreateFontCursor(dpy, XC_top_left_corner);
  s->cursors[N] = XCreateFontCursor(dpy, XC_top_side);
  s->cursors[NE] = XCreateFontCursor(dpy, XC_top_right_corner);
  s->cursors[E] = XCreateFontCursor(dpy, XC_right_side);
  s->cursors[SE] = XCreateFontCursor(dpy, XC_bottom_right_corner);
  s->cursors[S] = XCreateFontCursor(dpy, XC_bottom_side);
  s->cursors[SW] = XCreateFontCursor(dpy, XC_bottom_left_corner);
  s->cursors[WW] = XCreateFontCursor(dpy, XC_left_side);
  s->cursors[11] = XCreateFontCursor(dpy, XC_left_ptr);

  if (initial.valid()) {
    s->x0 = initial.x - mon.x; s->y0 = initial.y - mon.y;
    s->x1 = s->x0 + initial.w; s->y1 = s->y0 + initial.h;
    s->has = true;
  }
  x_layout_toolbar(s);
  x_set_cursor(s, int(Draw));
  XMapRaised(dpy, s->win);
  x_try_grabs(s);
  // Drain events read into Xlib's buffer during the grab replies before watching the fd.
  if (!x_process_events(s, true)) return true;

  s->fd_watch = g_unix_fd_add(ConnectionNumber(dpy), GIOCondition(G_IO_IN | G_IO_HUP | G_IO_ERR),
                              on_x_fd, s);
  return true;
}

#endif  // WR_HAVE_X11 && WR_HAVE_CAIRO_XLIB

struct Sel {
  GtkWidget* win = nullptr;
  GtkWidget* area = nullptr;
  GtkWidget* dims = nullptr;
  GtkWidget* ok_btn = nullptr;
  GdkPixbuf* backdrop = nullptr;
  cairo_surface_t* bg_surf = nullptr;
  int bg_w = 0, bg_h = 0, bg_scale = 0;
  GdkRectangle mon{};
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // selection in window coordinates
  bool has = false;
  Hit drag = NoHit;
  double gx = 0, gy = 0;                   // drag anchor
  double ox0 = 0, oy0 = 0, ox1 = 0, oy1 = 0;
  RegionSelector::Done done;
  bool finished = false;
};

void update_dims(Sel* s) {
  double l, t, r, b;
  normalize_coords(s->x0, s->y0, s->x1, s->y1, l, t, r, b);
  gchar* txt = s->has ? g_strdup_printf("%d × %d", int(r - l), int(b - t)) : g_strdup("Drag to select an area");
  gtk_label_set_text(GTK_LABEL(s->dims), txt);
  g_free(txt);
  gtk_widget_set_sensitive(s->ok_btn, s->has && (r - l) >= kMinSel && (b - t) >= kMinSel);
  gtk_widget_queue_draw(s->area);
}

void finish(Sel* s, bool ok) {
  if (s->finished) return;
  s->finished = true;
  double l, t, r, b;
  normalize_coords(s->x0, s->y0, s->x1, s->y1, l, t, r, b);
  Rect out{s->mon.x + int(l), s->mon.y + int(t), int(r - l), int(b - t)};
  auto done = s->done;
  gtk_widget_destroy(s->win);   // overlay goes away before the callback runs
  if (s->bg_surf) cairo_surface_destroy(s->bg_surf);
  if (s->backdrop) g_object_unref(s->backdrop);
  delete s;
  if (done) done(ok, out);
}

gboolean on_draw(GtkWidget* w, cairo_t* cr, gpointer data) {
  auto* s = static_cast<Sel*>(data);
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  if (W <= 0 || H <= 0) return TRUE;
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  if (s->backdrop) {
    GdkWindow* gw = gtk_widget_get_window(w);
    int scale = gtk_widget_get_scale_factor(w);
    if (gw) {
      // Cache the scaled backdrop surface so dragging does not reconvert the pixbuf every frame.
      if (!s->bg_surf || s->bg_w != W || s->bg_h != H || s->bg_scale != scale) {
        if (s->bg_surf) cairo_surface_destroy(s->bg_surf);
        s->bg_surf = gdk_window_create_similar_surface(gw, CAIRO_CONTENT_COLOR, W, H);
        s->bg_w = W; s->bg_h = H; s->bg_scale = scale;
        cairo_t* bc = cairo_create(s->bg_surf);
        cairo_set_operator(bc, CAIRO_OPERATOR_SOURCE);
        double sx = double(W) / gdk_pixbuf_get_width(s->backdrop);
        double sy = double(H) / gdk_pixbuf_get_height(s->backdrop);
        cairo_scale(bc, sx, sy);
        gdk_cairo_set_source_pixbuf(bc, s->backdrop, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(bc), CAIRO_FILTER_BILINEAR);
        cairo_paint(bc);
        cairo_destroy(bc);
      }
      cairo_set_source_surface(cr, s->bg_surf, 0, 0);
      cairo_paint(cr);
    } else {
      cairo_save(cr);
      double sx = double(W) / gdk_pixbuf_get_width(s->backdrop);
      double sy = double(H) / gdk_pixbuf_get_height(s->backdrop);
      cairo_scale(cr, sx, sy);
      gdk_cairo_set_source_pixbuf(cr, s->backdrop, 0, 0);
      cairo_paint(cr);
      cairo_restore(cr);
    }
  } else {
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
  }
  draw_selection(cr, W, H, s->has, s->x0, s->y0, s->x1, s->y1, true);
  return TRUE;
}

gboolean on_press(GtkWidget*, GdkEventButton* e, gpointer data) {
  auto* s = static_cast<Sel*>(data);
  if (e->button != 1) return TRUE;
  s->drag = hit_test_coords(s->has, s->x0, s->y0, s->x1, s->y1, e->x, e->y);
  s->gx = e->x; s->gy = e->y;
  if (s->drag == Draw) {
    s->x0 = s->x1 = e->x; s->y0 = s->y1 = e->y;
    s->has = true;
    s->drag = SE;                      // keep dragging the far corner
    s->ox0 = e->x; s->oy0 = e->y; s->ox1 = e->x; s->oy1 = e->y;
  } else {
    double l, t, r, b;
    normalize_coords(s->x0, s->y0, s->x1, s->y1, l, t, r, b);
    s->x0 = l; s->y0 = t; s->x1 = r; s->y1 = b;
    s->ox0 = l; s->oy0 = t; s->ox1 = r; s->oy1 = b;
  }
  update_dims(s);
  return TRUE;
}

gboolean on_motion(GtkWidget* w, GdkEventMotion* e, gpointer data) {
  auto* s = static_cast<Sel*>(data);
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  double x = std::clamp(e->x, 0.0, double(W)), y = std::clamp(e->y, 0.0, double(H));
  if (s->drag == NoHit) {
    Hit h = hit_test_coords(s->has, s->x0, s->y0, s->x1, s->y1, e->x, e->y);
    const char* cur = "crosshair";
    switch (h) {
      case Move: cur = "move"; break;
      case NW: cur = "nw-resize"; break;
      case N: cur = "n-resize"; break;
      case NE: cur = "ne-resize"; break;
      case E: cur = "e-resize"; break;
      case SE: cur = "se-resize"; break;
      case S: cur = "s-resize"; break;
      case SW: cur = "sw-resize"; break;
      case WW: cur = "w-resize"; break;
      default: break;
    }
    GdkCursor* c = gdk_cursor_new_from_name(gdk_window_get_display(gtk_widget_get_window(w)), cur);
    gdk_window_set_cursor(gtk_widget_get_window(w), c);
    if (c) g_object_unref(c);
    return TRUE;
  }
  apply_drag(s->drag, x - s->gx, y - s->gy, x, y, W, H,
             s->ox0, s->oy0, s->ox1, s->oy1, s->x0, s->y0, s->x1, s->y1);
  update_dims(s);
  return TRUE;
}

gboolean on_release(GtkWidget*, GdkEventButton*, gpointer data) {
  auto* s = static_cast<Sel*>(data);
  s->drag = NoHit;
  return TRUE;
}

gboolean on_key(GtkWidget*, GdkEventKey* e, gpointer data) {
  if (e->keyval == GDK_KEY_Escape) { finish(static_cast<Sel*>(data), false); return TRUE; }
  return FALSE;
}

GdkPixbuf* capture_wayland_backdrop(GdkDisplay* disp, const GdkRectangle& mon) {
  std::string err;
  std::string tmp = portal_screenshot(err);
  if (tmp.empty()) {
    g_message("Region selector backdrop unavailable: %s", err.c_str());
    return nullptr;
  }
  GError* e = nullptr;
  GdkPixbuf* full = gdk_pixbuf_new_from_file(tmp.c_str(), &e);
  g_remove(tmp.c_str());
  if (!full) {
    g_message("Could not read region selector backdrop: %s", e ? e->message : "unknown error");
    g_clear_error(&e);
    return nullptr;
  }
  int n = gdk_display_get_n_monitors(disp);
  int fw = gdk_pixbuf_get_width(full), fh = gdk_pixbuf_get_height(full);
  if (n <= 0 || fw <= 0 || fh <= 0) {
    g_object_unref(full);
    return nullptr;
  }
  // Portal screenshot spans the full desktop; crop out the target monitor.
  int minx = 1 << 30, miny = 1 << 30, maxx = -(1 << 30), maxy = -(1 << 30);
  for (int i = 0; i < n; ++i) {
    GdkRectangle g;
    gdk_monitor_get_geometry(gdk_display_get_monitor(disp, i), &g);
    minx = std::min(minx, g.x); miny = std::min(miny, g.y);
    maxx = std::max(maxx, g.x + g.width); maxy = std::max(maxy, g.y + g.height);
  }
  double sx = double(fw) / std::max(1, maxx - minx);
  double sy = double(fh) / std::max(1, maxy - miny);
  int x = std::clamp(int(std::lround((mon.x - minx) * sx)), 0, fw - 1);
  int y = std::clamp(int(std::lround((mon.y - miny) * sy)), 0, fh - 1);
  int w = std::clamp(int(std::lround(mon.width * sx)), 1, fw - x);
  int h = std::clamp(int(std::lround(mon.height * sy)), 1, fh - y);
  GdkPixbuf* sub = gdk_pixbuf_new_subpixbuf(full, x, y, w, h);
  GdkPixbuf* copy = gdk_pixbuf_copy(sub);
  g_object_unref(sub);
  g_object_unref(full);
  return copy;
}

}  // namespace

bool RegionSelector::needs_hide_delay() {
  if (!session_is_wayland()) return false;
#if defined(WR_HAVE_X11) && defined(WR_HAVE_CAIRO_XLIB)
  const char* disp = g_getenv("DISPLAY");
  if (disp && *disp) return false;
#endif
  return true;
}

void RegionSelector::run(int monitor_index, const char* title, const char* confirm_label, Rect initial,
                         Done done) {
  GdkScreen* screen = gdk_screen_get_default();
  GdkDisplay* disp = gdk_display_get_default();
  int mon_idx = std::clamp(monitor_index, 0, std::max(0, gdk_display_get_n_monitors(disp) - 1));
  GdkMonitor* mon = gdk_display_get_monitor(disp, mon_idx);
  GdkRectangle mon_geom{};
  gdk_monitor_get_geometry(mon, &mon_geom);

  const bool wayland = session_is_wayland();
#if defined(WR_HAVE_X11) && defined(WR_HAVE_CAIRO_XLIB)
  // Prefer an XWayland ARGB override-redirect overlay on Wayland: avoids Mutter's black
  // fullscreen backdrop with no screenshot, no shutter sound, and full monitor coverage.
  if (wayland && try_run_xwayland(disp, mon_geom, title, confirm_label, initial, done)) return;
#endif

  auto* s = new Sel;
  s->done = std::move(done);
  s->mon = mon_geom;

  s->win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_decorated(GTK_WINDOW(s->win), FALSE);
  gtk_window_set_skip_taskbar_hint(GTK_WINDOW(s->win), TRUE);
  gtk_window_set_keep_above(GTK_WINDOW(s->win), TRUE);
  gtk_window_set_title(GTK_WINDOW(s->win), "Wiki-Record selection");
  gtk_widget_set_app_paintable(s->win, TRUE);

  const bool composited = gdk_screen_is_composited(screen) && gdk_screen_get_rgba_visual(screen);
  if (wayland) {
    // Fallback when XWayland is unavailable: paint a frozen screenshot behind the overlay
    // so fullscreen stays opaque on compositors that black out transparent fullscreen windows.
    s->backdrop = capture_wayland_backdrop(disp, s->mon);
  } else if (!composited) {
    // No compositor: show a frozen, dimmed copy of the screen instead.
    s->backdrop = gdk_pixbuf_get_from_window(gdk_screen_get_root_window(screen), s->mon.x, s->mon.y,
                                             s->mon.width, s->mon.height);
  }
  if (composited && !s->backdrop) {
    gtk_widget_set_visual(s->win, gdk_screen_get_rgba_visual(screen));
  }

  s->area = gtk_drawing_area_new();
  gtk_widget_add_events(s->area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
  g_signal_connect(s->area, "draw", G_CALLBACK(on_draw), s);
  g_signal_connect(s->area, "button-press-event", G_CALLBACK(on_press), s);
  g_signal_connect(s->area, "button-release-event", G_CALLBACK(on_release), s);
  g_signal_connect(s->area, "motion-notify-event", G_CALLBACK(on_motion), s);
  g_signal_connect(s->win, "key-press-event", G_CALLBACK(on_key), s);

  // Floating toolbar: title, live dimensions, explicit Cancel / Confirm.
  GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_style_context_add_class(gtk_widget_get_style_context(bar), "wr");
  gtk_style_context_add_class(gtk_widget_get_style_context(bar), "seltoolbar");
  gtk_widget_set_halign(bar, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(bar, GTK_ALIGN_START);
  gtk_widget_set_margin_top(bar, 24);
  GtkWidget* t = gtk_label_new(title);
  gtk_style_context_add_class(gtk_widget_get_style_context(t), "muted");
  s->dims = gtk_label_new("");
  gtk_widget_set_size_request(s->dims, 150, -1);
  GtkWidget* cancel = gtk_button_new_with_label("Cancel");
  s->ok_btn = gtk_button_new_with_label(confirm_label);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->ok_btn), "primary");
  gtk_box_pack_start(GTK_BOX(bar), t, FALSE, FALSE, 6);
  gtk_box_pack_start(GTK_BOX(bar), s->dims, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(bar), cancel, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(bar), s->ok_btn, FALSE, FALSE, 0);
  g_signal_connect(cancel, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) { finish(static_cast<Sel*>(d), false); }), s);
  g_signal_connect(s->ok_btn, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) { finish(static_cast<Sel*>(d), true); }), s);

  GtkWidget* overlay = gtk_overlay_new();
  gtk_container_add(GTK_CONTAINER(overlay), s->area);
  gtk_overlay_add_overlay(GTK_OVERLAY(overlay), bar);
  gtk_container_add(GTK_CONTAINER(s->win), overlay);

  if (initial.valid()) {
    s->x0 = initial.x - s->mon.x; s->y0 = initial.y - s->mon.y;
    s->x1 = s->x0 + initial.w; s->y1 = s->y0 + initial.h;
    s->has = true;
  }
  // Explicit geometry as a fallback for setups without a window manager honoring fullscreen.
  gtk_window_set_default_size(GTK_WINDOW(s->win), s->mon.width, s->mon.height);
  if (!wayland) gtk_window_move(GTK_WINDOW(s->win), s->mon.x, s->mon.y);
  gtk_widget_show_all(s->win);
  if (!wayland || s->backdrop) {
    gtk_window_fullscreen_on_monitor(GTK_WINDOW(s->win), screen, std::clamp(mon_idx, 0, 63));
  } else {
    // Avoid fullscreen when transparency fallback is active on Wayland so Mutter won't add a black backdrop.
    gtk_window_maximize(GTK_WINDOW(s->win));
  }
  update_dims(s);
  gtk_window_present(GTK_WINDOW(s->win));
}

}  // namespace wr
