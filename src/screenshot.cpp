#include "screenshot.h"
#include <gtk/gtk.h>
#include <gst/gst.h>
#include <glib/gstdio.h>
#include <algorithm>
#include <cmath>
#include <string>
#include "portal.h"

namespace wr {

static bool x11_shot(const Rect& r, bool cursor, const std::string& path, std::string& err) {
  int w = r.w & ~1, h = r.h & ~1;
  gchar* loc = g_strescape(path.c_str(), nullptr);
  gchar* desc = g_strdup_printf(
      "ximagesrc use-damage=false num-buffers=1 show-pointer=%s startx=%d starty=%d endx=%d endy=%d "
      "! videoconvert ! pngenc ! filesink location=\"%s\"",
      cursor ? "true" : "false", r.x, r.y, r.x + w - 1, r.y + h - 1, loc);
  g_free(loc);
  GError* e = nullptr;
  GstElement* p = gst_parse_launch(desc, &e);
  g_free(desc);
  if (!p || e) {
    err = std::string("Screenshot pipeline: ") + (e ? e->message : "failed");
    g_clear_error(&e);
    if (p) gst_object_unref(p);
    return false;
  }
  GstBus* bus = gst_element_get_bus(p);
  gst_element_set_state(p, GST_STATE_PLAYING);
  GstMessage* m = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND,
                                             GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  bool ok = m && GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS;
  if (!ok) {
    if (m && GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR) {
      GError* ge = nullptr;
      gst_message_parse_error(m, &ge, nullptr);
      err = ge ? ge->message : "capture error";
      g_clear_error(&ge);
    } else err = "Screenshot timed out";
  }
  if (m) gst_message_unref(m);
  gst_element_set_state(p, GST_STATE_NULL);
  gst_object_unref(bus);
  gst_object_unref(p);
  return ok;
}

static bool portal_shot_from_file(const std::string& tmp, const Rect& monitor, const Rect& area,
                                  const std::string& path, std::string& err) {
  GError* e = nullptr;
  GdkPixbuf* full = gdk_pixbuf_new_from_file(tmp.c_str(), &e);
  if (!full) {
    err = std::string("Could not read portal screenshot: ") + (e ? e->message : "?");
    g_clear_error(&e);
    return false;
  }
  // The portal image covers the whole desktop. Map logical coordinates to its pixels.
  GdkDisplay* d = gdk_display_get_default();
  int minx = 1 << 30, miny = 1 << 30, maxx = -(1 << 30), maxy = -(1 << 30);
  for (int i = 0; i < gdk_display_get_n_monitors(d); ++i) {
    GdkRectangle g;
    gdk_monitor_get_geometry(gdk_display_get_monitor(d, i), &g);
    minx = std::min(minx, g.x); miny = std::min(miny, g.y);
    maxx = std::max(maxx, g.x + g.width); maxy = std::max(maxy, g.y + g.height);
  }
  int fw = gdk_pixbuf_get_width(full), fh = gdk_pixbuf_get_height(full);
  double sx = double(fw) / std::max(1, maxx - minx);
  double sy = double(fh) / std::max(1, maxy - miny);
  Rect r = area.valid() ? area : monitor;
  int x = std::clamp(int(std::lround((r.x - minx) * sx)), 0, fw - 1);
  int y = std::clamp(int(std::lround((r.y - miny) * sy)), 0, fh - 1);
  int w = std::clamp(int(std::lround(r.w * sx)), 1, fw - x);
  int h = std::clamp(int(std::lround(r.h * sy)), 1, fh - y);
  GdkPixbuf* sub = gdk_pixbuf_new_subpixbuf(full, x, y, w, h);
  bool ok = gdk_pixbuf_save(sub, path.c_str(), "png", &e, nullptr);
  if (!ok) { err = e ? e->message : "save failed"; g_clear_error(&e); }
  g_object_unref(sub);
  g_object_unref(full);
  return ok;
}

static bool portal_shot(const Rect& monitor, const Rect& area, const std::string& path, std::string& err) {
  std::string tmp = portal_screenshot(err);
  if (tmp.empty()) return false;
  bool ok = portal_shot_from_file(tmp, monitor, area, path, err);
  g_remove(tmp.c_str());
  return ok;
}

bool take_screenshot(const Rect& monitor, const Rect& area, bool show_cursor, const std::string& path,
                     std::string& err, const std::string& prefetched_full) {
  if (!gst_is_initialized()) gst_init(nullptr, nullptr);
  gchar* dir = g_path_get_dirname(path.c_str());
  g_mkdir_with_parents(dir, 0755);
  g_free(dir);
  if (session_is_wayland()) {
    if (!prefetched_full.empty()) {
      bool ok = portal_shot_from_file(prefetched_full, monitor, area, path, err);
      g_remove(prefetched_full.c_str());
      return ok;
    }
    return portal_shot(monitor, area, path, err);
  }
  if (!prefetched_full.empty()) g_remove(prefetched_full.c_str());
  Rect r = area.valid() ? area : monitor;
  if (!r.valid()) { err = "No display geometry available"; return false; }
  return x11_shot(r, show_cursor, path, err);
}

}  // namespace wr
