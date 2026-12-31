#include "tray.h"
#include <gtk/gtk.h>
#ifdef WR_HAVE_APPINDICATOR
#include <libayatana-appindicator/app-indicator.h>
#endif

namespace wr {

#ifdef WR_HAVE_APPINDICATOR
namespace {
struct Entry { const char* label; const char* action; };
const Entry kEntries[] = {{"Show Wiki-Record", "show"},
                          {"Start recording", "start"},
                          {"Pause / Resume", "pause-toggle"},
                          {"Stop recording", "stop"},
                          {"Laser mode", "laser-toggle"},
                          {"Screenshot…", "screenshot-region"},
                          {"Quit", "quit"}};
}
#endif

Tray::Tray() {
#ifdef WR_HAVE_APPINDICATOR
  AppIndicator* ind = app_indicator_new("wiki-record", "wiki-record", APP_INDICATOR_CATEGORY_APPLICATION_STATUS);
  if (!ind) return;
  GtkWidget* menu = gtk_menu_new();
  int n = 0;
  for (const auto& e : kEntries) {
    GtkWidget* it = gtk_menu_item_new_with_label(e.label);
    g_object_set_data(G_OBJECT(it), "action", const_cast<char*>(e.action));
    g_signal_connect(it, "activate", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
      auto* self = static_cast<Tray*>(d);
      if (self->on_action) self->on_action(static_cast<const char*>(g_object_get_data(G_OBJECT(w), "action")));
    }), this);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    if (n >= 0 && n < 7) items_[n] = it;
    if (n == 3) gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    ++n;
  }
  gtk_widget_show_all(menu);
  app_indicator_set_menu(ind, GTK_MENU(menu));
  app_indicator_set_status(ind, APP_INDICATOR_STATUS_ACTIVE);
  app_indicator_set_title(ind, "Wiki-Record");
  indicator_ = ind;
  available_ = true;
  set_state(RecState::Idle);
#endif
}

void Tray::set_state(RecState s) {
#ifdef WR_HAVE_APPINDICATOR
  if (!available_) return;
  bool idle = s == RecState::Idle, live = s == RecState::Recording || s == RecState::Paused;
  gtk_widget_set_sensitive(GTK_WIDGET(items_[1]), idle);
  gtk_widget_set_sensitive(GTK_WIDGET(items_[2]), live);
  gtk_widget_set_sensitive(GTK_WIDGET(items_[3]), live);
  gtk_widget_set_sensitive(GTK_WIDGET(items_[4]), s == RecState::Recording);
  gtk_menu_item_set_label(GTK_MENU_ITEM(items_[2]), s == RecState::Paused ? "Resume" : "Pause");
  set_laser_active(laser_active_ && s == RecState::Recording);
#else
  (void)s;
#endif
}

void Tray::set_laser_active(bool on) {
#ifdef WR_HAVE_APPINDICATOR
  laser_active_ = on;
  if (!available_ || !items_[4]) return;
  gtk_menu_item_set_label(GTK_MENU_ITEM(items_[4]),
                          on ? "Laser mode: ON (Esc exits)" : "Laser mode");
#else
  (void)on;
#endif
}

}  // namespace wr
