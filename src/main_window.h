#pragma once
#include <gtk/gtk.h>
#include <string>
#include <vector>
#include "config.h"
#include "recorder.h"
#include "audio.h"
#include "shortcuts.h"
#include "tray.h"
#include "zoom_tracker.h"
#include "evdev_click.h"
#include "zoom_export.h"
#include "camera.h"
#include "border.h"
#include <memory>

namespace wr {

class MainWindow {
 public:
  explicit MainWindow(GtkApplication* app);
  void present();

  void start_recording();
  void toggle_pause();
  void stop_recording();
  void quit_app();
  void screenshot_full() { screenshot(Rect{}); }
  void screenshot_region() { choose_region(true); }
  RecState rec_state() const { return recorder_.state(); }

 private:
  void build_ui();
  GtkWidget* build_record_page();
  GtkWidget* build_library_page();
  GtkWidget* build_settings_page();
  void refresh_ui();
  void refresh_library();
  void refresh_displays();
  void set_status(const std::string& text, bool error = false);
  void apply_css();
  void refresh_audio_devices();
  void choose_region(bool for_screenshot);
  void screenshot(const Rect& logical_area);
  bool begin_zoom(const std::string& path, const ZoomLog& log);
  Rect to_capture(const Rect& logical, int scale) const;
  int selected_monitor() const;
  void update_region_label();
  std::string next_output_path(const char* ext) const;
  bool tick();

  GtkApplication* app_;
  GtkWidget* win_ = nullptr;
  GtkWidget* stack_ = nullptr;
  GtkWidget* dot_ = nullptr;
  GtkWidget* status_ = nullptr;
  GtkWidget* timer_ = nullptr;
  GtkWidget* display_combo_ = nullptr;
  GtkWidget* start_btn_ = nullptr;
  GtkWidget* pause_btn_ = nullptr;
  GtkWidget* stop_btn_ = nullptr;
  GtkWidget* library_list_ = nullptr;
  GtkWidget* hint_ = nullptr;
  GtkWidget* area_full_ = nullptr;
  GtkWidget* area_region_ = nullptr;
  GtkWidget* region_btn_ = nullptr;
  GtkWidget* region_label_ = nullptr;
  GtkWidget* mic_switch_ = nullptr;
  GtkWidget* sys_switch_ = nullptr;
  GtkWidget* mic_mute_ = nullptr;
  GtkWidget* sys_mute_ = nullptr;
  GtkWidget* shot_full_ = nullptr;
  GtkWidget* shot_region_ = nullptr;
  GtkWidget* mic_combo_ = nullptr;
  GtkWidget* sys_combo_ = nullptr;
  std::vector<AudioDevice> mic_devs_, sys_devs_;
  bool audio_ok_ = false;
  Rect region_;
  int region_monitor_ = 0;
  std::vector<int> scales_;

  Config cfg_;
  Recorder recorder_;
  ZoomTracker zoom_tracker_;
  EvdevClickWatcher evdev_clicks_;
  ZoomExporter zoom_export_;
  std::vector<Rect> monitors_;
  guint tick_id_ = 0;
  std::unique_ptr<Tray> tray_;
  Shortcuts shortcuts_;
  CameraOverlay camera_;
  BorderDesigner border_;
  double content_scale_ = 1.0; 
  bool quit_after_ = false;
  bool click_backend_ok_ = true;
};

}  // namespace wr