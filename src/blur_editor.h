#pragma once
#include <gtk/gtk.h>
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include "blur_export.h"
#include "blur_rule.h"

namespace wr {

// The "Blur" tab: load any recorded video, scrub to pick frames, add one or
// more blur timings (each with its own start/end time and dragged box) and
// export a blurred copy.
class BlurEditor {
 public:
  BlurEditor() = default;
  ~BlurEditor();

  GtkWidget* build_page(std::function<std::string()> default_dir,
                        std::function<int()> quality);
  bool busy() const { return exporter_.busy(); }
  void tick();

  std::function<void()> on_changed;

 private:
  struct Timing {
    double start_s = 0.0;
    double end_s = 1.0;
    double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
    bool has_area = false;
  };

  static gboolean preview_bus_cb(GstBus*, GstMessage* msg, gpointer self);
  static GstFlowReturn preview_new_sample(GstAppSink* sink, gpointer self);
  static GstFlowReturn preview_new_preroll(GstAppSink* sink, gpointer self);
  static gboolean redraw_idle_cb(gpointer self);
  static gboolean on_preview_draw(GtkWidget* w, cairo_t* cr, gpointer self);
  static gboolean on_preview_press(GtkWidget* w, GdkEventButton* e, gpointer self);
  static gboolean on_preview_motion(GtkWidget* w, GdkEventMotion* e, gpointer self);
  static gboolean on_preview_release(GtkWidget* w, GdkEventButton* e, gpointer self);
  static gboolean on_seek_changed(GtkRange* r, gpointer self);
  static gboolean seek_debounce_cb(gpointer self);
  static gboolean playback_tick_cb(gpointer self);

  void choose_video();
  bool load_video(const std::string& path, std::string& err);
  void teardown_preview();
  void process_sample(GstSample* sample);
  void apply_duration_ui();
  void update_video_info();
  void update_preview_labels();
  void refresh_timings_ui();
  void update_controls_state();
  void add_rule_from_drag();
  void apply_blur();
  void finish_export(bool ok, const std::string& output, const std::string& err);
  void schedule_seek(double t);
  void perform_seek();
  void toggle_preview_playback();
  void pause_preview();

  void add_timing();
  void remove_timing(int index);
  void select_timing(int index);
  void update_timing_fields();
  void on_time_fields_changed();
  void clear_active_area();
  bool collect_rules(std::vector<BlurRule>& out, std::string& err) const;
  double default_end_seconds() const;

  bool preview_rect(int W, int H, double& dx, double& dy, double& dw, double& dh) const;
  void preview_to_norm(double x, double y, double W, double H, double& nx, double& ny) const;
  double read_time_fields(GtkWidget* h, GtkWidget* m, GtkWidget* s, GtkWidget* ms,
                          GtkWidget* us) const;
  void set_time_fields(GtkWidget* h, GtkWidget* m, GtkWidget* s, GtkWidget* ms, GtkWidget* us,
                       double total) const;
  bool read_active_time_range(double& start_s, double& end_s, std::string& err) const;
  std::string format_time(double seconds) const;
  void set_status(const std::string& text, bool error = false);

  std::function<std::string()> default_dir_;
  std::function<int()> quality_;

  GtkWidget* page_ = nullptr;
  GtkWidget* choose_btn_ = nullptr;
  GtkWidget* file_label_ = nullptr;
  GtkWidget* info_label_ = nullptr;
  GtkWidget* preview_ = nullptr;
  GtkWidget* play_btn_ = nullptr;
  GtkWidget* start_h_ = nullptr;
  GtkWidget* start_m_ = nullptr;
  GtkWidget* start_s_ = nullptr;
  GtkWidget* start_ms_ = nullptr;
  GtkWidget* start_us_ = nullptr;
  GtkWidget* end_h_ = nullptr;
  GtkWidget* end_m_ = nullptr;
  GtkWidget* end_s_ = nullptr;
  GtkWidget* end_ms_ = nullptr;
  GtkWidget* end_us_ = nullptr;
  GtkWidget* seek_scale_ = nullptr;
  GtkWidget* seek_label_ = nullptr;
  GtkWidget* timings_box_ = nullptr;
  GtkWidget* add_timing_btn_ = nullptr;
  GtkWidget* clear_btn_ = nullptr;
  GtkWidget* apply_btn_ = nullptr;
  GtkWidget* progress_ = nullptr;
  GtkWidget* status_label_ = nullptr;

  GstElement* playbin_ = nullptr;
  guint preview_bus_watch_ = 0;
  guint seek_debounce_id_ = 0;
  guint play_timer_ = 0;
  bool playing_ = false;
  double seek_target_ = -1.0;
  std::string video_path_;
  double duration_ = 0.0;
  bool duration_ready_ = false;
  double preview_time_ = 0.0;
  bool syncing_ui_ = false;
  bool updating_timing_ui_ = false;

  mutable std::mutex frame_mu_;
  std::vector<uint8_t> frame_;
  int frame_w_ = 0, frame_h_ = 0;
  bool have_frame_ = false;
  std::atomic<bool> redraw_queued_{false};
  std::atomic<gint64> frame_pts_ns_{-1};

  bool dragging_ = false;
  double drag_x0_ = 0, drag_y0_ = 0, drag_x1_ = 0, drag_y1_ = 0;

  std::vector<Timing> timings_;
  int active_timing_ = -1;
  BlurExporter exporter_;
};

}  // namespace wr
