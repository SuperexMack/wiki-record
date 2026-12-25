#include "blur_editor.h"
#include "privacy_blur.h"
#include <cairo.h>
#include <gst/video/video.h>
#include <glib/gstdio.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

namespace wr {
namespace {

void add_class(GtkWidget* w, const char* cls) {
  gtk_style_context_add_class(gtk_widget_get_style_context(w), cls);
}

GtkWidget* muted_label(const char* text) {
  GtkWidget* l = gtk_label_new(text);
  add_class(l, "muted");
  gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
  return l;
}

GtkWidget* make_time_fields(GtkWidget** h, GtkWidget** m, GtkWidget** s, GtkWidget** ms,
                           GtkWidget** us) {
  GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  auto spin = [](double lo, double hi, bool wrap, int width) {
    GtkWidget* w = gtk_spin_button_new_with_range(lo, hi, 1);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(w), TRUE);
    gtk_spin_button_set_wrap(GTK_SPIN_BUTTON(w), wrap);
    gtk_entry_set_width_chars(GTK_ENTRY(w), width);
    gtk_entry_set_max_width_chars(GTK_ENTRY(w), width);
    gtk_widget_set_size_request(w, width == 2 ? 48 : 44, -1);
    return w;
  };
  *h = spin(0, 99, false, 2);
  *m = spin(0, 59, true, 2);
  *s = spin(0, 59, true, 2);
  *ms = spin(0, 999, true, 3);
  *us = spin(0, 999, true, 3);
  gtk_widget_set_tooltip_text(*h, "Hours");
  gtk_widget_set_tooltip_text(*m, "Minutes");
  gtk_widget_set_tooltip_text(*s, "Seconds");
  gtk_widget_set_tooltip_text(*ms, "Milliseconds (0–999)");
  gtk_widget_set_tooltip_text(*us, "Microseconds (0–999)");
  gtk_box_pack_start(GTK_BOX(box), *h, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), gtk_label_new(":"), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), *m, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), gtk_label_new(":"), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), *s, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), gtk_label_new("."), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), *ms, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), *us, FALSE, FALSE, 0);
  return box;
}

}  // namespace

BlurEditor::~BlurEditor() {
  teardown_preview();
}

void BlurEditor::teardown_preview() {
  if (play_timer_) {
    g_source_remove(play_timer_);
    play_timer_ = 0;
  }
  playing_ = false;
  if (seek_debounce_id_) {
    g_source_remove(seek_debounce_id_);
    seek_debounce_id_ = 0;
  }
  if (preview_bus_watch_) {
    g_source_remove(preview_bus_watch_);
    preview_bus_watch_ = 0;
  }
  if (playbin_) {
    gst_element_set_state(playbin_, GST_STATE_NULL);
    gst_object_unref(playbin_);
    playbin_ = nullptr;
  }
  {
    std::lock_guard<std::mutex> lk(frame_mu_);
    frame_.clear();
    frame_w_ = frame_h_ = 0;
    have_frame_ = false;
  }
  frame_pts_ns_.store(-1);
  duration_ = 0.0;
  duration_ready_ = false;
  dragging_ = false;
}

GtkWidget* BlurEditor::build_page(std::function<std::string()> default_dir,
                                  std::function<int()> quality) {
  default_dir_ = std::move(default_dir);
  quality_ = std::move(quality);

  page_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_container_set_border_width(GTK_CONTAINER(page_), 20);

  GtkWidget* vcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  add_class(vcard, "card");
  gtk_box_pack_start(GTK_BOX(vcard), muted_label("VIDEO TO BLUR"), FALSE, FALSE, 0);
  choose_btn_ = gtk_button_new_with_label("Choose video…");
  add_class(choose_btn_, "primary");
  file_label_ = muted_label("No video selected");
  gtk_label_set_ellipsize(GTK_LABEL(file_label_), PANGO_ELLIPSIZE_MIDDLE);
  gtk_widget_set_hexpand(file_label_, TRUE);
  GtkWidget* frow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_box_pack_start(GTK_BOX(frow), file_label_, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(frow), choose_btn_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(vcard), frow, FALSE, FALSE, 0);
  info_label_ = muted_label("Pick any video from your recordings folder or anywhere else on disk.");
  gtk_label_set_line_wrap(GTK_LABEL(info_label_), TRUE);
  gtk_box_pack_start(GTK_BOX(vcard), info_label_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(page_), vcard, FALSE, FALSE, 0);

  preview_ = gtk_drawing_area_new();
  gtk_widget_set_size_request(preview_, 520, 292);
  gtk_widget_set_halign(preview_, GTK_ALIGN_CENTER);
  gtk_widget_add_events(preview_, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                     GDK_POINTER_MOTION_MASK);
  g_signal_connect(preview_, "draw", G_CALLBACK(on_preview_draw), this);
  g_signal_connect(preview_, "button-press-event", G_CALLBACK(on_preview_press), this);
  g_signal_connect(preview_, "button-release-event", G_CALLBACK(on_preview_release), this);
  g_signal_connect(preview_, "motion-notify-event", G_CALLBACK(on_preview_motion), this);
  gtk_box_pack_start(GTK_BOX(page_), preview_, FALSE, FALSE, 0);

  GtkWidget* prow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  play_btn_ = gtk_button_new_with_label("▶ Play preview");
  gtk_widget_set_sensitive(play_btn_, FALSE);
  g_signal_connect(play_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->toggle_preview_playback();
  }), this);
  GtkWidget* pnote = muted_label("Play the video to check your blur boxes before exporting.");
  gtk_label_set_line_wrap(GTK_LABEL(pnote), FALSE);
  gtk_label_set_ellipsize(GTK_LABEL(pnote), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(pnote, TRUE);
  gtk_box_pack_start(GTK_BOX(prow), play_btn_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(prow), pnote, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(page_), prow, FALSE, FALSE, 0);

  GtkWidget* tcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  add_class(tcard, "card");
  gtk_box_pack_start(GTK_BOX(tcard), muted_label("BLUR TIMINGS"), FALSE, FALSE, 0);
  GtkWidget* thinfo = muted_label(
      "Each timing has its own start/end time (precision: milliseconds and "
      "microseconds) and blur box. Set the times, then drag a box on the "
      "preview. Use “Add more timing” to blur other places at different times.");
  gtk_label_set_line_wrap(GTK_LABEL(thinfo), TRUE);
  gtk_box_pack_start(GTK_BOX(tcard), thinfo, FALSE, FALSE, 0);

  GtkWidget* grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
  GtkWidget* srow = make_time_fields(&start_h_, &start_m_, &start_s_, &start_ms_, &start_us_);
  GtkWidget* erow = make_time_fields(&end_h_, &end_m_, &end_s_, &end_ms_, &end_us_);
  GtkWidget* sl = gtk_label_new("Start (H : M : S . ms µs)");
  GtkWidget* el = gtk_label_new("End (H : M : S . ms µs)");
  gtk_label_set_xalign(GTK_LABEL(sl), 0);
  gtk_label_set_xalign(GTK_LABEL(el), 0);
  gtk_grid_attach(GTK_GRID(grid), sl, 0, 0, 1, 1);
  gtk_grid_attach(GTK_GRID(grid), srow, 1, 0, 1, 1);
  gtk_grid_attach(GTK_GRID(grid), el, 0, 1, 1, 1);
  gtk_grid_attach(GTK_GRID(grid), erow, 1, 1, 1, 1);
  gtk_box_pack_start(GTK_BOX(tcard), grid, FALSE, FALSE, 0);

  for (GtkWidget* spin : {start_h_, start_m_, start_s_, start_ms_, start_us_, end_h_, end_m_,
                          end_s_, end_ms_, end_us_}) {
    g_signal_connect(spin, "value-changed", G_CALLBACK(+[](GtkSpinButton*, gpointer d) {
      static_cast<BlurEditor*>(d)->on_time_fields_changed();
    }), this);
    // Scrolling the page must not accidentally change a time value.
    g_signal_connect(spin, "scroll-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer) {
      return TRUE;
    }), nullptr);
  }

  GtkWidget* seek_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget* seek_lbl = gtk_label_new("Preview at");
  gtk_label_set_xalign(GTK_LABEL(seek_lbl), 0);
  seek_scale_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, 1);
  gtk_scale_set_draw_value(GTK_SCALE(seek_scale_), FALSE);
  gtk_widget_set_hexpand(seek_scale_, TRUE);
  seek_label_ = gtk_label_new("00:00:00");
  gtk_box_pack_start(GTK_BOX(seek_row), seek_lbl, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(seek_row), seek_scale_, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(seek_row), seek_label_, FALSE, FALSE, 0);
  g_signal_connect(seek_scale_, "value-changed", G_CALLBACK(on_seek_changed), this);
  gtk_box_pack_start(GTK_BOX(tcard), seek_row, FALSE, FALSE, 0);
  gtk_widget_set_sensitive(seek_scale_, FALSE);

  gtk_box_pack_start(GTK_BOX(tcard), muted_label("ADDED TIMINGS"), FALSE, FALSE, 0);
  timings_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
  GtkWidget* timings_scroll = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(timings_scroll), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(timings_scroll, -1, 110);
  gtk_container_add(GTK_CONTAINER(timings_scroll), timings_box_);
  gtk_box_pack_start(GTK_BOX(tcard), timings_scroll, FALSE, FALSE, 0);

  GtkWidget* tbtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  add_timing_btn_ = gtk_button_new_with_label("+ Add more timing");
  add_class(add_timing_btn_, "primary");
  clear_btn_ = gtk_button_new_with_label("Clear area");
  gtk_box_pack_start(GTK_BOX(tbtns), add_timing_btn_, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(tbtns), clear_btn_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(tcard), tbtns, FALSE, FALSE, 0);
  gtk_widget_set_sensitive(add_timing_btn_, FALSE);
  gtk_widget_set_sensitive(clear_btn_, FALSE);
  g_signal_connect(add_timing_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->add_timing();
  }), this);
  g_signal_connect(clear_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->clear_active_area();
  }), this);
  gtk_box_pack_start(GTK_BOX(page_), tcard, FALSE, FALSE, 0);

  apply_btn_ = gtk_button_new_with_label("Start blur & save");
  add_class(apply_btn_, "primary");
  gtk_widget_set_sensitive(apply_btn_, FALSE);
  g_signal_connect(apply_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->apply_blur();
  }), this);
  gtk_box_pack_start(GTK_BOX(page_), apply_btn_, FALSE, FALSE, 0);

  progress_ = gtk_progress_bar_new();
  gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress_), TRUE);
  gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), "Ready");
  gtk_box_pack_start(GTK_BOX(page_), progress_, FALSE, FALSE, 0);

  status_label_ = muted_label("");
  gtk_label_set_line_wrap(GTK_LABEL(status_label_), TRUE);
  gtk_box_pack_start(GTK_BOX(page_), status_label_, FALSE, FALSE, 0);

  g_signal_connect(choose_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->choose_video();
  }), this);

  update_controls_state();
  update_timing_fields();
  refresh_timings_ui();
  update_preview_labels();
  set_status("Choose a video to blur.");

  GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(scroll), page_);
  return scroll;
}

void BlurEditor::set_status(const std::string& text, bool error) {
  if (!status_label_) return;
  gtk_label_set_text(GTK_LABEL(status_label_), text.c_str());
  GtkStyleContext* c = gtk_widget_get_style_context(status_label_);
  if (error) {
    gtk_style_context_add_class(c, "error");
    gtk_style_context_remove_class(c, "muted");
  } else {
    gtk_style_context_remove_class(c, "error");
    gtk_style_context_add_class(c, "muted");
  }
}

std::string BlurEditor::format_time(double seconds) const {
  const long long total_us = std::max(0LL, (long long)std::llround(seconds * 1e6));
  const long long h = total_us / 3600000000LL;
  const long long rem = total_us % 3600000000LL;
  const long long m = rem / 60000000LL;
  const long long rem2 = rem % 60000000LL;
  const long long s = rem2 / 1000000LL;
  const long long frac = rem2 % 1000000LL;
  gchar* t = g_strdup_printf("%02lld:%02lld:%02lld.%06lld", h, m, s, frac);
  std::string out = t;
  g_free(t);
  return out;
}

double BlurEditor::read_time_fields(GtkWidget* h, GtkWidget* m, GtkWidget* s, GtkWidget* ms,
                                    GtkWidget* us) const {
  if (!h || !m || !s || !ms || !us) return 0.0;
  const long long total_us = (long long)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(h)) *
                                 3600000000LL +
                             (long long)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(m)) *
                                 60000000LL +
                             (long long)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(s)) *
                                 1000000LL +
                             (long long)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ms)) *
                                 1000LL +
                             (long long)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(us));
  return double(total_us) / 1e6;
}

void BlurEditor::set_time_fields(GtkWidget* h, GtkWidget* m, GtkWidget* s, GtkWidget* ms,
                                 GtkWidget* us, double total) const {
  if (!h || !m || !s || !ms || !us) return;
  const long long total_us = std::max(0LL, (long long)std::llround(total * 1e6));
  const long long hh = total_us / 3600000000LL;
  const long long rem = total_us % 3600000000LL;
  const long long mm = rem / 60000000LL;
  const long long rem2 = rem % 60000000LL;
  const long long ss = rem2 / 1000000LL;
  const long long frac = rem2 % 1000000LL;
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(h), double(std::min<long long>(hh, 99)));
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(m), double(mm));
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), double(ss));
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(ms), double(frac / 1000));
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(us), double(frac % 1000));
}

bool BlurEditor::read_active_time_range(double& start_s, double& end_s, std::string& err) const {
  if (duration_ <= 0) {
    err = "Video is still loading";
    return false;
  }
  start_s = read_time_fields(start_h_, start_m_, start_s_, start_ms_, start_us_);
  end_s = read_time_fields(end_h_, end_m_, end_s_, end_ms_, end_us_);
  if (end_s <= start_s + 1e-9) {
    err = "End time must be after start time";
    return false;
  }
  if (end_s > duration_ + 1e-3) {
    err = "End time is past the end of the video (" + format_time(duration_) + ")";
    return false;
  }
  return true;
}

double BlurEditor::default_end_seconds() const {
  return duration_ > 0.0 ? duration_ : 1.0;
}

void BlurEditor::update_timing_fields() {
  updating_timing_ui_ = true;
  if (active_timing_ >= 0 && active_timing_ < int(timings_.size())) {
    const Timing& t = timings_[active_timing_];
    set_time_fields(start_h_, start_m_, start_s_, start_ms_, start_us_, t.start_s);
    set_time_fields(end_h_, end_m_, end_s_, end_ms_, end_us_, t.end_s);
  } else {
    set_time_fields(start_h_, start_m_, start_s_, start_ms_, start_us_, 0.0);
    set_time_fields(end_h_, end_m_, end_s_, end_ms_, end_us_, 0.0);
  }
  updating_timing_ui_ = false;
}

void BlurEditor::on_time_fields_changed() {
  if (updating_timing_ui_) return;
  if (active_timing_ < 0 || active_timing_ >= int(timings_.size())) return;
  Timing& t = timings_[active_timing_];
  t.start_s = read_time_fields(start_h_, start_m_, start_s_, start_ms_, start_us_);
  t.end_s = read_time_fields(end_h_, end_m_, end_s_, end_ms_, end_us_);
  refresh_timings_ui();
  update_controls_state();
  gtk_widget_queue_draw(preview_);
}

void BlurEditor::add_timing() {
  if (!video_path_.empty() && duration_ > 0) {
    Timing t;
    t.start_s = 0.0;
    t.end_s = default_end_seconds();
    timings_.push_back(t);
    active_timing_ = int(timings_.size()) - 1;
    update_timing_fields();
    refresh_timings_ui();
    update_controls_state();
    if (preview_) gtk_widget_queue_draw(preview_);
    gchar* msg = g_strdup_printf(
        "Timing #%d added. Set its start/end time and drag a new box on the preview.",
        active_timing_ + 1);
    set_status(msg);
    g_free(msg);
  } else {
    set_status("Choose a video first", true);
  }
}

void BlurEditor::remove_timing(int index) {
  if (index < 0 || index >= int(timings_.size())) return;
  timings_.erase(timings_.begin() + index);
  if (timings_.empty()) {
    active_timing_ = -1;
  } else {
    active_timing_ = std::min(index, int(timings_.size()) - 1);
  }
  update_timing_fields();
  refresh_timings_ui();
  update_controls_state();
  if (preview_) gtk_widget_queue_draw(preview_);
  set_status("Removed timing");
}

void BlurEditor::select_timing(int index) {
  if (index < 0 || index >= int(timings_.size())) return;
  active_timing_ = index;
  update_timing_fields();
  update_controls_state();
  if (preview_) gtk_widget_queue_draw(preview_);
  gchar* msg = g_strdup_printf(
      "Editing timing #%d. Drag a new box on the preview to set or replace its blur area.",
      active_timing_ + 1);
  set_status(msg);
  g_free(msg);
}

void BlurEditor::clear_active_area() {
  if (active_timing_ < 0 || active_timing_ >= int(timings_.size())) return;
  timings_[active_timing_].has_area = false;
  refresh_timings_ui();
  update_controls_state();
  if (preview_) gtk_widget_queue_draw(preview_);
  gchar* msg = g_strdup_printf("Cleared blur area for timing #%d", active_timing_ + 1);
  set_status(msg);
  g_free(msg);
}

bool BlurEditor::collect_rules(std::vector<BlurRule>& out, std::string& err) const {
  out.clear();
  if (timings_.empty()) {
    err = "Add at least one timing and drag a blur box on the preview";
    return false;
  }
  if (duration_ <= 0) {
    err = "Video is still loading";
    return false;
  }
  for (size_t i = 0; i < timings_.size(); ++i) {
    const Timing& t = timings_[i];
    if (t.end_s <= t.start_s + 1e-9) {
      err = "Timing #" + std::to_string(i + 1) + ": end time must be after start time";
      return false;
    }
    if (t.end_s > duration_ + 1e-3) {
      err = "Timing #" + std::to_string(i + 1) + ": end time is past the end of the video (" +
            format_time(duration_) + ")";
      return false;
    }
    if (!t.has_area || t.w <= 0.0 || t.h <= 0.0) {
      err = "Timing #" + std::to_string(i + 1) +
            ": drag a box on the preview to choose its blur area";
      return false;
    }
    BlurRule rule;
    rule.x = t.x;
    rule.y = t.y;
    rule.w = t.w;
    rule.h = t.h;
    rule.start = t.start_s;
    rule.end = t.end_s;
    out.push_back(rule);
  }
  return true;
}

void BlurEditor::choose_video() {
  if (exporter_.busy()) return;
  GtkWidget* top = gtk_widget_get_toplevel(page_);
  GtkWindow* parent = (top && GTK_IS_WINDOW(top)) ? GTK_WINDOW(top) : nullptr;
  GtkWidget* dlg = gtk_file_chooser_dialog_new(
      "Choose a video to blur", parent, GTK_FILE_CHOOSER_ACTION_OPEN,
      "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
  GtkFileChooser* fc = GTK_FILE_CHOOSER(dlg);
  std::string dir = default_dir_ ? default_dir_() : "";
  if (!dir.empty() && g_file_test(dir.c_str(), G_FILE_TEST_IS_DIR))
    gtk_file_chooser_set_current_folder(fc, dir.c_str());
  else
    gtk_file_chooser_set_current_folder(fc, g_get_home_dir());

  GtkFileFilter* vf = gtk_file_filter_new();
  gtk_file_filter_set_name(vf, "Video files");
  for (const char* pat : {"*.mp4", "*.MP4", "*.mkv", "*.MKV", "*.webm", "*.WEBM", "*.mov",
                          "*.MOV", "*.avi", "*.m4v", "*.ts"})
    gtk_file_filter_add_pattern(vf, pat);
  gtk_file_chooser_add_filter(fc, vf);
  GtkFileFilter* af = gtk_file_filter_new();
  gtk_file_filter_set_name(af, "All files");
  gtk_file_filter_add_pattern(af, "*");
  gtk_file_chooser_add_filter(fc, af);

  std::string path;
  if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
    gchar* f = gtk_file_chooser_get_filename(fc);
    if (f) {
      path = f;
      g_free(f);
    }
  }
  gtk_widget_destroy(dlg);
  if (!path.empty()) {
    std::string err;
    if (!load_video(path, err)) set_status("Could not open video: " + err, true);
  }
}

bool BlurEditor::load_video(const std::string& path, std::string& err) {
  if (!g_file_test(path.c_str(), G_FILE_TEST_IS_REGULAR)) {
    err = "File not found";
    return false;
  }
  teardown_preview();
  video_path_ = path;
  timings_.clear();
  active_timing_ = -1;
  preview_time_ = 0.0;
  seek_target_ = -1.0;
  frame_pts_ns_.store(-1);
  duration_ = 0.0;
  duration_ready_ = false;
  dragging_ = false;

  gchar* base = g_path_get_basename(path.c_str());
  gtk_label_set_text(GTK_LABEL(file_label_), base ? base : path.c_str());
  g_free(base);
  gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress_), 0.0);
  gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), "Ready");
  set_status("Loading video…");
  update_timing_fields();
  refresh_timings_ui();
  update_controls_state();
  update_preview_labels();
  update_video_info();
  gtk_widget_queue_draw(preview_);

  if (!gst_is_initialized()) gst_init(nullptr, nullptr);
  playbin_ = gst_element_factory_make("playbin", "blurpreview");
  if (!playbin_) {
    err = "GStreamer playbin element is missing";
    return false;
  }

  GstElement* audio_sink = gst_element_factory_make("fakesink", nullptr);
  if (audio_sink) {
    g_object_set(audio_sink, "sync", FALSE, "async", FALSE, nullptr);
    g_object_set(playbin_, "audio-sink", audio_sink, nullptr);
    gst_object_unref(audio_sink);
  }

  GstElement* bin = gst_bin_new("preview-bin");
  GstElement* conv = gst_element_factory_make("videoconvert", nullptr);
  GstElement* filter = gst_element_factory_make("capsfilter", nullptr);
  GstElement* sink = gst_element_factory_make("appsink", nullptr);
  if (!bin || !conv || !filter || !sink) {
    err = "Missing GStreamer preview elements";
    if (bin) gst_object_unref(bin);
    if (conv) gst_object_unref(conv);
    if (filter) gst_object_unref(filter);
    if (sink) gst_object_unref(sink);
    teardown_preview();
    return false;
  }
  GstCaps* caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "BGRx", nullptr);
  g_object_set(filter, "caps", caps, nullptr);
  gst_caps_unref(caps);
  g_object_set(sink, "max-buffers", 2u, "drop", TRUE, "sync", TRUE, nullptr);
  gst_bin_add_many(GST_BIN(bin), conv, filter, sink, nullptr);
  gst_element_link_many(conv, filter, sink, nullptr);
  GstPad* conv_pad = gst_element_get_static_pad(conv, "sink");
  GstPad* ghost = gst_ghost_pad_new("sink", conv_pad);
  gst_pad_set_active(ghost, TRUE);
  gst_element_add_pad(bin, ghost);
  gst_object_unref(conv_pad);

  GstAppSinkCallbacks cbs = {};
  cbs.new_sample = preview_new_sample;
  cbs.new_preroll = preview_new_preroll;
  gst_app_sink_set_callbacks(GST_APP_SINK(sink), &cbs, this, nullptr);
  g_object_set(playbin_, "video-sink", bin, nullptr);
  gst_object_unref(bin);

  gchar* uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
  if (!uri) {
    err = "Invalid file path";
    teardown_preview();
    return false;
  }
  g_object_set(playbin_, "uri", uri, nullptr);
  g_free(uri);

  GstBus* bus = gst_element_get_bus(playbin_);
  preview_bus_watch_ = gst_bus_add_watch(bus, preview_bus_cb, this);
  gst_object_unref(bus);

  if (gst_element_set_state(playbin_, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE) {
    err = "Could not start the preview pipeline";
    teardown_preview();
    return false;
  }
  update_controls_state();
  return true;
}

GstFlowReturn BlurEditor::preview_new_sample(GstAppSink* sink, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  GstSample* sample = gst_app_sink_pull_sample(sink);
  if (sample) {
    ed->process_sample(sample);
    gst_sample_unref(sample);
  }
  return GST_FLOW_OK;
}

GstFlowReturn BlurEditor::preview_new_preroll(GstAppSink* sink, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  GstSample* sample = gst_app_sink_pull_preroll(sink);
  if (sample) {
    ed->process_sample(sample);
    gst_sample_unref(sample);
  }
  return GST_FLOW_OK;
}

void BlurEditor::process_sample(GstSample* sample) {
  if (!sample) return;
  GstCaps* caps = gst_sample_get_caps(sample);
  GstVideoInfo info;
  if (!caps || !gst_video_info_from_caps(&info, caps)) return;
  GstBuffer* buf = gst_sample_get_buffer(sample);
  if (!buf) return;
  if (GST_BUFFER_PTS_IS_VALID(buf)) frame_pts_ns_.store(GST_BUFFER_PTS(buf));
  GstVideoFrame vf;
  if (!gst_video_frame_map(&vf, &info, buf, GST_MAP_READ)) return;
  const int w = GST_VIDEO_INFO_WIDTH(&info);
  const int h = GST_VIDEO_INFO_HEIGHT(&info);
  if (w <= 0 || h <= 0) {
    gst_video_frame_unmap(&vf);
    return;
  }
  const int stride = GST_VIDEO_FRAME_PLANE_STRIDE(&vf, 0);
  const guint8* data = static_cast<const guint8*>(GST_VIDEO_FRAME_PLANE_DATA(&vf, 0));
  {
    std::lock_guard<std::mutex> lk(frame_mu_);
    frame_.resize(size_t(w) * size_t(h) * 4);
    for (int y = 0; y < h; ++y)
      std::memcpy(frame_.data() + size_t(y) * w * 4, data + size_t(y) * stride, size_t(w) * 4);
    frame_w_ = w;
    frame_h_ = h;
    have_frame_ = true;
  }
  gst_video_frame_unmap(&vf);

  bool expected = false;
  if (redraw_queued_.compare_exchange_strong(expected, true)) g_idle_add(redraw_idle_cb, this);
}

gboolean BlurEditor::redraw_idle_cb(gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  ed->redraw_queued_ = false;
  ed->update_video_info();
  ed->update_preview_labels();
  if (ed->preview_) gtk_widget_queue_draw(ed->preview_);
  return G_SOURCE_REMOVE;
}

gboolean BlurEditor::preview_bus_cb(GstBus*, GstMessage* msg, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_ERROR: {
      GError* e = nullptr;
      gchar* dbg = nullptr;
      gst_message_parse_error(msg, &e, &dbg);
      std::string text = e ? e->message : "Unknown video error";
      if (dbg && *dbg) { text += " ("; text += dbg; text += ")"; }
      g_clear_error(&e);
      g_free(dbg);
      if (ed->playing_) {
        ed->playing_ = false;
        if (ed->play_timer_) {
          g_source_remove(ed->play_timer_);
          ed->play_timer_ = 0;
        }
        if (ed->playbin_) gst_element_set_state(ed->playbin_, GST_STATE_PAUSED);
        ed->update_controls_state();
      }
      ed->set_status("Could not load this video: " + text, true);
      break;
    }
    case GST_MESSAGE_EOS: {
      if (ed->playing_) {
        ed->playing_ = false;
        if (ed->play_timer_) {
          g_source_remove(ed->play_timer_);
          ed->play_timer_ = 0;
        }
        if (ed->playbin_) gst_element_set_state(ed->playbin_, GST_STATE_PAUSED);
        if (ed->duration_ > 0) ed->preview_time_ = ed->duration_;
        if (ed->seek_scale_) {
          ed->syncing_ui_ = true;
          gtk_range_set_value(GTK_RANGE(ed->seek_scale_), ed->preview_time_);
          ed->syncing_ui_ = false;
        }
        ed->update_preview_labels();
        ed->update_controls_state();
        if (ed->preview_) gtk_widget_queue_draw(ed->preview_);
        ed->set_status("Preview finished. Press Play to watch again.");
      }
      break;
    }
    case GST_MESSAGE_ASYNC_DONE:
    case GST_MESSAGE_STATE_CHANGED: {
      gint64 dur = 0;
      if (ed->playbin_ && gst_element_query_duration(ed->playbin_, GST_FORMAT_TIME, &dur) &&
          dur > 0) {
        const double d = double(dur) / double(GST_SECOND);
        if (d > 0) {
          ed->duration_ = d;
          ed->apply_duration_ui();
        }
      }
      break;
    }
    default:
      break;
  }
  return G_SOURCE_CONTINUE;
}

void BlurEditor::apply_duration_ui() {
  if (duration_ <= 0 || !page_) return;
  if (!duration_ready_) {
    duration_ready_ = true;
    timings_.clear();
    Timing first;
    first.start_s = 0.0;
    first.end_s = default_end_seconds();
    timings_.push_back(first);
    active_timing_ = 0;
    update_timing_fields();
    refresh_timings_ui();
    set_status("Video loaded. Set timing and drag a box on the preview. "
               "Use “+ Add more timing” for another time range.");
  }
  if (seek_scale_) {
    syncing_ui_ = true;
    gtk_range_set_range(GTK_RANGE(seek_scale_), 0.0, std::max(0.1, duration_));
    gtk_range_set_value(GTK_RANGE(seek_scale_),
                        std::clamp(preview_time_, 0.0, std::max(0.0, duration_)));
    syncing_ui_ = false;
  }
  update_video_info();
  update_preview_labels();
  update_controls_state();
  gtk_widget_queue_draw(preview_);
}

void BlurEditor::update_video_info() {
  if (!info_label_ || video_path_.empty()) return;
  gchar* base = g_path_get_basename(video_path_.c_str());
  int vw = 0, vh = 0;
  {
    std::lock_guard<std::mutex> lk(frame_mu_);
    vw = frame_w_;
    vh = frame_h_;
  }
  GString* s = g_string_new(base ? base : video_path_.c_str());
  if (vw > 0 && vh > 0)
    g_string_append_printf(s, "  ·  %d × %d px", vw, vh);
  if (duration_ > 0)
    g_string_append_printf(s, "  ·  %s", format_time(duration_).c_str());
  else
    g_string_append(s, "  ·  loading…");
  gtk_label_set_text(GTK_LABEL(info_label_), s->str);
  g_string_free(s, TRUE);
  g_free(base);
}

void BlurEditor::update_preview_labels() {
  if (!seek_label_) return;
  std::string txt = format_time(preview_time_) + " / " + format_time(duration_);
  gtk_label_set_text(GTK_LABEL(seek_label_), txt.c_str());
}

void BlurEditor::update_controls_state() {
  if (!choose_btn_) return;
  const bool b = exporter_.busy();
  const bool have = !video_path_.empty();
  const bool ready = have && duration_ > 0.0;
  const bool has_active = active_timing_ >= 0 && active_timing_ < int(timings_.size());
  bool all_have_areas = !timings_.empty();
  for (const Timing& t : timings_)
    if (!t.has_area) { all_have_areas = false; break; }

  gtk_widget_set_sensitive(choose_btn_, !b);
  gtk_widget_set_sensitive(apply_btn_, !b && ready && all_have_areas);
  gtk_widget_set_sensitive(add_timing_btn_, !b && ready);
  gtk_widget_set_sensitive(clear_btn_, !b && has_active &&
                                      timings_[active_timing_].has_area);
  gtk_widget_set_sensitive(seek_scale_, !b && duration_ > 0);
  gtk_widget_set_sensitive(preview_, !b);
  gtk_widget_set_sensitive(play_btn_, !b && ready);
  if (play_btn_)
    gtk_button_set_label(GTK_BUTTON(play_btn_), playing_ ? "⏸ Pause preview" : "▶ Play preview");
  for (GtkWidget* spin : {start_h_, start_m_, start_s_, start_ms_, start_us_, end_h_, end_m_,
                          end_s_, end_ms_, end_us_})
    gtk_widget_set_sensitive(spin, !b && ready && has_active);
}

void BlurEditor::refresh_timings_ui() {
  if (!timings_box_) return;
  GList* children = gtk_container_get_children(GTK_CONTAINER(timings_box_));
  for (GList* it = children; it; it = it->next) gtk_widget_destroy(GTK_WIDGET(it->data));
  g_list_free(children);

  int vw = 0, vh = 0;
  {
    std::lock_guard<std::mutex> lk(frame_mu_);
    vw = frame_w_;
    vh = frame_h_;
  }

  if (timings_.empty()) {
    GtkWidget* l = muted_label(
        video_path_.empty()
            ? "Choose a video to add blur timings."
            : "No timings yet. Click “+ Add more timing” to create a blur time range.");
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_box_pack_start(GTK_BOX(timings_box_), l, FALSE, FALSE, 4);
  } else {
    updating_timing_ui_ = true;
    GSList* group = nullptr;
    for (size_t i = 0; i < timings_.size(); ++i) {
      const Timing& t = timings_[i];
      GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      gchar* rlabel = g_strdup_printf("#%zu", i + 1);
      GtkWidget* rb = i == 0
                          ? gtk_radio_button_new_with_label(nullptr, rlabel)
                          : gtk_radio_button_new_with_label(group, rlabel);
      g_free(rlabel);
      group = gtk_radio_button_get_group(GTK_RADIO_BUTTON(rb));
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rb), int(i) == active_timing_);
      g_object_set_data(G_OBJECT(rb), "index", GINT_TO_POINTER(int(i)));
      g_signal_connect(rb, "toggled", G_CALLBACK(+[](GtkToggleButton* btn, gpointer d) {
        if (!gtk_toggle_button_get_active(btn)) return;
        auto* self = static_cast<BlurEditor*>(d);
        if (self->updating_timing_ui_) return;
        const int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "index"));
        self->select_timing(idx);
      }), this);

      gchar* info = nullptr;
      if (t.has_area) {
        if (vw > 0 && vh > 0) {
          info = g_strdup_printf("%s → %s  ·  %d × %d px", format_time(t.start_s).c_str(),
                                 format_time(t.end_s).c_str(),
                                 int(std::lround(t.w * vw)),
                                 int(std::lround(t.h * vh)));
        } else {
          info = g_strdup_printf("%s → %s  ·  area set", format_time(t.start_s).c_str(),
                                 format_time(t.end_s).c_str());
        }
      } else {
        info = g_strdup_printf("%s → %s  ·  no area — drag on preview",
                               format_time(t.start_s).c_str(), format_time(t.end_s).c_str());
      }
      GtkWidget* lbl = gtk_label_new(info);
      g_free(info);
      gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
      gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
      gtk_widget_set_hexpand(lbl, TRUE);
      gtk_widget_set_tooltip_text(lbl,
          "Drag a box on the preview to set this timing's blur area, and edit its times above.");

      GtkWidget* rm = gtk_button_new_with_label("Remove");
      g_object_set_data(G_OBJECT(rm), "index", GINT_TO_POINTER(int(i)));
      g_signal_connect(rm, "clicked", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
        auto* self = static_cast<BlurEditor*>(d);
        const int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "index"));
        self->remove_timing(idx);
      }), this);

      gtk_box_pack_start(GTK_BOX(row), rb, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(row), lbl, TRUE, TRUE, 0);
      gtk_box_pack_end(GTK_BOX(row), rm, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(timings_box_), row, FALSE, FALSE, 0);
    }
    updating_timing_ui_ = false;
  }
  gtk_widget_show_all(timings_box_);
}

bool BlurEditor::preview_rect(int W, int H, double& dx, double& dy, double& dw, double& dh) const {
  int vw = 0, vh = 0;
  {
    std::lock_guard<std::mutex> lk(frame_mu_);
    if (!have_frame_ || frame_w_ <= 0 || frame_h_ <= 0) return false;
    vw = frame_w_;
    vh = frame_h_;
  }
  if (W <= 0 || H <= 0) return false;
  const double scale = std::min(double(W) / vw, double(H) / vh);
  dw = vw * scale;
  dh = vh * scale;
  dx = (W - dw) / 2.0;
  dy = (H - dh) / 2.0;
  return true;
}

void BlurEditor::preview_to_norm(double x, double y, double W, double H, double& nx,
                                 double& ny) const {
  double dx = 0, dy = 0, dw = 0, dh = 0;
  if (!preview_rect(int(W), int(H), dx, dy, dw, dh) || dw <= 0 || dh <= 0) {
    nx = ny = 0;
    return;
  }
  nx = std::clamp((x - dx) / dw, 0.0, 1.0);
  ny = std::clamp((y - dy) / dh, 0.0, 1.0);
}

gboolean BlurEditor::on_preview_draw(GtkWidget* w, cairo_t* cr, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  const int W = gtk_widget_get_allocated_width(w);
  const int H = gtk_widget_get_allocated_height(w);

  cairo_set_source_rgb(cr, 0.05, 0.055, 0.065);
  cairo_rectangle(cr, 0, 0, W, H);
  cairo_fill(cr);

  double dx = 0, dy = 0, dw = 0, dh = 0;
  const bool has = ed->preview_rect(W, H, dx, dy, dw, dh);
  int vw = 0, vh = 0;
  if (has) {
    std::lock_guard<std::mutex> lk(ed->frame_mu_);
    vw = ed->frame_w_;
    vh = ed->frame_h_;
    if (ed->have_frame_) {
      cairo_surface_t* surf = cairo_image_surface_create_for_data(
          ed->frame_.data(), CAIRO_FORMAT_RGB24, ed->frame_w_, ed->frame_h_, ed->frame_w_ * 4);
      cairo_save(cr);
      cairo_rectangle(cr, dx, dy, dw, dh);
      cairo_clip(cr);
      cairo_translate(cr, dx, dy);
      cairo_scale(cr, dw / ed->frame_w_, dh / ed->frame_h_);
      cairo_set_source_surface(cr, surf, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
      cairo_paint(cr);
      cairo_restore(cr);
      cairo_surface_destroy(surf);
    }
  }

  if (!has) {
    const char* msg = ed->video_path_.empty() ? "Choose a video to start"
                                             : "Loading preview…";
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 15);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, msg, &ext);
    cairo_set_source_rgb(cr, 0.55, 0.57, 0.62);
    cairo_move_to(cr, (W - ext.width) / 2.0, (H + ext.height) / 2.0 - 4);
    cairo_show_text(cr, msg);
    return TRUE;
  }

  auto draw_rule_box = [&](double rx, double ry, double rw, double rh, bool active,
                           const std::string& label) {
    const double x = dx + rx * dw, y = dy + ry * dh;
    const double bw = rw * dw, bh = rh * dh;
    if (active) {
      cairo_set_source_rgba(cr, 0.90, 0.28, 0.30, 0.24);
      cairo_rectangle(cr, x, y, bw, bh);
      cairo_fill(cr);
      cairo_save(cr);
      cairo_rectangle(cr, x, y, bw, bh);
      cairo_clip(cr);
      cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
      cairo_set_line_width(cr, 1);
      for (double d = -bh; d < bw + bh; d += 10) {
        cairo_move_to(cr, x + d, y + bh);
        cairo_line_to(cr, x + d + bh, y);
      }
      cairo_stroke(cr);
      cairo_restore(cr);
      cairo_set_source_rgb(cr, 0.96, 0.38, 0.40);
    } else {
      cairo_set_source_rgba(cr, 0.37, 0.42, 0.82, 0.14);
      cairo_rectangle(cr, x, y, bw, bh);
      cairo_fill(cr);
      cairo_set_source_rgb(cr, 0.52, 0.58, 0.95);
    }
    cairo_set_line_width(cr, 2);
    cairo_rectangle(cr, x, y, bw, bh);
    cairo_stroke(cr);

    if (!label.empty()) {
      cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
      cairo_set_font_size(cr, 11);
      cairo_text_extents_t ext;
      cairo_text_extents(cr, label.c_str(), &ext);
      double ty = y > 24 ? y - 5 : y + ext.height + 7;
      cairo_set_source_rgba(cr, 0.06, 0.06, 0.07, 0.92);
      cairo_rectangle(cr, x, ty - ext.height - 4, ext.width + 10, ext.height + 8);
      cairo_fill(cr);
      cairo_set_source_rgb(cr, 1, 1, 1);
      cairo_move_to(cr, x + 5, ty);
      cairo_show_text(cr, label.c_str());
    }
  };

  for (size_t i = 0; i < ed->timings_.size(); ++i) {
    const BlurEditor::Timing& t = ed->timings_[i];
    if (!t.has_area) continue;
    const bool selected = int(i) == ed->active_timing_;
    gchar* lbl = nullptr;
    if (vw > 0 && vh > 0)
      lbl = g_strdup_printf("#%zu  %d × %d", i + 1, int(std::lround(t.w * vw)),
                            int(std::lround(t.h * vh)));
    else
      lbl = g_strdup_printf("#%zu", i + 1);
    draw_rule_box(t.x, t.y, t.w, t.h, selected, lbl);
    g_free(lbl);
  }

  if (ed->dragging_) {
    const double l = std::min(ed->drag_x0_, ed->drag_x1_);
    const double t = std::min(ed->drag_y0_, ed->drag_y1_);
    const double rw = std::fabs(ed->drag_x1_ - ed->drag_x0_);
    const double rh = std::fabs(ed->drag_y1_ - ed->drag_y0_);
    if (rw > 0 && rh > 0) {
      gchar* lbl = g_strdup_printf("%d × %d", int(std::lround(rw * vw)),
                                   int(std::lround(rh * vh)));
      draw_rule_box(l, t, rw, rh, true, lbl);
      g_free(lbl);
    }
  }

  cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
  cairo_set_line_width(cr, 1);
  cairo_rectangle(cr, dx + 0.5, dy + 0.5, dw - 1, dh - 1);
  cairo_stroke(cr);
  return TRUE;
}

gboolean BlurEditor::on_preview_press(GtkWidget* w, GdkEventButton* e, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  if (e->button != 1 || ed->exporter_.busy() || ed->video_path_.empty()) return TRUE;
  if (ed->duration_ <= 0.0 || !ed->duration_ready_) {
    ed->set_status("Video is still loading…", true);
    return TRUE;
  }
  if (ed->active_timing_ < 0 || ed->active_timing_ >= int(ed->timings_.size())) {
    ed->set_status("Click “+ Add more timing” first, then drag a blur box", true);
    return TRUE;
  }
  const int W = gtk_widget_get_allocated_width(w);
  const int H = gtk_widget_get_allocated_height(w);
  double dx = 0, dy = 0, dw = 0, dh = 0;
  if (!ed->preview_rect(W, H, dx, dy, dw, dh)) return TRUE;
  if (e->x < dx || e->x > dx + dw || e->y < dy || e->y > dy + dh) return TRUE;
  double nx = 0, ny = 0;
  ed->preview_to_norm(e->x, e->y, W, H, nx, ny);
  ed->dragging_ = true;
  ed->drag_x0_ = ed->drag_x1_ = nx;
  ed->drag_y0_ = ed->drag_y1_ = ny;
  gchar* hint = g_strdup_printf("Drag to size the blur box for timing #%d, then release.",
                                ed->active_timing_ + 1);
  ed->set_status(hint);
  g_free(hint);
  gtk_widget_queue_draw(w);
  return TRUE;
}

gboolean BlurEditor::on_preview_motion(GtkWidget* w, GdkEventMotion* e, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  if (!ed->dragging_) return TRUE;
  const int W = gtk_widget_get_allocated_width(w);
  const int H = gtk_widget_get_allocated_height(w);
  double nx = 0, ny = 0;
  ed->preview_to_norm(e->x, e->y, W, H, nx, ny);
  ed->drag_x1_ = nx;
  ed->drag_y1_ = ny;
  gtk_widget_queue_draw(w);
  return TRUE;
}

gboolean BlurEditor::on_preview_release(GtkWidget* w, GdkEventButton* e, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  if (e->button != 1 || !ed->dragging_) return TRUE;
  ed->dragging_ = false;
  ed->add_rule_from_drag();
  gtk_widget_queue_draw(w);
  return TRUE;
}

void BlurEditor::add_rule_from_drag() {
  if (active_timing_ < 0 || active_timing_ >= int(timings_.size())) {
    set_status("Click “+ Add more timing” first, then drag a blur box", true);
    return;
  }
  const double l = std::min(drag_x0_, drag_x1_);
  const double t = std::min(drag_y0_, drag_y1_);
  const double w = std::fabs(drag_x1_ - drag_x0_);
  const double h = std::fabs(drag_y1_ - drag_y0_);
  int vw = 0, vh = 0;
  {
    std::lock_guard<std::mutex> lk(frame_mu_);
    vw = frame_w_;
    vh = frame_h_;
  }
  if (vw <= 0 || vh <= 0) return;
  if (std::lround(w * vw) < 6 || std::lround(h * vh) < 6) {
    set_status("Selection too small — drag a larger box.", true);
    return;
  }
  double start_s = 0.0, end_s = 0.0;
  std::string terr;
  if (!read_active_time_range(start_s, end_s, terr)) {
    set_status(terr, true);
    return;
  }
  Timing& tm = timings_[active_timing_];
  tm.start_s = start_s;
  tm.end_s = end_s;
  tm.x = l;
  tm.y = t;
  tm.w = w;
  tm.h = h;
  tm.has_area = true;
  refresh_timings_ui();
  update_controls_state();
  gchar* msg = g_strdup_printf(
      "Timing #%d: blur box set (%d × %d px) for %s → %s", active_timing_ + 1,
      int(std::lround(w * vw)), int(std::lround(h * vh)), format_time(start_s).c_str(),
      format_time(end_s).c_str());
  set_status(msg);
  g_free(msg);
}

gboolean BlurEditor::on_seek_changed(GtkRange* r, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  if (ed->syncing_ui_) return FALSE;
  ed->preview_time_ = gtk_range_get_value(r);
  ed->update_preview_labels();
  ed->schedule_seek(ed->preview_time_);
  gtk_widget_queue_draw(ed->preview_);
  return FALSE;
}

void BlurEditor::schedule_seek(double t) {
  seek_target_ = t;
  if (seek_debounce_id_) g_source_remove(seek_debounce_id_);
  seek_debounce_id_ = g_timeout_add(140, seek_debounce_cb, this);
}

gboolean BlurEditor::seek_debounce_cb(gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  ed->seek_debounce_id_ = 0;
  ed->perform_seek();
  return G_SOURCE_REMOVE;
}

void BlurEditor::perform_seek() {
  if (!playbin_ || duration_ <= 0 || seek_target_ < 0) return;
  const double t = std::clamp(seek_target_, 0.0, std::max(0.0, duration_ - 0.05));
  seek_target_ = -1.0;
  gst_element_seek_simple(
      playbin_, GST_FORMAT_TIME,
      GstSeekFlags(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE),
      gint64(t * double(GST_SECOND)));
}

void BlurEditor::toggle_preview_playback() {
  if (!playbin_ || duration_ <= 0 || exporter_.busy()) return;
  if (playing_) {
    pause_preview();
    set_status("Preview paused. Drag to seek or press Play to continue.");
    return;
  }
  if (preview_time_ >= duration_ - 0.02) preview_time_ = 0.0;
  if (seek_debounce_id_) {
    g_source_remove(seek_debounce_id_);
    seek_debounce_id_ = 0;
  }
  seek_target_ = -1.0;
  syncing_ui_ = true;
  if (seek_scale_)
    gtk_range_set_value(GTK_RANGE(seek_scale_),
                        std::clamp(preview_time_, 0.0, std::max(0.0, duration_)));
  syncing_ui_ = false;
  update_preview_labels();
  frame_pts_ns_.store(gint64(std::max(0.0, preview_time_) * double(GST_SECOND)));
  gst_element_seek_simple(
      playbin_, GST_FORMAT_TIME,
      GstSeekFlags(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE),
      gint64(std::max(0.0, preview_time_) * double(GST_SECOND)));
  if (gst_element_set_state(playbin_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    set_status("Could not start preview playback", true);
    return;
  }
  playing_ = true;
  if (!play_timer_) play_timer_ = g_timeout_add(50, playback_tick_cb, this);
  update_controls_state();
  set_status("Playing preview — press Pause to stop.");
}

void BlurEditor::pause_preview() {
  if (play_timer_) {
    g_source_remove(play_timer_);
    play_timer_ = 0;
  }
  const bool was = playing_;
  playing_ = false;
  if (playbin_) {
    if (was) {
      const gint64 pts = frame_pts_ns_.load();
      if (pts >= 0)
        preview_time_ = std::clamp(double(pts) / double(GST_SECOND), 0.0,
                                   std::max(0.0, duration_));
    }
    gst_element_set_state(playbin_, GST_STATE_PAUSED);
  }
  if (seek_scale_ && duration_ > 0) {
    syncing_ui_ = true;
    gtk_range_set_value(GTK_RANGE(seek_scale_),
                        std::clamp(preview_time_, 0.0, std::max(0.0, duration_)));
    syncing_ui_ = false;
  }
  update_preview_labels();
  update_controls_state();
  if (preview_) gtk_widget_queue_draw(preview_);
}

gboolean BlurEditor::playback_tick_cb(gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  if (!ed->playing_ || !ed->playbin_) {
    ed->play_timer_ = 0;
    return G_SOURCE_REMOVE;
  }
  if (ed->seek_target_ >= 0 || ed->seek_debounce_id_) return G_SOURCE_CONTINUE;
  const gint64 pts = ed->frame_pts_ns_.load();
  if (pts >= 0) {
    ed->preview_time_ = std::clamp(double(pts) / double(GST_SECOND), 0.0,
                                   std::max(0.0, ed->duration_));
    if (ed->seek_scale_) {
      ed->syncing_ui_ = true;
      gtk_range_set_value(GTK_RANGE(ed->seek_scale_), ed->preview_time_);
      ed->syncing_ui_ = false;
    }
    ed->update_preview_labels();
  }
  return G_SOURCE_CONTINUE;
}

void BlurEditor::apply_blur() {
  if (exporter_.busy()) return;
  if (video_path_.empty()) {
    set_status("Choose a video first", true);
    return;
  }
  std::vector<BlurRule> rules;
  std::string err;
  if (!collect_rules(rules, err)) {
    set_status(err, true);
    return;
  }
  if (playing_) pause_preview();
  size_t slash = video_path_.find_last_of('/');
  size_t dot = video_path_.find_last_of('.');
  std::string base = video_path_;
  std::string ext;
  if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
    base = video_path_.substr(0, dot);
    ext = video_path_.substr(dot);
  }
  std::string low = ext;
  std::transform(low.begin(), low.end(), low.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  const bool mkv = (low == ".mkv");
  const std::string out = base + "-blurred" + (mkv ? ".mkv" : ".mp4");

  gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress_), 0.0);
  gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), "Processing video… 0%");
  set_status("Processing video — applying " + std::to_string(rules.size()) +
             " blur timing(s)…");
  const int q = quality_ ? quality_() : 1;
  bool started = exporter_.start(
      video_path_, out, mkv, rules, q,
      [this](bool ok, const std::string& path, const std::string& e) {
        finish_export(ok, path, e);
      },
      err);
  if (!started) {
    set_status("Could not start blur: " + err, true);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), "Failed");
    update_controls_state();
    return;
  }
  update_controls_state();
  if (on_changed) on_changed();
}

void BlurEditor::tick() {
  if (!exporter_.busy() || !progress_) return;
  const double p = exporter_.progress();
  if (p >= 0) {
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress_), p);
    gchar* t = g_strdup_printf("Processing video… %d%%", int(p * 100));
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), t);
    g_free(t);
  } else {
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), "Processing video…");
  }
}

void BlurEditor::finish_export(bool ok, const std::string& output, const std::string& err) {
  if (progress_) {
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress_), ok ? 1.0 : 0.0);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_),
                              ok ? "Done — saved" : "Blur failed");
  }
  if (ok) {
    gchar* b = g_path_get_basename(output.c_str());
    set_status(std::string("Blur completed — saved: ") + (b ? b : output));
    g_free(b);
  } else {
    set_status("Blur failed: " + err, true);
  }
  update_controls_state();
  if (on_changed) on_changed();

  GtkWidget* top = page_ ? gtk_widget_get_toplevel(page_) : nullptr;
  GtkWindow* parent = (top && GTK_IS_WINDOW(top)) ? GTK_WINDOW(top) : nullptr;
  if (ok) {
    GtkWidget* dlg = gtk_message_dialog_new(
        parent, GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        GTK_MESSAGE_INFO, GTK_BUTTONS_NONE, "Blur Completed Successfully");
    gtk_window_set_title(GTK_WINDOW(dlg), "Video Ready");
    std::string secondary =
        "Your video has been processed and saved successfully.\n\n" + output +
        "\n\nTimings applied: " + std::to_string(timings_.size()) +
        "\nThe original video was left unchanged.";
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", secondary.c_str());
    gtk_dialog_add_button(GTK_DIALOG(dlg), "Open Folder", 1);
    gtk_dialog_add_button(GTK_DIALOG(dlg), "Done", GTK_RESPONSE_OK);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint response, gpointer) {
      if (response == 1) {
        gchar* dir = g_path_get_dirname(static_cast<const char*>(g_object_get_data(G_OBJECT(d), "out")));
        if (dir) {
          gchar* uri = g_filename_to_uri(dir, nullptr, nullptr);
          if (uri) {
            g_app_info_launch_default_for_uri(uri, nullptr, nullptr);
            g_free(uri);
          }
          g_free(dir);
        }
      }
      gtk_widget_destroy(GTK_WIDGET(d));
    }), nullptr);
    g_object_set_data_full(G_OBJECT(dlg), "out", g_strdup(output.c_str()), g_free);
    gtk_widget_show_all(dlg);
  } else {
    GtkWidget* dlg = gtk_message_dialog_new(
        parent, GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        GTK_MESSAGE_ERROR, GTK_BUTTONS_NONE, "Blur Failed");
    gtk_window_set_title(GTK_WINDOW(dlg), "Could Not Save Video");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg),
                                             "Something went wrong while processing your video.\n\n%s",
                                             err.c_str());
    gtk_dialog_add_button(GTK_DIALOG(dlg), "Close", GTK_RESPONSE_CLOSE);
    g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) {
      gtk_widget_destroy(GTK_WIDGET(d));
    }), nullptr);
    gtk_widget_show_all(dlg);
  }
}

}  // namespace wr
