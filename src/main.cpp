#include <gtk/gtk.h>
#include <gst/gst.h>
#include <string>
#include "main_window.h"

namespace {

wr::MainWindow* g_window = nullptr;
std::string g_pending;   // action requested on the command line of the first instance

wr::MainWindow* window(GApplication* app) {
  if (!g_window) g_window = new wr::MainWindow(GTK_APPLICATION(app));
  return g_window;
}

void run_action(GApplication* app, const std::string& name) {
  wr::MainWindow* w = window(app);
  if (name == "start") w->start_recording();
  else if (name == "pause-toggle") w->toggle_pause();
  else if (name == "stop") w->stop_recording();
  else if (name == "laser-toggle") w->toggle_laser_mode();
  else if (name == "screenshot") w->screenshot_full();
  else if (name == "screenshot-region") w->screenshot_region();
  else if (name == "quit") w->quit_app();
  else if (name == "show") w->present();
}

void on_activate(GApplication* app, gpointer) {
  window(app)->present();
  if (!g_pending.empty()) { run_action(app, g_pending); g_pending.clear(); }
}

void on_action(GSimpleAction* a, GVariant*, gpointer app) {
  run_action(G_APPLICATION(app), g_action_get_name(G_ACTION(a)));
}

void on_startup(GApplication* app, gpointer) {
  for (const char* n : {"start", "pause-toggle", "stop", "laser-toggle", "show", "screenshot", "screenshot-region", "quit"}) {
    GSimpleAction* a = g_simple_action_new(n, nullptr);
    g_signal_connect(a, "activate", G_CALLBACK(on_action), app);
    g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(a));
    g_object_unref(a);
  }
}

gint on_local_options(GApplication* app, GVariantDict* opts, gpointer) {
  const char* names[] = {"start", "pause-toggle", "stop", "laser-toggle", "screenshot", "screenshot-region", "show", "quit"};
  for (const char* n : names) {
    if (!g_variant_dict_contains(opts, n)) continue;
    g_application_register(app, nullptr, nullptr);
    if (g_application_get_is_remote(app)) {
      g_action_group_activate_action(G_ACTION_GROUP(app), n, nullptr);
      return 0;                       // handled by the running instance
    }
    g_pending = n;                    // we are the first instance: run once the window exists
    return -1;
  }
  return -1;
}

}  // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  GtkApplication* app = gtk_application_new("org.wikirecord.WikiRecord", G_APPLICATION_DEFAULT_FLAGS);
  g_application_add_main_option(G_APPLICATION(app), "start", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                "Start a full-screen recording", nullptr);
  g_application_add_main_option(G_APPLICATION(app), "pause-toggle", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                "Pause or resume the current recording", nullptr);
  g_application_add_main_option(G_APPLICATION(app), "stop", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                "Stop the current recording", nullptr);
  g_application_add_main_option(G_APPLICATION(app), "laser-toggle", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                "Toggle click-blocking laser drawing mode while recording", nullptr);
  g_application_add_main_option(G_APPLICATION(app), "screenshot", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                "Take a full-screen screenshot", nullptr);
  g_application_add_main_option(G_APPLICATION(app), "screenshot-region", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                "Select a region and take a screenshot", nullptr);
  g_application_add_main_option(G_APPLICATION(app), "show", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                "Show the recording controls", nullptr);
  g_application_add_main_option(G_APPLICATION(app), "quit", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                "Quit the running instance (finishes an active recording first)", nullptr);
  g_signal_connect(app, "startup", G_CALLBACK(on_startup), nullptr);
  g_signal_connect(app, "activate", G_CALLBACK(on_activate), nullptr);
  g_signal_connect(app, "handle-local-options", G_CALLBACK(on_local_options), nullptr);
  int rc = g_application_run(G_APPLICATION(app), argc, argv);
  g_object_unref(app);
  return rc;
}
