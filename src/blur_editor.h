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

// The "Blur" tab: load any recorded video, scrub/play with a live blur
// preview, mark one or more blur boxes with their own time ranges, and save a
// blurred copy. The original video is never modified.
class BlurEditor {
 public:
  BlurEditor() = default;
  ~BlurEditor();

  GtkWidget* build_page(std::function<std::string()> default_dir,
                        std::function<int()> quality);
  bool busy() const { return exporter_.busy(); }
  void tick();
  // Load a video from another tab (e.g. the Recent list) without a dialog.
  void open_video(const std::string& path);

  std::function<void()> on_changed;

 private:
  struct Timing {
    double start_s = 0.0;
    double end_s = 1.0;
    double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
    bool has_area = false;
    bool start_ok = true;
    bool end_ok = true;
  };

  static gboolean preview_bus_cb(GstBus*, GstMessage* msg, gpointer self);
  static GstFlowReturn preview_new_sample(GstAppSink* sink, gpointer self);
  static GstFlowReturn preview_new_preroll(GstAppSink* sink, gpointer self);
  static gboolean redraw_idle_cb(gpointer self);
  static gboolean on_preview_draw(GtkWidget* w, cairo_t* cr, gpointer self);
  static gboolean on_preview_press(GtkWidget* w, GdkEventButton* e, gpointer self);
  static gboolean on_preview_motion(GtkWidget* w, GdkEventMotion* e, gpointer self);
  static gboolean on_preview_release(GtkWidget* w, GdkEventButton* e, gpointer self);
  static gboolean on_timeline_draw(GtkWidget* w, cairo_t* cr, gpointer self);
  static gboolean on_timeline_press(GtkWidget* w, GdkEventButton* e, gpointer self);
  static gboolean on_timeline_motion(GtkWidget* w, GdkEventMotion* e, gpointer self);
  static gboolean on_timeline_release(GtkWidget* w, GdkEventButton* e, gpointer self);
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
  void update_readiness();
  void refresh_timings_ui();
  void update_timing_selection_ui();
  void update_controls_state();
  void add_rule_from_drag();
  void apply_blur();
  void finish_export(bool ok, const std::string& output, const std::string& err,
                     const std::vector<uint64_t>& frames_blurred);
  void schedule_seek(double t);
  void timeline_seek_to(double x);
  void timeline_drag_range_to(double x);
  double timeline_x_to_time(double x) const;
  double timeline_time_to_x(double t, double W) const;
  bool current_range(double& start_s, double& end_s) const;
  void set_current_range(double start_s, double end_s, bool start_ok, bool end_ok);
  void put_range();
  void perform_seek();
  void toggle_preview_playback();
  void pause_preview();

  void add_timing();
  void remove_timing(int index);
  void select_timing(int index);
  void update_timing_fields();
  void on_time_entries_changed();
  void set_time_from_playhead(bool start);
  void apply_full_range();
  void clear_active_area();
  bool validate_range_values(double start_s, double end_s, bool start_ok, bool end_ok,
                             const std::string& name, std::string& err) const;
  bool validate_timing(size_t index, std::string& err) const;
  bool validate_draft(std::string& err) const;
  bool editing_range_pending() const;
  bool collect_rules(std::vector<BlurRule>& out, std::string& err) const;
  double default_end_seconds() const;

  bool parse_time_text(const std::string& text, double& out) const;
  void set_time_entry(GtkWidget* entry, double total) const;
  bool preview_rect(int W, int H, double& dx, double& dy, double& dw, double& dh) const;
  void preview_to_norm(double x, double y, double W, double H, double& nx, double& ny) const;
  std::string format_time(double seconds) const;
  void set_status(const std::string& text, bool error = false);

  std::function<std::string()> default_dir_;
  std::function<int()> quality_;

  GtkWidget* page_ = nullptr;
  GtkWidget* choose_btn_ = nullptr;
  GtkWidget* file_label_ = nullptr;
  GtkWidget* info_label_ = nullptr;
  GtkWidget* preview_ = nullptr;
  GtkWidget* preview_toggle_ = nullptr;
  GtkWidget* play_btn_ = nullptr;
  GtkWidget* moment_label_ = nullptr;
  GtkWidget* start_entry_ = nullptr;
  GtkWidget* end_entry_ = nullptr;
  GtkWidget* set_start_btn_ = nullptr;
  GtkWidget* set_end_btn_ = nullptr;
  GtkWidget* full_range_btn_ = nullptr;
  GtkWidget* seek_scale_ = nullptr;
  GtkWidget* seek_label_ = nullptr;
  GtkWidget* timeline_ = nullptr;
  GtkWidget* put_btn_ = nullptr;
  GtkWidget* timings_box_ = nullptr;
  GtkWidget* add_timing_btn_ = nullptr;
  GtkWidget* clear_btn_ = nullptr;
  GtkWidget* readiness_label_ = nullptr;
  GtkWidget* apply_btn_ = nullptr;
  GtkWidget* progress_ = nullptr;
  GtkWidget* status_label_ = nullptr;

  GstElement* playbin_ = nullptr;
  guint preview_bus_watch_ = 0;
  guint seek_debounce_id_ = 0;
  guint play_timer_ = 0;
  bool playing_ = false;
  bool show_blur_preview_ = true;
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
  std::atomic<guint> redraw_idle_id_{0};
  std::atomic<gint64> frame_pts_ns_{-1};

  bool dragging_ = false;
  bool timeline_dragging_ = false;
  int timeline_drag_mode_ = 0;  // 0 = playhead, 1 = start handle, 2 = end handle
  double drag_x0_ = 0, drag_y0_ = 0, drag_x1_ = 0, drag_y1_ = 0;

  // Range selector state shown as two circles + a line under the video.
  bool range_visible_ = false;
  bool composing_ = false;  // pending new timing not yet added with Put
  double draft_start_ = 0.0, draft_end_ = 0.0;
  bool draft_start_ok_ = true, draft_end_ok_ = true;
  // Blur box for the draft range; can be dragged on the preview before or after Put.
  bool draft_has_area_ = false;
  double draft_x_ = 0.0, draft_y_ = 0.0, draft_w_ = 0.0, draft_h_ = 0.0;

  std::vector<Timing> timings_;
  int active_timing_ = -1;
  BlurExporter exporter_;
};

}  // namespace wr
