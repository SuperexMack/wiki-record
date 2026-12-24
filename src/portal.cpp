#include "portal.h"
#include <gio/gunixfdlist.h>
#include <unistd.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace wr {

bool session_is_wayland() {
  const char* t = g_getenv("XDG_SESSION_TYPE");
  return (t && g_strcmp0(t, "wayland") == 0) || (g_getenv("WAYLAND_DISPLAY") && !g_getenv("DISPLAY"));
}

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
  ok = portal_request(s.conn, iface, "Start", [&](const std::string& tok) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(tok.c_str()));
    return g_variant_new("(osa{sv})", s.session_path.c_str(), "", &b);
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

std::string portal_screenshot(std::string& err) {
  GError* e = nullptr;
  GDBusConnection* conn = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &e);
  if (!conn) {
    err = std::string("Cannot reach the session bus: ") + (e ? e->message : "?");
    g_clear_error(&e);
    return "";
  }
  GVariant* res = nullptr;
  bool ok = portal_request(conn, "org.freedesktop.portal.Screenshot", "Screenshot",
                           [&](const std::string& tok) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(tok.c_str()));
    g_variant_builder_add(&b, "{sv}", "interactive", g_variant_new_boolean(FALSE));
    return g_variant_new("(sa{sv})", "", &b);
  }, &res, err, 60);
  std::string out;
  if (ok) {
    const gchar* uri = nullptr;
    if (g_variant_lookup(res, "uri", "&s", &uri)) {
      gchar* f = g_filename_from_uri(uri, nullptr, nullptr);
      if (f) { out = f; g_free(f); }
    }
    if (out.empty()) err = "Portal returned no screenshot";
    g_variant_unref(res);
  }
  g_object_unref(conn);
  return out;
}

}  // namespace wr
