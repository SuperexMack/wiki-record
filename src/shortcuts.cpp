#include "shortcuts.h"
#include <gtk/gtk.h>
#include <utility>
#ifdef WR_HAVE_X11
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#endif

namespace wr {

#ifdef WR_HAVE_X11
namespace {

struct Bind { KeySym sym; KeyCode code; const char* action; };
Bind g_binds[] = {{XK_s, 0, "screenshot-region"}, {XK_r, 0, "show"}, {XK_p, 0, "pause-toggle"},
                 {XK_q, 0, "stop"}, {XK_l, 0, "laser-toggle"}};
Shortcuts::Callback g_cb;
bool g_grab_failed = false;

int on_x_error(Display*, XErrorEvent*) { g_grab_failed = true; return 0; }

GdkFilterReturn filter(GdkXEvent* xe, GdkEvent*, gpointer) {
  auto* e = static_cast<XEvent*>(xe);
  if (e->type != KeyPress) return GDK_FILTER_CONTINUE;
  unsigned st = e->xkey.state & (ControlMask | Mod1Mask | ShiftMask | Mod4Mask);
  if (st != (ControlMask | Mod1Mask)) return GDK_FILTER_CONTINUE;
  for (auto& b : g_binds) {
    if (b.code == e->xkey.keycode) {
      const char* a = b.action;
      g_idle_add([](gpointer d) -> gboolean { if (g_cb) g_cb(static_cast<const char*>(d)); return G_SOURCE_REMOVE; },
                 const_cast<char*>(a));
      return GDK_FILTER_REMOVE;
    }
  }
  return GDK_FILTER_CONTINUE;
}

}  // namespace
#endif

bool Shortcuts::install(Callback cb) {
#ifdef WR_HAVE_X11
  GdkDisplay* d = gdk_display_get_default();
  if (!GDK_IS_X11_DISPLAY(d)) return false;
  g_cb = std::move(cb);
  Display* xd = gdk_x11_display_get_xdisplay(d);
  Window root = DefaultRootWindow(xd);
  XErrorHandler old = XSetErrorHandler(on_x_error);
  const unsigned locks[] = {0, Mod2Mask, LockMask, Mod2Mask | LockMask};   // NumLock / CapsLock variants
  for (auto& b : g_binds) {
    b.code = XKeysymToKeycode(xd, b.sym);
    for (unsigned l : locks)
      XGrabKey(xd, b.code, ControlMask | Mod1Mask | l, root, False, GrabModeAsync, GrabModeAsync);
  }
  XSync(xd, False);
  XSetErrorHandler(old);
  if (g_grab_failed) return false;     // another program already owns one of the combos
  gdk_window_add_filter(gdk_get_default_root_window(), filter, nullptr);
  return true;
#else
  (void)cb;
  return false;
#endif
}

}  // namespace wr
