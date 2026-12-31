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
#include "blur_editor.h"
#include "laser_capture.h"
#include "laser_toolbar.h"
#include <memory>

namespace wr {

class MainWindow {
 public:
  explicit MainWindow(GtkApplication* app);
  ~MainWindow();
  void present();

  void start_recording();
  void toggle_pause();
  void stop_recording();
  void toggle_laser_mode();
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
  void update_click_card_ui();
  void update_zoom_card_ui();
  void update_laser_card_ui();
  void refresh_click_backend();
  void request_click_permission();
  void run_click_permission_helper();
  void request_remove_click_permission();
  void run_remove_click_permission_helper();
  void poll_click_backend();
  void poll_click_backend_removed();
  void show_click_permission_error(const std::string& detail);
  void show_remove_click_permission_error(const std::string& detail);
  void choose_region(bool for_screenshot);
  void add_live_blur_area();
  void refresh_live_blur_ui();
  void update_live_blur_controls();
  void screenshot(const Rect& logical_area, const std::string& prefetched_full = {});
  bool begin_zoom(const std::string& path, const ZoomLog& log);
  bool set_laser_mode(bool on);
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
  GtkWidget* live_blur_switch_ = nullptr;
  GtkWidget* live_blur_list_ = nullptr;
  GtkWidget* live_blur_add_btn_ = nullptr;
  GtkWidget* live_blur_clear_btn_ = nullptr;
  GtkWidget* live_blur_note_ = nullptr;
  std::vector<GtkWidget*> live_blur_remove_btns_;
  GtkWidget* mic_switch_ = nullptr;
  GtkWidget* sys_switch_ = nullptr;
  GtkWidget* mic_mute_ = nullptr;
  GtkWidget* sys_mute_ = nullptr;
  GtkWidget* shot_full_ = nullptr;
  GtkWidget* shot_region_ = nullptr;
  GtkWidget* mic_combo_ = nullptr;
  GtkWidget* sys_combo_ = nullptr;
  GtkWidget* click_switch_ = nullptr;
  GtkWidget* click_note_ = nullptr;
  GtkWidget* click_grant_ = nullptr;
  GtkWidget* click_remove_ = nullptr;
  GtkWidget* zoom_switch_ = nullptr;
  GtkWidget* zoom_note_ = nullptr;
  GtkWidget* laser_switch_ = nullptr;
  GtkWidget* laser_permanent_switch_ = nullptr;
  GtkWidget* laser_duration_spin_ = nullptr;
  GtkWidget* laser_width_spin_ = nullptr;
  GtkWidget* laser_note_ = nullptr;
  std::vector<AudioDevice> mic_devs_, sys_devs_;
  bool audio_ok_ = false;
  Rect region_;
  int region_monitor_ = 0;
  std::vector<int> scales_;

  Config cfg_;
  Recorder recorder_;
  ZoomTracker zoom_tracker_;
  EvdevClickWatcher evdev_clicks_;
  LaserCapture laser_capture_;
  LaserToolbar laser_toolbar_;
  ZoomExporter zoom_export_;
  std::vector<Rect> monitors_;
  guint tick_id_ = 0;
  std::unique_ptr<Tray> tray_;
  Shortcuts shortcuts_;
  CameraOverlay camera_;
  BorderDesigner border_;
  BlurEditor blur_editor_;
  double content_scale_ = 1.0; 
  bool quit_after_ = false;
  bool region_pending_ = false;
  bool click_backend_ok_ = true;
  int click_check_tries_ = 0;
  Rect laser_area_;
  bool laser_recording_enabled_ = false;
  bool laser_mode_ = false;
  bool laser_resume_after_rec_pause_ = false;
};

}  // namespace wr