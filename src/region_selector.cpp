#include "region_selector.h"
#include <gdk/gdkkeysyms.h>
#include <algorithm>
#include <cmath>
#include <utility>

namespace wr {
namespace {

enum Hit { None, Move, NW, N, NE, E, SE, S, SW, WW, Draw };

struct Sel {
  GtkWidget* win = nullptr;
  GtkWidget* area = nullptr;
  GtkWidget* dims = nullptr;
  GtkWidget* ok_btn = nullptr;
  GdkPixbuf* backdrop = nullptr;
  GdkRectangle mon{};
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // selection in window coordinates
  bool has = false;
  Hit drag = None;
  double gx = 0, gy = 0;                   // drag anchor
  double ox0 = 0, oy0 = 0, ox1 = 0, oy1 = 0;
  RegionSelector::Done done;
  bool finished = false;
};

constexpr double kHandle = 9;

void normalize(Sel* s, double& l, double& t, double& r, double& b) {
  l = std::min(s->x0, s->x1); r = std::max(s->x0, s->x1);
  t = std::min(s->y0, s->y1); b = std::max(s->y0, s->y1);
}

void update_dims(Sel* s) {
  double l, t, r, b;
  normalize(s, l, t, r, b);
  gchar* txt = s->has ? g_strdup_printf("%d × %d", int(r - l), int(b - t)) : g_strdup("Drag to select an area");
  gtk_label_set_text(GTK_LABEL(s->dims), txt);
  g_free(txt);
  gtk_widget_set_sensitive(s->ok_btn, s->has && (r - l) >= 8 && (b - t) >= 8);
  gtk_widget_queue_draw(s->area);
}

Hit hit_test(Sel* s, double x, double y) {
  if (!s->has) return Draw;
  double l, t, r, b;
  normalize(s, l, t, r, b);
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

void finish(Sel* s, bool ok) {
  if (s->finished) return;
  s->finished = true;
  double l, t, r, b;
  normalize(s, l, t, r, b);
  Rect out{s->mon.x + int(l), s->mon.y + int(t), int(r - l), int(b - t)};
  auto done = s->done;
  gtk_widget_destroy(s->win);   // overlay goes away before the callback runs
  if (s->backdrop) g_object_unref(s->backdrop);
  delete s;
  if (done) done(ok, out);
}

gboolean on_draw(GtkWidget* w, cairo_t* cr, gpointer data) {
  auto* s = static_cast<Sel*>(data);
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  if (s->backdrop) {
    cairo_save(cr);
    double sc = double(W) / gdk_pixbuf_get_width(s->backdrop);
    cairo_scale(cr, sc, sc);
    gdk_cairo_set_source_pixbuf(cr, s->backdrop, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
  } else {
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
  }
  cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
  double l, t, r, b;
  normalize(s, l, t, r, b);
  cairo_set_source_rgba(cr, 0, 0, 0, 0.5);
  cairo_rectangle(cr, 0, 0, W, H);
  if (s->has) cairo_rectangle(cr, l, t, r - l, b - t);
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_fill(cr);
  if (s->has) {
    // near-invisible fill keeps the area clickable on compositors that pass clicks through alpha 0
    cairo_set_source_rgba(cr, 0, 0, 0, 0.01);
    cairo_rectangle(cr, l, t, r - l, b - t);
    cairo_fill(cr);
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
    gchar* txt = g_strdup_printf("%d × %d", int(r - l), int(b - t));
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
  return TRUE;
}

gboolean on_press(GtkWidget*, GdkEventButton* e, gpointer data) {
  auto* s = static_cast<Sel*>(data);
  if (e->button != 1) return TRUE;
  s->drag = hit_test(s, e->x, e->y);
  s->gx = e->x; s->gy = e->y;
  if (s->drag == Draw) {
    s->x0 = s->x1 = e->x; s->y0 = s->y1 = e->y;
    s->has = true;
    s->drag = SE;                      // keep dragging the far corner
    s->ox0 = e->x; s->oy0 = e->y; s->ox1 = e->x; s->oy1 = e->y;
  } else {
    double l, t, r, b;
    normalize(s, l, t, r, b);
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
  if (s->drag == None) {
    Hit h = hit_test(s, e->x, e->y);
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
  double dx = x - s->gx, dy = y - s->gy;
  switch (s->drag) {
    case Move: {
      double w0 = s->ox1 - s->ox0, h0 = s->oy1 - s->oy0;
      double nx = std::clamp(s->ox0 + dx, 0.0, W - w0), ny = std::clamp(s->oy0 + dy, 0.0, H - h0);
      s->x0 = nx; s->y0 = ny; s->x1 = nx + w0; s->y1 = ny + h0;
      break;
    }
    case NW: s->x0 = x; s->y0 = y; break;
    case N: s->y0 = y; break;
    case NE: s->x1 = x; s->y0 = y; break;
    case E: s->x1 = x; break;
    case SE: s->x1 = x; s->y1 = y; break;
    case S: s->y1 = y; break;
    case SW: s->x0 = x; s->y1 = y; break;
    case WW: s->x0 = x; break;
    default: break;
  }
  update_dims(s);
  return TRUE;
}

gboolean on_release(GtkWidget*, GdkEventButton*, gpointer data) {
  auto* s = static_cast<Sel*>(data);
  s->drag = None;
  return TRUE;
}

gboolean on_key(GtkWidget*, GdkEventKey* e, gpointer data) {
  if (e->keyval == GDK_KEY_Escape) { finish(static_cast<Sel*>(data), false); return TRUE; }
  return FALSE;
}

}  // namespace

void RegionSelector::run(int monitor_index, const char* title, const char* confirm_label, Rect initial,
                         Done done) {
  GdkScreen* screen = gdk_screen_get_default();
  GdkDisplay* disp = gdk_display_get_default();
  GdkMonitor* mon = gdk_display_get_monitor(disp, std::clamp(monitor_index, 0, gdk_display_get_n_monitors(disp) - 1));
  auto* s = new Sel;
  s->done = std::move(done);
  gdk_monitor_get_geometry(mon, &s->mon);

  s->win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_decorated(GTK_WINDOW(s->win), FALSE);
  gtk_window_set_skip_taskbar_hint(GTK_WINDOW(s->win), TRUE);
  gtk_window_set_keep_above(GTK_WINDOW(s->win), TRUE);
  gtk_window_set_title(GTK_WINDOW(s->win), "Wiki-Record selection");
  gtk_widget_set_app_paintable(s->win, TRUE);

  bool composited = gdk_screen_is_composited(screen) && gdk_screen_get_rgba_visual(screen);
  if (composited) {
    gtk_widget_set_visual(s->win, gdk_screen_get_rgba_visual(screen));
  } else {
    // No compositor: show a frozen, dimmed copy of the screen instead.
    s->backdrop = gdk_pixbuf_get_from_window(gdk_screen_get_root_window(screen), s->mon.x, s->mon.y,
                                             s->mon.width, s->mon.height);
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
  gtk_window_move(GTK_WINDOW(s->win), s->mon.x, s->mon.y);
  gtk_widget_show_all(s->win);
  gtk_window_fullscreen_on_monitor(GTK_WINDOW(s->win), screen, std::clamp(monitor_index, 0, 63));
  update_dims(s);
  gtk_window_present(GTK_WINDOW(s->win));
}

}  // namespace wr
