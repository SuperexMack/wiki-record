#include "portal.h"
#include <gio/gunixfdlist.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <gtk/gtk.h>
#include <set>
#include <unistd.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#if defined(GDK_WINDOWING_X11)
#include <gdk/gdkx.h>
#endif
#if defined(GDK_WINDOWING_WAYLAND)
#include <gdk/gdkwayland.h>
#endif

namespace wr {

bool session_is_wayland() {
  // The GDK backend is authoritative when a display exists: it stays correct
  // when DISPLAY is also set (XWayland) or XDG_SESSION_TYPE is missing.
  GdkDisplay* d = gdk_display_get_default();
  if (d) {
#if defined(GDK_WINDOWING_WAYLAND)
    if (GDK_IS_WAYLAND_DISPLAY(d)) return true;
#endif
#if defined(GDK_WINDOWING_X11)
    if (GDK_IS_X11_DISPLAY(d)) return false;
#endif
  }
  const char* t = g_getenv("XDG_SESSION_TYPE");
  return (t && g_strcmp0(t, "wayland") == 0) || (g_getenv("WAYLAND_DISPLAY") && !g_getenv("DISPLAY"));
}

namespace {

// Portal "window identifier" for the main window. GNOME's portal backend
// fails the request outright ("Failed to associate portal window with parent
// window", response 2) when this is empty, so pass the real identifier the
// way libportal does: "x11:<xid>" or "wayland:<wl_surface>".
std::string parent_window_identifier() {
  GList* wins = gtk_window_list_toplevels();
  GtkWidget* any = nullptr;
  for (GList* l = wins; l; l = l->next) {
    if (!GTK_IS_WINDOW(l->data)) continue;
    if (!any) any = GTK_WIDGET(l->data);
    if (gtk_widget_get_visible(GTK_WIDGET(l->data))) { any = GTK_WIDGET(l->data); break; }
  }
  g_list_free(wins);
  if (!any) return "";
  GdkWindow* gw = gtk_widget_get_window(any);
  if (!gw) return "";
  char buf[96];
#if defined(GDK_WINDOWING_WAYLAND)
  if (GDK_IS_WAYLAND_WINDOW(gw)) {
    snprintf(buf, sizeof(buf), "wayland:%p",
             (void*)gdk_wayland_window_get_wl_surface(gw));
    return buf;
  }
#endif
#if defined(GDK_WINDOWING_X11)
  if (GDK_IS_X11_WINDOW(gw)) {
    snprintf(buf, sizeof(buf), "x11:%u", (unsigned)gdk_x11_window_get_xid(gw));
    return buf;
  }
#endif
  return "";
}

}  // namespace

namespace {

constexpr const char* kBus = "org.freedesktop.portal.Desktop";
constexpr const char* kPath = "/org/freedesktop/portal/desktop";

struct ReqState {
  GMainLoop* loop = nullptr;
  guint response = 99;
  GVariant* results = nullptr;
  bool timed_out = false;
};

void on_response(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*,
                 GVariant* params, gpointer data) {
  auto* st = static_cast<ReqState*>(data);
  GVariant* res = nullptr;
  g_variant_get(params, "(u@a{sv})", &st->response, &res);
  st->results = res;
  g_main_loop_quit(st->loop);
}

gboolean on_timeout(gpointer data) {
  auto* st = static_cast<ReqState*>(data);
  st->timed_out = true;
  g_main_loop_quit(st->loop);
  return G_SOURCE_REMOVE;
}

std::string token(const char* prefix) {
  static int n = 0;
  return std::string(prefix) + "_" + std::to_string(getpid()) + "_" + std::to_string(++n);
}

// Calls a portal method that answers through a Request/Response signal.
// `build` receives the handle_token and returns the (floating) call parameters.
template <class Build>
bool portal_request(GDBusConnection* conn, const char* iface, const char* method, Build build,
                    GVariant** results, std::string& err, int timeout_s = 180) {
  std::string tok = token("wr");
  std::string sender = g_dbus_connection_get_unique_name(conn) + 1;
  for (auto& ch : sender) if (ch == '.') ch = '_';
  std::string req_path = "/org/freedesktop/portal/desktop/request/" + sender + "/" + tok;

  ReqState st;
  st.loop = g_main_loop_new(nullptr, FALSE);
  guint sub = g_dbus_connection_signal_subscribe(conn, kBus, "org.freedesktop.portal.Request",
                                                 "Response", req_path.c_str(), nullptr,
                                                 G_DBUS_SIGNAL_FLAGS_NONE, on_response, &st, nullptr);
  GError* e = nullptr;
  GVariant* r = g_dbus_connection_call_sync(conn, kBus, kPath, iface, method, build(tok),
                                            nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, &e);
  bool ok = false;
  if (!r) {
    err = std::string(method) + ": " + (e ? e->message : "call failed");
    g_clear_error(&e);
  } else {
    g_variant_unref(r);
    guint t = g_timeout_add_seconds(timeout_s, on_timeout, &st);
    g_main_loop_run(st.loop);
    if (!st.timed_out) g_source_remove(t);
    if (st.timed_out) err = std::string(method) + ": timed out waiting for the portal";
    else if (st.response == 1) err = "Cancelled";
    else if (st.response != 0) err = std::string(method) + ": portal request failed";
    else ok = true;
  }
  g_dbus_connection_signal_unsubscribe(conn, sub);
  g_main_loop_unref(st.loop);
  if (ok && results) *results = st.results;
  else if (st.results) g_variant_unref(st.results);
  return ok;
}

}  // namespace

bool screencast_open(ScreenCastSession& s, bool show_cursor, bool cursor_metadata,
                     std::string& err) {
  s.cursor_metadata = false;
  s.width = s.height = 0;
  s.node = 0;
  s.fd = -1;
  GError* e = nullptr;
  s.conn = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &e);
  if (!s.conn) {
    err = std::string("Cannot reach the session bus: ") + (e ? e->message : "?");
    g_clear_error(&e);
    return false;
  }
  const char* iface = "org.freedesktop.portal.ScreenCast";
  GVariant* res = nullptr;

  // Cursor metadata (mode 4) is what lets smart zoom track the pointer on
  // Wayland. Only request it when the portal advertises support; otherwise
  // fall back to an embedded or hidden cursor so recording still works.
  uint32_t cursor_mode = show_cursor ? 2u : 1u;
  if (cursor_metadata) {
    uint32_t modes = 0;
    GVariant* prop = g_dbus_connection_call_sync(
        s.conn, kBus, kPath, "org.freedesktop.DBus.Properties", "Get",
        g_variant_new("(ss)", iface, "AvailableCursorModes"), G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr);
    if (prop) {
      GVariant* v = nullptr;
      g_variant_get(prop, "(v)", &v);
      if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_UINT32))
        modes = g_variant_get_uint32(v);
      if (v) g_variant_unref(v);
      g_variant_unref(prop);
    }
    if (modes & 4u) {
      cursor_mode = 4u;
      s.cursor_metadata = true;
    }
  }

  // 1. CreateSession
  bool ok = portal_request(s.conn, iface, "CreateSession", [&](const std::string& tok) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(tok.c_str()));
    g_variant_builder_add(&b, "{sv}", "session_handle_token",
                          g_variant_new_string(token("wrs").c_str()));
    return g_variant_new("(a{sv})", &b);
  }, &res, err);
  if (!ok) { screencast_close(s); return false; }
  const gchar* sh = nullptr;
  if (!g_variant_lookup(res, "session_handle", "&s", &sh)) {
    err = "Portal returned no session handle";
    g_variant_unref(res);
    screencast_close(s);
    return false;
  }
  s.session_path = sh;
  g_variant_unref(res);

  // 2. SelectSources (monitors only, cursor mode chosen above)
  ok = portal_request(s.conn, iface, "SelectSources", [&](const std::string& tok) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(tok.c_str()));
    g_variant_builder_add(&b, "{sv}", "types", g_variant_new_uint32(1));
    g_variant_builder_add(&b, "{sv}", "multiple", g_variant_new_boolean(FALSE));
    g_variant_builder_add(&b, "{sv}", "cursor_mode", g_variant_new_uint32(cursor_mode));
    return g_variant_new("(oa{sv})", s.session_path.c_str(), &b);
  }, nullptr, err);
  if (!ok) { screencast_close(s); return false; }

  // 3. Start (the portal shows the display picker here)
  std::string parent = parent_window_identifier();
  ok = portal_request(s.conn, iface, "Start", [&](const std::string& tok) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(tok.c_str()));
    return g_variant_new("(osa{sv})", s.session_path.c_str(), parent.c_str(), &b);
  }, &res, err);
  if (!ok) { screencast_close(s); return false; }
  GVariant* streams = g_variant_lookup_value(res, "streams", G_VARIANT_TYPE("a(ua{sv})"));
  if (!streams || g_variant_n_children(streams) < 1) {
    err = "No screen was shared";
    if (streams) g_variant_unref(streams);
    g_variant_unref(res);
    screencast_close(s);
    return false;
  }
  GVariant* props = nullptr;
  g_variant_get_child(streams, 0, "(u@a{sv})", &s.node, &props);
  int w = 0, h = 0;
  if (g_variant_lookup(props, "size", "(ii)", &w, &h)) { s.width = w; s.height = h; }
  g_variant_unref(props);
  g_variant_unref(streams);
  g_variant_unref(res);

  // 4. OpenPipeWireRemote -> fd
  GUnixFDList* out_fds = nullptr;
  GVariantBuilder b;
  g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
  GVariant* r = g_dbus_connection_call_with_unix_fd_list_sync(
      s.conn, kBus, kPath, iface, "OpenPipeWireRemote",
      g_variant_new("(oa{sv})", s.session_path.c_str(), &b), nullptr, G_DBUS_CALL_FLAGS_NONE, -1,
      nullptr, &out_fds, nullptr, &e);
  if (!r) {
    err = std::string("OpenPipeWireRemote: ") + (e ? e->message : "failed");
    g_clear_error(&e);
    screencast_close(s);
    return false;
  }
  gint idx = -1;
  g_variant_get(r, "(h)", &idx);
  g_variant_unref(r);
  s.fd = out_fds ? g_unix_fd_list_get(out_fds, idx, &e) : -1;
  if (out_fds) g_object_unref(out_fds);
  if (s.fd < 0) {
    err = std::string("Could not get the PipeWire fd: ") + (e ? e->message : "?");
    g_clear_error(&e);
    screencast_close(s);
    return false;
  }
  return true;
}

void screencast_close(ScreenCastSession& s) {
  if (s.conn && !s.session_path.empty()) {
    g_dbus_connection_call(s.conn, kBus, s.session_path.c_str(), "org.freedesktop.portal.Session",
                           "Close", nullptr, nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr,
                           nullptr);
  }
  // pipewiresrc owns the fd while the pipeline is alive; the recorder closes it afterwards.
  s.session_path.clear();
  s.cursor_metadata = false;
  if (s.conn) { g_object_unref(s.conn); s.conn = nullptr; }
}

namespace {

// Node ids currently on the PipeWire core (via pw-dump), for diffing.
std::set<unsigned> pipewire_node_ids() {
  std::set<unsigned> ids;
  if (!g_find_program_in_path("pw-dump")) return ids;
  gchar* out = nullptr;
  if (!g_spawn_command_line_sync("pw-dump", &out, nullptr, nullptr, nullptr) || !out) {
    g_free(out);
    return ids;
  }
  const char* p = out;
  while ((p = strstr(p, "PipeWire:Interface:Node")) != nullptr) {
    const char* start = p > out + 200 ? p - 200 : out;
    const char* idp = nullptr;
    for (const char* q = start; q < p; ++q)
      if (strncmp(q, "\"id\":", 5) == 0) idp = q;
    if (idp) ids.insert((unsigned)strtoul(idp + 5, nullptr, 10));
    p += 10;
  }
  g_free(out);
  return ids;
}

GVariant* empty_vardict_variant() {
  GVariantBuilder b;
  g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
  return g_variant_new("(a{sv})", &b);
}

// GNOME-only screenshot fallback: grab one frame from a direct Mutter
// ScreenCast session (no picker). Used when the Screenshot portal returns
// no image, so region selection still gets a real desktop backdrop instead
// of a black overlay. Returns a temp PNG path (caller owns deletion) or "".
std::string mutter_grab_screenshot() {
  if (!gst_is_initialized()) gst_init(nullptr, nullptr);
  GError* e = nullptr;
  GDBusConnection* conn = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &e);
  if (!conn) { g_clear_error(&e); return ""; }
  auto call = [&](const char* path, const char* iface, const char* method, GVariant* params,
                  const GVariantType* reply) -> GVariant* {
    GError* ce = nullptr;
    GVariant* r = g_dbus_connection_call_sync(conn, "org.gnome.Mutter.ScreenCast", path, iface,
                                              method, params, reply, G_DBUS_CALL_FLAGS_NONE,
                                              10000, nullptr, &ce);
    g_clear_error(&ce);
    return r;
  };
  GVariant* sr = call("/org/gnome/Mutter/ScreenCast", "org.gnome.Mutter.ScreenCast",
                      "CreateSession", empty_vardict_variant(), G_VARIANT_TYPE("(o)"));
  if (!sr) { g_object_unref(conn); return ""; }
  const gchar* sess = nullptr;
  g_variant_get(sr, "(&o)", &sess);
  std::string session = sess ? sess : "";
  g_variant_unref(sr);

  auto before = pipewire_node_ids();
  GVariantBuilder b;
  g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
  GVariant* mr = call(session.c_str(), "org.gnome.Mutter.ScreenCast.Session", "RecordMonitor",
                      g_variant_new("(sa{sv})", "", &b), G_VARIANT_TYPE("(o)"));
  if (!mr) { g_object_unref(conn); return ""; }
  g_variant_unref(mr);
  GVariant* st = call(session.c_str(), "org.gnome.Mutter.ScreenCast.Session", "Start",
                      g_variant_new("()"), G_VARIANT_TYPE("()"));
  if (st) g_variant_unref(st);
  g_usleep(400000);

  unsigned node = 0;
  for (unsigned id : pipewire_node_ids())
    if (!before.count(id)) node = id;

  std::string result;
  if (node) {
    gchar* tmpl = g_build_filename(g_get_tmp_dir(), "wiki-record-mutter-XXXXXX", nullptr);
    int fd = g_mkstemp(tmpl);
    if (fd >= 0) close(fd);
    std::string path = tmpl;
    gchar* esc = g_strescape(path.c_str(), nullptr);
    gchar* desc = g_strdup_printf(
        "pipewiresrc path=%u num-buffers=1 ! videoconvert ! pngenc ! filesink location=\"%s\"",
        node, esc);
    GError* pe = nullptr;
    GstElement* pipe = gst_parse_launch(desc, &pe);
    g_clear_error(&pe);
    g_free(desc);
    g_free(esc);
    if (pipe) {
      GstBus* bus = gst_element_get_bus(pipe);
      gst_element_set_state(pipe, GST_STATE_PLAYING);
      GstMessage* m = gst_bus_timed_pop_filtered(
          bus, 6 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
      if (m) gst_message_unref(m);
      gst_element_set_state(pipe, GST_STATE_NULL);
      gst_object_unref(bus);
      gst_object_unref(pipe);
      struct stat st2 {};
      if (g_stat(path.c_str(), &st2) == 0 && st2.st_size > 0) result = path;
    }
    if (result.empty()) g_remove(path.c_str());
    g_free(tmpl);
  }

  GVariant* stop = call(session.c_str(), "org.gnome.Mutter.ScreenCast.Session", "Stop",
                        g_variant_new("()"), G_VARIANT_TYPE("()"));
  if (stop) g_variant_unref(stop);
  g_object_unref(conn);
  return result;
}

}  // namespace

std::string portal_screenshot(std::string& err) {
  GError* e = nullptr;
  GDBusConnection* conn = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &e);
  if (!conn) {
    err = std::string("Cannot reach the session bus: ") + (e ? e->message : "?");
    g_clear_error(&e);
    return "";
  }
  GVariant* res = nullptr;
  std::string parent = parent_window_identifier();
  bool ok = portal_request(conn, "org.freedesktop.portal.Screenshot", "Screenshot",
                           [&](const std::string& tok) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(tok.c_str()));
    g_variant_builder_add(&b, "{sv}", "interactive", g_variant_new_boolean(FALSE));
    return g_variant_new("(sa{sv})", parent.c_str(), &b);
  }, &res, err, 60);
  std::string out;
  bool user_cancelled = false;
  auto take_uri = [&](GVariant* r) {
    const gchar* uri = nullptr;
    if (r && g_variant_lookup(r, "uri", "&s", &uri)) {
      gchar* f = g_filename_from_uri(uri, nullptr, nullptr);
      if (f) { out = f; g_free(f); }
    }
  };
  if (ok) {
    take_uri(res);
    if (out.empty()) err = "Portal returned no screenshot";
    g_variant_unref(res);
  } else if (err == "Cancelled") {
    user_cancelled = true;
  }
  // GNOME 50 refuses a non-interactive screenshot request with a bare error
  // when no permission is stored yet. Retry once interactively so the shell
  // can show its share dialog and store the permission.
  if (out.empty() && !user_cancelled) {
    std::string err2;
    GVariant* res2 = nullptr;
    bool ok2 = portal_request(conn, "org.freedesktop.portal.Screenshot", "Screenshot",
                              [&](const std::string& tok) {
                                GVariantBuilder b;
                                g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
                                g_variant_builder_add(&b, "{sv}", "handle_token",
                                                      g_variant_new_string(tok.c_str()));
                                g_variant_builder_add(&b, "{sv}", "interactive",
                                                      g_variant_new_boolean(TRUE));
                                return g_variant_new("(sa{sv})", parent.c_str(), &b);
                              }, &res2, err2, 120);
    if (ok2) {
      take_uri(res2);
      g_variant_unref(res2);
    } else if (err2 == "Cancelled") {
      user_cancelled = true;
    }
    if (!out.empty()) err.clear(); else err = err2;
  }
  g_object_unref(conn);
  // Direct Mutter grab is the last resort (never after an explicit cancel).
  if (out.empty() && !user_cancelled) out = mutter_grab_screenshot();
  if (!out.empty()) err.clear();
  return out;
}

}  // namespace wr
