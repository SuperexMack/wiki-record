#include "blur_editor.h"
#include "privacy_blur.h"
#include <cairo.h>
#include <gst/video/video.h>
#include <glib/gstdio.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace wr {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTimelinePad = 16.0;
constexpr double kTimelineBarY = 6.0;
constexpr double kTimelineBarH = 14.0;
constexpr double kTimelineRangeY = 56.0;
constexpr double kHandleR = 12.0;

void add_class(GtkWidget* w, const char* cls) {
  gtk_style_context_add_class(gtk_widget_get_style_context(w), cls);
}

void set_label_state(GtkWidget* label, const char* cls) {
  if (!label) return;
  GtkStyleContext* c = gtk_widget_get_style_context(label);
  for (const char* k : {"muted", "ok", "warn", "error"}) gtk_style_context_remove_class(c, k);
  if (cls && *cls) gtk_style_context_add_class(c, cls);
}

void set_entry_error(GtkWidget* entry, bool error) {
  if (!entry) return;
  GtkStyleContext* c = gtk_widget_get_style_context(entry);
  if (error) gtk_style_context_add_class(c, "error");
  else gtk_style_context_remove_class(c, "error");
}

GtkWidget* muted_label(const char* text) {
  GtkWidget* l = gtk_label_new(text);
  add_class(l, "muted");
  gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
  return l;
}

void rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) {
  if (w <= 0 || h <= 0) return;
  r = std::min(r, std::min(w, h) / 2.0);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -kPi / 2.0, 0.0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0.0, kPi / 2.0);
  cairo_arc(cr, x + r, y + h - r, r, kPi / 2.0, kPi);
  cairo_arc(cr, x + r, y + r, r, kPi, 3.0 * kPi / 2.0);
  cairo_close_path(cr);
}

void draw_label_chip(cairo_t* cr, double x, double y, const std::string& text) {
  cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, 11);
  cairo_text_extents_t ext;
  cairo_text_extents(cr, text.c_str(), &ext);
  const double w = ext.width + 12;
  const double h = ext.height + 8;
  cairo_set_source_rgba(cr, 0.06, 0.06, 0.07, 0.88);
  rounded_rect(cr, x, y, w, h, 5);
  cairo_fill(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_move_to(cr, x + 6 - ext.x_bearing, y + 4 - ext.y_bearing);
  cairo_show_text(cr, text.c_str());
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
    redraw_queued_.store(false);
    const guint redraw_idle = redraw_idle_id_.exchange(0);
    if (redraw_idle) g_source_remove(redraw_idle);
    frame_.clear();
    frame_w_ = frame_h_ = 0;
    have_frame_ = false;
  }
  frame_pts_ns_.store(-1);
  duration_ = 0.0;
  duration_ready_ = false;
  dragging_ = false;
  timeline_dragging_ = false;
  timeline_drag_mode_ = 0;
}

GtkWidget* BlurEditor::build_page(std::function<std::string()> default_dir,
                                  std::function<int()> quality) {
  default_dir_ = std::move(default_dir);
  quality_ = std::move(quality);

  page_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_container_set_border_width(GTK_CONTAINER(page_), 20);

  // 1 · Choose video ---------------------------------------------------------
  GtkWidget* vcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  add_class(vcard, "card");
  gtk_box_pack_start(GTK_BOX(vcard), muted_label("1 · CHOOSE VIDEO"), FALSE, FALSE, 0);

  file_label_ = muted_label("No video selected");
  gtk_label_set_xalign(GTK_LABEL(file_label_), 0.0f);
  gtk_label_set_ellipsize(GTK_LABEL(file_label_), PANGO_ELLIPSIZE_MIDDLE);
  gtk_widget_set_hexpand(file_label_, TRUE);
  choose_btn_ = gtk_button_new_with_label("Choose video…");
  add_class(choose_btn_, "primary");
  gtk_widget_set_tooltip_text(choose_btn_, "Pick a recorded video to blur");
  GtkWidget* frow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_box_pack_start(GTK_BOX(frow), file_label_, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(frow), choose_btn_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(vcard), frow, FALSE, FALSE, 0);
  info_label_ = muted_label(
      "Pick the video you just recorded (or any video file). The original file is never changed.");
  gtk_label_set_line_wrap(GTK_LABEL(info_label_), TRUE);
  gtk_box_pack_start(GTK_BOX(vcard), info_label_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(page_), vcard, FALSE, FALSE, 0);

  // 2 · Preview --------------------------------------------------------------
  GtkWidget* pcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  add_class(pcard, "card");
  GtkWidget* phead = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget* ptitle = muted_label("2 · CHECK & MARK ON THE VIDEO");
  gtk_box_pack_start(GTK_BOX(phead), ptitle, TRUE, TRUE, 0);
  preview_toggle_ = gtk_check_button_new_with_label("Show blur preview");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(preview_toggle_), TRUE);
  gtk_widget_set_tooltip_text(
      preview_toggle_,
      "Show the blurred result on the preview exactly as it will be saved");
  gtk_box_pack_end(GTK_BOX(phead), preview_toggle_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(pcard), phead, FALSE, FALSE, 0);

  preview_ = gtk_drawing_area_new();
  gtk_widget_set_size_request(preview_, 520, 292);
  gtk_widget_set_halign(preview_, GTK_ALIGN_CENTER);
  gtk_widget_add_events(preview_, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                     GDK_POINTER_MOTION_MASK | GDK_BUTTON1_MOTION_MASK |
                                     GDK_BUTTON_MOTION_MASK);
  gtk_widget_set_tooltip_text(
      preview_,
      "Drag a box over the video to choose the blur area for the selected blur time");
  gtk_widget_set_has_window(preview_, TRUE);
  g_signal_connect(preview_, "realize", G_CALLBACK(+[](GtkWidget* w, gpointer) {
    GdkWindow* gw = gtk_widget_get_window(w);
    GdkDisplay* display = gdk_window_get_display(gw);
    if (!gw || !display) return;
    GdkCursor* cursor = gdk_cursor_new_from_name(display, "crosshair");
    if (cursor) {
      gdk_window_set_cursor(gw, cursor);
      g_object_unref(cursor);
    }
  }), nullptr);
  g_signal_connect(preview_, "draw", G_CALLBACK(on_preview_draw), this);
  g_signal_connect(preview_, "button-press-event", G_CALLBACK(on_preview_press), this);
  g_signal_connect(preview_, "button-release-event", G_CALLBACK(on_preview_release), this);
  g_signal_connect(preview_, "motion-notify-event", G_CALLBACK(on_preview_motion), this);
  gtk_box_pack_start(GTK_BOX(pcard), preview_, FALSE, FALSE, 0);

  GtkWidget* prow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  play_btn_ = gtk_button_new_with_label("▶ Play preview");
  gtk_widget_set_sensitive(play_btn_, FALSE);
  g_signal_connect(play_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->toggle_preview_playback();
  }), this);
  moment_label_ = muted_label("No blur at this moment");
  gtk_label_set_ellipsize(GTK_LABEL(moment_label_), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(moment_label_, TRUE);
  gtk_label_set_xalign(GTK_LABEL(moment_label_), 0.0f);
  gtk_box_pack_start(GTK_BOX(prow), play_btn_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(prow), moment_label_, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(pcard), prow, FALSE, FALSE, 0);

  GtkWidget* seek_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget* seek_lbl = gtk_label_new("Preview at");
  gtk_label_set_xalign(GTK_LABEL(seek_lbl), 0);
  seek_scale_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, 1);
  gtk_scale_set_draw_value(GTK_SCALE(seek_scale_), FALSE);
  gtk_widget_set_hexpand(seek_scale_, TRUE);
  gtk_widget_set_tooltip_text(seek_scale_, "Scrub to any moment in the video");
  seek_label_ = gtk_label_new("00:00:00.000");
  gtk_box_pack_start(GTK_BOX(seek_row), seek_lbl, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(seek_row), seek_scale_, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(seek_row), seek_label_, FALSE, FALSE, 0);
  g_signal_connect(seek_scale_, "value-changed", G_CALLBACK(on_seek_changed), this);
  gtk_box_pack_start(GTK_BOX(pcard), seek_row, FALSE, FALSE, 0);
  gtk_widget_set_sensitive(seek_scale_, FALSE);

  timeline_ = gtk_drawing_area_new();
  gtk_widget_set_size_request(timeline_, -1, 116);
  gtk_widget_add_events(timeline_, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                     GDK_POINTER_MOTION_MASK | GDK_BUTTON1_MOTION_MASK |
                                     GDK_BUTTON_MOTION_MASK);
  gtk_widget_set_tooltip_text(
      timeline_,
      "Top bar: saved blur times (green = ready, amber = box missing, red = check "
      "time). Click a saved bar to edit it. Below: drag the S and E circles to choose "
      "a time range, then click Put. Click empty space to move the playhead.");
  g_signal_connect(timeline_, "draw", G_CALLBACK(on_timeline_draw), this);
  g_signal_connect(timeline_, "button-press-event", G_CALLBACK(on_timeline_press), this);
  g_signal_connect(timeline_, "motion-notify-event", G_CALLBACK(on_timeline_motion), this);
  g_signal_connect(timeline_, "button-release-event", G_CALLBACK(on_timeline_release), this);
  gtk_box_pack_start(GTK_BOX(pcard), timeline_, FALSE, FALSE, 0);

  GtkWidget* putrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget* put_hint = muted_label(
      "Drag the S and E circles to pick the time. You can drag a blur box on the video "
      "before or after clicking Put — it will apply only during that Start → End time.");
  gtk_label_set_line_wrap(GTK_LABEL(put_hint), TRUE);
  gtk_widget_set_hexpand(put_hint, TRUE);
  put_btn_ = gtk_button_new_with_label("Put");
  add_class(put_btn_, "primary");
  gtk_widget_set_valign(put_btn_, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text(
      put_btn_,
      "Create a blur time from the selected S → E range (or finish editing its time)");
  gtk_widget_set_sensitive(put_btn_, FALSE);
  g_signal_connect(put_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->put_range();
  }), this);
  gtk_box_pack_start(GTK_BOX(putrow), put_hint, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(putrow), put_btn_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(pcard), putrow, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(page_), pcard, FALSE, FALSE, 0);

  // 3 · Blur times & boxes ---------------------------------------------------
  GtkWidget* tcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  add_class(tcard, "card");
  gtk_box_pack_start(GTK_BOX(tcard), muted_label("3 · BLUR TIMES & BOXES"), FALSE, FALSE, 0);
  GtkWidget* thinfo = muted_label(
      "Drag the S / E circles in the timeline to set the time range, click Put, then drag "
      "a box on the preview to hide that part. Use “+ Add another blur time” for another "
      "moment or area — select any saved time again to edit its circles or box.");
  gtk_label_set_line_wrap(GTK_LABEL(thinfo), TRUE);
  gtk_box_pack_start(GTK_BOX(tcard), thinfo, FALSE, FALSE, 0);

  // Exact times are optional fine-tuning; the timeline circles are the main way.
  GtkWidget* exact = gtk_expander_new(
      "Exact start / end time (optional — for ms / µs fine-tuning)");
  GtkWidget* exact_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_container_set_border_width(GTK_CONTAINER(exact_box), 4);
  GtkWidget* grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
  GtkWidget* sl = gtk_label_new("Start");
  GtkWidget* el = gtk_label_new("End");
  gtk_label_set_xalign(GTK_LABEL(sl), 0);
  gtk_label_set_xalign(GTK_LABEL(el), 0);
  start_entry_ = gtk_entry_new();
  end_entry_ = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(start_entry_), "e.g. 0:03.500");
  gtk_entry_set_placeholder_text(GTK_ENTRY(end_entry_), "e.g. 0:07.250");
  gtk_entry_set_width_chars(GTK_ENTRY(start_entry_), 12);
  gtk_entry_set_width_chars(GTK_ENTRY(end_entry_), 12);
  gtk_widget_set_hexpand(start_entry_, TRUE);
  gtk_widget_set_hexpand(end_entry_, TRUE);
  gtk_widget_set_tooltip_text(start_entry_,
                              "Start time. Accepts seconds or H:MM:SS.mmm (ms/µs allowed)");
  gtk_widget_set_tooltip_text(end_entry_,
                              "End time. Accepts seconds or H:MM:SS.mmm (ms/µs allowed)");
  set_start_btn_ = gtk_button_new_with_label("Set from playhead");
  set_end_btn_ = gtk_button_new_with_label("Set from playhead");
  gtk_widget_set_tooltip_text(set_start_btn_, "Use the current preview time as the start time");
  gtk_widget_set_tooltip_text(set_end_btn_, "Use the current preview time as the end time");
  add_class(set_start_btn_, "small");
  add_class(set_end_btn_, "small");
  gtk_grid_attach(GTK_GRID(grid), sl, 0, 0, 1, 1);
  gtk_grid_attach(GTK_GRID(grid), start_entry_, 1, 0, 1, 1);
  gtk_grid_attach(GTK_GRID(grid), set_start_btn_, 2, 0, 1, 1);
  gtk_grid_attach(GTK_GRID(grid), el, 0, 1, 1, 1);
  gtk_grid_attach(GTK_GRID(grid), end_entry_, 1, 1, 1, 1);
  gtk_grid_attach(GTK_GRID(grid), set_end_btn_, 2, 1, 1, 1);
  gtk_box_pack_start(GTK_BOX(exact_box), grid, FALSE, FALSE, 0);

  full_range_btn_ = gtk_button_new_with_label("Use whole video");
  add_class(full_range_btn_, "small");
  gtk_widget_set_tooltip_text(full_range_btn_, "Set Start to 0 and End to the video length");
  GtkWidget* form_hint =
      muted_label("Format: seconds (3.5) or H:MM:SS.mmm (ms / µs supported)");
  gtk_label_set_ellipsize(GTK_LABEL(form_hint), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(form_hint, TRUE);
  GtkWidget* frow2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_pack_start(GTK_BOX(frow2), full_range_btn_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(frow2), form_hint, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(exact_box), frow2, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(exact), exact_box);
  gtk_expander_set_expanded(GTK_EXPANDER(exact), FALSE);
  gtk_box_pack_start(GTK_BOX(tcard), exact, FALSE, FALSE, 0);

  for (GtkWidget* entry : {start_entry_, end_entry_}) {
    g_signal_connect(entry, "changed", G_CALLBACK(+[](GtkEditable*, gpointer d) {
      static_cast<BlurEditor*>(d)->on_time_entries_changed();
    }), this);
  }
  g_signal_connect(set_start_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->set_time_from_playhead(true);
  }), this);
  g_signal_connect(set_end_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->set_time_from_playhead(false);
  }), this);
  g_signal_connect(full_range_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->apply_full_range();
  }), this);

  gtk_box_pack_start(GTK_BOX(tcard), muted_label("BLUR RANGES"), FALSE, FALSE, 0);
  timings_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
  GtkWidget* timings_scroll = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(timings_scroll), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(timings_scroll, -1, 120);
  gtk_container_add(GTK_CONTAINER(timings_scroll), timings_box_);
  gtk_box_pack_start(GTK_BOX(tcard), timings_scroll, FALSE, FALSE, 0);

  GtkWidget* tbtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  add_timing_btn_ = gtk_button_new_with_label("+ Add another blur time");
  add_class(add_timing_btn_, "primary");
  clear_btn_ = gtk_button_new_with_label("Clear box");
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

  // 4 · Save ---------------------------------------------------------------
  GtkWidget* acard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  add_class(acard, "card");
  gtk_box_pack_start(GTK_BOX(acard), muted_label("4 · SAVE"), FALSE, FALSE, 0);
  readiness_label_ = muted_label("Choose a video to start.");
  gtk_label_set_line_wrap(GTK_LABEL(readiness_label_), TRUE);
  gtk_label_set_xalign(GTK_LABEL(readiness_label_), 0.0f);
  gtk_box_pack_start(GTK_BOX(acard), readiness_label_, FALSE, FALSE, 0);

  apply_btn_ = gtk_button_new_with_label("Save blurred copy");
  add_class(apply_btn_, "primary");
  gtk_widget_set_sensitive(apply_btn_, FALSE);
  gtk_widget_set_tooltip_text(
      apply_btn_, "Blur the selected boxes and save a new copy next to the original video");
  g_signal_connect(apply_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->apply_blur();
  }), this);
  gtk_box_pack_start(GTK_BOX(acard), apply_btn_, FALSE, FALSE, 0);

  progress_ = gtk_progress_bar_new();
  gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress_), TRUE);
  gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), "Ready");
  gtk_box_pack_start(GTK_BOX(acard), progress_, FALSE, FALSE, 0);

  status_label_ = muted_label("");
  gtk_label_set_line_wrap(GTK_LABEL(status_label_), TRUE);
  gtk_box_pack_start(GTK_BOX(acard), status_label_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(page_), acard, FALSE, FALSE, 0);

  g_signal_connect(choose_btn_, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) {
    static_cast<BlurEditor*>(d)->choose_video();
  }), this);
  g_signal_connect(preview_toggle_, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer d) {
    auto* ed = static_cast<BlurEditor*>(d);
    ed->show_blur_preview_ = gtk_toggle_button_get_active(b);
    if (ed->preview_) gtk_widget_queue_draw(ed->preview_);
    if (!ed->video_path_.empty())
      ed->set_status(ed->show_blur_preview_
                         ? "Blur preview is on — the box shows the exact blur that will be saved."
                         : "Blur preview is off — showing original frames with box outlines.");
  }), this);

  update_controls_state();
  update_timing_fields();
  refresh_timings_ui();
  update_preview_labels();
  set_status("Choose a video to start.");

  GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(scroll), page_);
  return scroll;
}

void BlurEditor::set_status(const std::string& text, bool error) {
  if (!status_label_) return;
  gtk_label_set_text(GTK_LABEL(status_label_), text.c_str());
  set_label_state(status_label_, error ? "error" : "muted");
}

void BlurEditor::open_video(const std::string& path) {
  if (exporter_.busy()) return;
  std::string err;
  if (!load_video(path, err)) {
    teardown_preview();
    video_path_.clear();
    timings_.clear();
    active_timing_ = -1;
    composing_ = false;
    range_visible_ = false;
    draft_start_ = draft_end_ = 0.0;
    draft_start_ok_ = draft_end_ok_ = true;
    draft_has_area_ = false;
    draft_x_ = draft_y_ = draft_w_ = draft_h_ = 0.0;
    gtk_label_set_text(GTK_LABEL(file_label_), "No video selected");
    gtk_label_set_text(
        GTK_LABEL(info_label_),
        "Pick the video you just recorded (or any video file). The original file is never changed.");
    set_status("Could not open video: " + err, true);
    update_timing_fields();
    refresh_timings_ui();
    update_controls_state();
    update_preview_labels();
    if (preview_) gtk_widget_queue_draw(preview_);
    if (timeline_) gtk_widget_queue_draw(timeline_);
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
  gchar* t = nullptr;
  if (frac % 1000 == 0)
    t = g_strdup_printf("%02lld:%02lld:%02lld.%03lld", h, m, s, frac / 1000);
  else
    t = g_strdup_printf("%02lld:%02lld:%02lld.%06lld", h, m, s, frac);
  std::string out = t;
  g_free(t);
  return out;
}

bool BlurEditor::parse_time_text(const std::string& text, double& out) const {
  size_t a = 0, b = text.size();
  while (a < b && std::isspace((unsigned char)text[a])) ++a;
  while (b > a && std::isspace((unsigned char)text[b - 1])) --b;
  if (a == b) return false;
  std::string s = text.substr(a, b - a);
  for (char& c : s)
    if (c == ',') c = '.';

  double total = 0.0;
  int parts = 0;
  size_t pos = 0;
  while (true) {
    const size_t sep = s.find(':', pos);
    const std::string part =
        sep == std::string::npos ? s.substr(pos) : s.substr(pos, sep - pos);
    if (part.empty()) return false;
    int dots = 0;
    bool digit = false;
    for (char c : part) {
      if (std::isdigit((unsigned char)c)) {
        digit = true;
      } else if (c == '.') {
        if (++dots > 1) return false;
      } else {
        return false;
      }
    }
    if (!digit) return false;
    char* endp = nullptr;
    const double v = std::strtod(part.c_str(), &endp);
    if (!endp || *endp != '\0' || !std::isfinite(v) || v < 0.0) return false;
    total = total * 60.0 + v;
    ++parts;
    if (sep == std::string::npos) break;
    if (parts >= 3) return false;
    pos = sep + 1;
  }
  if (parts < 1 || parts > 3) return false;
  out = total;
  return true;
}

void BlurEditor::set_time_entry(GtkWidget* entry, double total) const {
  if (!entry) return;
  gtk_entry_set_text(GTK_ENTRY(entry), format_time(total).c_str());
}

bool BlurEditor::validate_range_values(double start_s, double end_s, bool start_ok,
                                       bool end_ok, const std::string& name,
                                       std::string& err) const {
  if (duration_ <= 0) {
    err = "Video is still loading";
    return false;
  }
  if (!start_ok || !std::isfinite(start_s) || start_s < 0.0) {
    err = name + ": start time is not valid";
    return false;
  }
  if (!end_ok || !std::isfinite(end_s) || end_s < 0.0) {
    err = name + ": end time is not valid";
    return false;
  }
  if (end_s <= start_s + 1e-9) {
    err = name + ": end time must be after start time";
    return false;
  }
  if (end_s > duration_ + 1e-3) {
    err = name + ": end time is past the end of the video (" + format_time(duration_) + ")";
    return false;
  }
  return true;
}

bool BlurEditor::validate_draft(std::string& err) const {
  if (!range_visible_) {
    err = "pick a time with the S / E circles first";
    return false;
  }
  std::string name = "New blur time";
  if (!composing_ && active_timing_ >= 0 && active_timing_ < int(timings_.size()))
    name = "Blur time #" + std::to_string(active_timing_ + 1);
  return validate_range_values(draft_start_, draft_end_, draft_start_ok_, draft_end_ok_,
                               name, err);
}

bool BlurEditor::editing_range_pending() const {
  if (!range_visible_ || composing_) return false;
  if (active_timing_ < 0 || active_timing_ >= int(timings_.size())) return false;
  const Timing& t = timings_[active_timing_];
  if (!draft_start_ok_ || !draft_end_ok_) return true;
  if (std::fabs(draft_start_ - t.start_s) > 1e-9) return true;
  if (std::fabs(draft_end_ - t.end_s) > 1e-9) return true;
  return false;
}

bool BlurEditor::validate_timing(size_t index, std::string& err) const {
  if (index >= timings_.size()) {
    err = "Missing blur time";
    return false;
  }
  const Timing& t = timings_[index];
  const std::string name = "Blur time #" + std::to_string(index + 1);
  if (!validate_range_values(t.start_s, t.end_s, t.start_ok, t.end_ok, name, err))
    return false;
  if (!t.has_area || t.w <= 0.0 || t.h <= 0.0) {
    err = name + ": drag a box on the preview to choose what to blur";
    return false;
  }
  return true;
}

bool BlurEditor::current_range(double& start_s, double& end_s) const {
  if (range_visible_) {
    start_s = draft_start_;
    end_s = draft_end_;
    return true;
  }
  if (active_timing_ >= 0 && active_timing_ < int(timings_.size())) {
    const Timing& t = timings_[active_timing_];
    start_s = t.start_s;
    end_s = t.end_s;
    return true;
  }
  return false;
}

void BlurEditor::set_current_range(double start_s, double end_s, bool start_ok,
                                   bool end_ok) {
  if (range_visible_) {
    draft_start_ = start_s;
    draft_end_ = end_s;
    draft_start_ok_ = start_ok;
    draft_end_ok_ = end_ok;
  } else if (active_timing_ >= 0 && active_timing_ < int(timings_.size())) {
    Timing& t = timings_[active_timing_];
    t.start_s = start_s;
    t.end_s = end_s;
    t.start_ok = start_ok;
    t.end_ok = end_ok;
  } else {
    return;
  }
  update_timing_fields();
  update_controls_state();
  update_preview_labels();
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);
}

double BlurEditor::default_end_seconds() const {
  return duration_ > 0.0 ? duration_ : 1.0;
}

void BlurEditor::update_timing_fields() {
  updating_timing_ui_ = true;
  if (range_visible_) {
    set_time_entry(start_entry_, draft_start_);
    set_time_entry(end_entry_, draft_end_);
    set_entry_error(start_entry_, !draft_start_ok_);
    set_entry_error(end_entry_, !draft_end_ok_);
  } else if (active_timing_ >= 0 && active_timing_ < int(timings_.size())) {
    const Timing& t = timings_[active_timing_];
    set_time_entry(start_entry_, t.start_s);
    set_time_entry(end_entry_, t.end_s);
    set_entry_error(start_entry_, !t.start_ok);
    set_entry_error(end_entry_, !t.end_ok);
  } else {
    set_time_entry(start_entry_, 0.0);
    set_time_entry(end_entry_, 0.0);
    set_entry_error(start_entry_, false);
    set_entry_error(end_entry_, false);
  }
  updating_timing_ui_ = false;
}

void BlurEditor::on_time_entries_changed() {
  if (updating_timing_ui_) return;
  double s = 0.0, e = 0.0;
  const bool s_ok =
      start_entry_ && parse_time_text(gtk_entry_get_text(GTK_ENTRY(start_entry_)), s);
  const bool e_ok = end_entry_ && parse_time_text(gtk_entry_get_text(GTK_ENTRY(end_entry_)), e);
  set_entry_error(start_entry_, !s_ok);
  set_entry_error(end_entry_, !e_ok);

  if (range_visible_) {
    draft_start_ok_ = s_ok;
    draft_end_ok_ = e_ok;
    if (s_ok) draft_start_ = s;
    if (e_ok) draft_end_ = e;
    update_controls_state();
    update_preview_labels();
    if (preview_) gtk_widget_queue_draw(preview_);
    if (timeline_) gtk_widget_queue_draw(timeline_);
    return;
  }
  if (active_timing_ < 0 || active_timing_ >= int(timings_.size())) return;
  Timing& t = timings_[active_timing_];
  t.start_ok = s_ok;
  t.end_ok = e_ok;
  if (s_ok) t.start_s = s;
  if (e_ok) t.end_s = e;
  refresh_timings_ui();
  update_controls_state();
  update_preview_labels();
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);
}

void BlurEditor::set_time_from_playhead(bool start) {
  if (duration_ <= 0) return;
  const double at = std::clamp(preview_time_, 0.0, duration_);
  const double min_gap = std::min(0.001, std::max(1e-6, duration_ * 0.01));
  if (range_visible_) {
    if (start) {
      draft_start_ = std::clamp(at, 0.0, std::max(0.0, draft_end_ - min_gap));
      draft_start_ok_ = true;
      set_entry_error(start_entry_, false);
    } else {
      draft_end_ = std::clamp(at, std::min(duration_, draft_start_ + min_gap), duration_);
      draft_end_ok_ = true;
      set_entry_error(end_entry_, false);
    }
    updating_timing_ui_ = true;
    set_time_entry(start_entry_, draft_start_);
    set_time_entry(end_entry_, draft_end_);
    updating_timing_ui_ = false;
    update_controls_state();
    update_preview_labels();
    if (preview_) gtk_widget_queue_draw(preview_);
    if (timeline_) gtk_widget_queue_draw(timeline_);
    set_status(std::string(start ? "Start" : "End") + " set to " +
               format_time(start ? draft_start_ : draft_end_) +
               ". Click Put to use this time range.");
    return;
  }
  if (active_timing_ < 0 || active_timing_ >= int(timings_.size())) return;
  Timing& t = timings_[active_timing_];
  if (start) {
    t.start_s = at;
    t.start_ok = true;
  } else {
    t.end_s = at;
    t.end_ok = true;
  }
  update_timing_fields();
  refresh_timings_ui();
  update_controls_state();
  update_preview_labels();
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);
  set_status("Blur time #" + std::to_string(active_timing_ + 1) +
             (start ? " start" : " end") + " set to the playhead (" +
             format_time(at) + ").");
}

void BlurEditor::apply_full_range() {
  if (duration_ <= 0) return;
  if (range_visible_) {
    draft_start_ = 0.0;
    draft_end_ = duration_;
    draft_start_ok_ = draft_end_ok_ = true;
    update_timing_fields();
    update_controls_state();
    update_preview_labels();
    if (preview_) gtk_widget_queue_draw(preview_);
    if (timeline_) gtk_widget_queue_draw(timeline_);
    set_status("Range set to the whole video (0 → " + format_time(duration_) +
               "). Click Put to use it.");
    return;
  }
  if (active_timing_ < 0 || active_timing_ >= int(timings_.size())) {
    set_status("Pick a time with the S / E circles first", true);
    return;
  }
  Timing& t = timings_[active_timing_];
  t.start_s = 0.0;
  t.end_s = duration_;
  t.start_ok = t.end_ok = true;
  update_timing_fields();
  refresh_timings_ui();
  update_controls_state();
  update_preview_labels();
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);
  set_status("Blur time #" + std::to_string(active_timing_ + 1) +
             " now covers the whole video (0 → " + format_time(duration_) + ").");
}

void BlurEditor::add_timing() {
  if (!video_path_.empty() && duration_ > 0) {
    if (playing_) pause_preview();
    if (composing_) {
      composing_ = false;
      range_visible_ = false;
      draft_start_ok_ = draft_end_ok_ = true;
      draft_has_area_ = false;
      draft_x_ = draft_y_ = draft_w_ = draft_h_ = 0.0;
      update_timing_fields();
      refresh_timings_ui();
      update_controls_state();
      update_preview_labels();
      if (preview_) gtk_widget_queue_draw(preview_);
      if (timeline_) gtk_widget_queue_draw(timeline_);
      set_status("New blur time canceled.");
      return;
    }
    composing_ = true;
    range_visible_ = true;
    active_timing_ = -1;
    double start_at = std::clamp(preview_time_, 0.0, duration_);
    if (duration_ - start_at < 0.05) start_at = 0.0;
    draft_start_ = start_at;
    draft_end_ = duration_;
    draft_start_ok_ = draft_end_ok_ = true;
    draft_has_area_ = false;
    draft_x_ = draft_y_ = draft_w_ = draft_h_ = 0.0;
    update_timing_fields();
    refresh_timings_ui();
    update_controls_state();
    update_preview_labels();
    if (preview_) gtk_widget_queue_draw(preview_);
    if (timeline_) gtk_widget_queue_draw(timeline_);
    set_status("Drag the S and E circles under the video to pick the new blur time, and "
               "drag a box on the video for the area to blur, then click Put.");
  } else if (video_path_.empty()) {
    set_status("Choose a video first", true);
  } else {
    set_status("Video is still loading…", true);
  }
}

void BlurEditor::put_range() {
  if (duration_ <= 0 || !range_visible_) return;
  std::string err;
  if (!validate_draft(err)) {
    set_status("⚠ " + err, true);
    update_readiness();
    if (timeline_) gtk_widget_queue_draw(timeline_);
    return;
  }
  if (playing_) pause_preview();
  bool created = false;
  if (composing_ || active_timing_ < 0 || active_timing_ >= int(timings_.size())) {
    Timing t;
    t.start_s = draft_start_;
    t.end_s = draft_end_;
    if (draft_has_area_) {
      t.x = draft_x_;
      t.y = draft_y_;
      t.w = draft_w_;
      t.h = draft_h_;
      t.has_area = true;
    }
    timings_.push_back(t);
    active_timing_ = int(timings_.size()) - 1;
    composing_ = false;
    created = true;
  } else {
    Timing& t = timings_[active_timing_];
    t.start_s = draft_start_;
    t.end_s = draft_end_;
    t.start_ok = t.end_ok = true;
    if (t.has_area) {
      draft_x_ = t.x;
      draft_y_ = t.y;
      draft_w_ = t.w;
      draft_h_ = t.h;
      draft_has_area_ = true;
    }
  }
  range_visible_ = false;
  draft_start_ok_ = draft_end_ok_ = true;
  update_timing_fields();
  refresh_timings_ui();
  update_controls_state();

  const Timing& t = timings_[active_timing_];
  if (seek_debounce_id_) {
    g_source_remove(seek_debounce_id_);
    seek_debounce_id_ = 0;
  }
  preview_time_ = std::clamp(t.start_s, 0.0, std::max(0.0, duration_ - 0.001));
  if (seek_scale_) {
    syncing_ui_ = true;
    gtk_range_set_value(GTK_RANGE(seek_scale_), preview_time_);
    syncing_ui_ = false;
  }
  schedule_seek(preview_time_);
  update_preview_labels();
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);

  const std::string range =
      format_time(t.start_s) + " → " + format_time(t.end_s);
  if (created && t.has_area)
    set_status("✓ Blur time #" + std::to_string(active_timing_ + 1) + " added (" + range +
               ") with its blur box. Drag another box on the preview to change the area, "
               "or Save blurred copy.");
  else if (created)
    set_status("✓ Blur time #" + std::to_string(active_timing_ + 1) + " added (" + range +
               "). Now drag a box on the preview to choose what to blur.");
  else
    set_status("✓ Blur time #" + std::to_string(active_timing_ + 1) + " time updated (" +
               range + "). Drag a new box on the preview if you want a different area.");
}

void BlurEditor::remove_timing(int index) {
  if (index < 0 || index >= int(timings_.size())) return;
  timings_.erase(timings_.begin() + index);
  if (!composing_) {
    if (active_timing_ == index) {
      active_timing_ = -1;
      range_visible_ = false;
      draft_start_ok_ = draft_end_ok_ = true;
      draft_has_area_ = false;
      draft_x_ = draft_y_ = draft_w_ = draft_h_ = 0.0;
    } else if (active_timing_ > index) {
      --active_timing_;
    }
  }
  update_timing_fields();
  refresh_timings_ui();
  update_controls_state();
  update_preview_labels();
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);
  if (composing_)
    set_status("Blur time removed. Your new range is still open — click Put when ready.");
  else if (timings_.empty())
    set_status("No blur times left. Click “+ Add another blur time” to pick a new range.");
  else
    set_status("Blur time removed. Click a saved time to edit it, or add another.");
}

void BlurEditor::select_timing(int index) {
  if (index < 0 || index >= int(timings_.size())) return;
  if (playing_) pause_preview();
  composing_ = false;
  active_timing_ = index;
  const Timing& t = timings_[active_timing_];
  draft_start_ = t.start_s;
  draft_end_ = t.end_s;
  draft_start_ok_ = t.start_ok;
  draft_end_ok_ = t.end_ok;
  draft_has_area_ = t.has_area;
  draft_x_ = t.x;
  draft_y_ = t.y;
  draft_w_ = t.w;
  draft_h_ = t.h;
  range_visible_ = true;
  if (duration_ > 0 && t.start_ok && t.start_s >= 0.0 && t.start_s < duration_) {
    if (seek_debounce_id_) {
      g_source_remove(seek_debounce_id_);
      seek_debounce_id_ = 0;
    }
    preview_time_ = std::clamp(t.start_s, 0.0, std::max(0.0, duration_ - 0.001));
    if (seek_scale_) {
      syncing_ui_ = true;
      gtk_range_set_value(GTK_RANGE(seek_scale_), preview_time_);
      syncing_ui_ = false;
    }
    schedule_seek(preview_time_);
  }
  update_timing_fields();
  update_timing_selection_ui();
  update_controls_state();
  update_preview_labels();
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);
  set_status("Editing blur time #" + std::to_string(active_timing_ + 1) +
             " — drag the S / E circles and click Put to change its time, or drag a "
             "new box on the preview.");
}

void BlurEditor::clear_active_area() {
  if (composing_ && draft_has_area_) {
    draft_has_area_ = false;
    draft_x_ = draft_y_ = draft_w_ = draft_h_ = 0.0;
    update_controls_state();
    update_preview_labels();
    if (preview_) gtk_widget_queue_draw(preview_);
    if (timeline_) gtk_widget_queue_draw(timeline_);
    set_status("Cleared the box for the new blur time. Drag a new box on the preview "
               "before or after clicking Put.");
    return;
  }
  if (active_timing_ < 0 || active_timing_ >= int(timings_.size())) return;
  timings_[active_timing_].has_area = false;
  if (range_visible_) {
    draft_has_area_ = false;
    draft_x_ = draft_y_ = draft_w_ = draft_h_ = 0.0;
  }
  refresh_timings_ui();
  update_controls_state();
  update_preview_labels();
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);
  set_status("Cleared the blur box for blur time #" + std::to_string(active_timing_ + 1) +
             ". Drag a new box on the preview to blur again.");
}

bool BlurEditor::collect_rules(std::vector<BlurRule>& out, std::string& err) const {
  out.clear();
  if (timings_.empty()) {
    err = "Add a blur time with the S / E circles and Put, then drag a box on the preview";
    return false;
  }
  if (duration_ <= 0) {
    err = "Video is still loading";
    return false;
  }
  for (size_t i = 0; i < timings_.size(); ++i) {
    if (!validate_timing(i, err)) return false;
    const Timing& t = timings_[i];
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
  if (!path.empty()) open_video(path);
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
  composing_ = false;
  range_visible_ = false;
  draft_start_ = draft_end_ = 0.0;
  draft_start_ok_ = draft_end_ok_ = true;
  draft_has_area_ = false;
  draft_x_ = draft_y_ = draft_w_ = draft_h_ = 0.0;
  preview_time_ = 0.0;
  seek_target_ = -1.0;
  frame_pts_ns_.store(-1);
  duration_ = 0.0;
  duration_ready_ = false;
  dragging_ = false;
  timeline_dragging_ = false;
  timeline_drag_mode_ = 0;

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
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);

  if (!gst_is_initialized()) gst_init(nullptr, nullptr);
  playbin_ = gst_element_factory_make("playbin", "blurpreview");
  if (!playbin_) {
    err = "GStreamer playbin element is missing";
    return false;
  }

  GstElement* audio_sink = gst_element_factory_make("fakesink", nullptr);
  if (audio_sink) {
    g_object_set(audio_sink, "sync", FALSE, "async", FALSE, nullptr);
    gst_object_ref_sink(audio_sink);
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
  gst_object_ref_sink(bin);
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
    gst_video_frame_unmap(&vf);
    bool expected = false;
    if (redraw_queued_.compare_exchange_strong(expected, true))
      redraw_idle_id_.store(g_idle_add(redraw_idle_cb, this));
  }
}

gboolean BlurEditor::redraw_idle_cb(gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  ed->redraw_idle_id_.store(0);
  ed->redraw_queued_ = false;
  if (ed->playing_) {
    const gint64 pts = ed->frame_pts_ns_.load();
    if (pts >= 0)
      ed->preview_time_ = std::clamp(double(pts) / double(GST_SECOND), 0.0,
                                     std::max(0.0, ed->duration_));
  }
  ed->update_video_info();
  ed->update_preview_labels();
  if (ed->preview_) gtk_widget_queue_draw(ed->preview_);
  if (ed->timeline_) gtk_widget_queue_draw(ed->timeline_);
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
        if (ed->timeline_) gtk_widget_queue_draw(ed->timeline_);
        ed->set_status("Preview finished. Press Play to watch again, or Save blurred copy.");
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
    active_timing_ = -1;
    composing_ = true;
    range_visible_ = true;
    draft_start_ = 0.0;
    draft_end_ = duration_;
    draft_start_ok_ = draft_end_ok_ = true;
    draft_has_area_ = false;
    draft_x_ = draft_y_ = draft_w_ = draft_h_ = 0.0;
    update_timing_fields();
    refresh_timings_ui();
    set_status("Video loaded. Drag the S and E circles under the video to pick the blur "
               "time. Drag a box on the video for the area to blur (before or after Put), "
               "then click Put.");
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
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);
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
  if (seek_label_) {
    const std::string txt = format_time(preview_time_) + " / " + format_time(duration_);
    gtk_label_set_text(GTK_LABEL(seek_label_), txt.c_str());
  }
  if (moment_label_) {
    std::string text = "No blur at this moment";
    const char* cls = "muted";
    if (duration_ <= 0) {
      text = "No video loaded";
    } else {
      std::string active;
      for (size_t i = 0; i < timings_.size(); ++i) {
        const Timing& t = timings_[i];
        if (!t.has_area || !t.start_ok || !t.end_ok || t.end_s <= t.start_s) continue;
        if (preview_time_ + 1e-9 >= t.start_s && preview_time_ < t.end_s) {
          if (!active.empty()) active += ", ";
          active += "#" + std::to_string(i + 1);
        }
      }
      bool draft_active_now =
          composing_ && range_visible_ && draft_has_area_ && draft_start_ok_ &&
          draft_end_ok_ && draft_end_ > draft_start_ &&
          preview_time_ + 1e-9 >= draft_start_ && preview_time_ < draft_end_;
      if (!active.empty()) {
        text = "● Blur ON at this moment: blur time " + active;
        cls = "ok";
      } else if (draft_active_now) {
        text = "● Blur ON at this moment: new blur box preview — click Put to add this time";
        cls = "ok";
      } else if (timings_.empty()) {
        text = composing_ ? "No blur added yet — pick S → E, drag a box, and click Put"
                          : "No blur added yet — click “+ Add another blur time”";
      } else {
        text = "○ No blur at this moment — move to a saved blur time";
      }
    }
    gtk_label_set_text(GTK_LABEL(moment_label_), text.c_str());
    set_label_state(moment_label_, cls);
  }
  if (timeline_) gtk_widget_queue_draw(timeline_);
}

void BlurEditor::update_readiness() {
  if (!readiness_label_) return;
  std::string text;
  const char* cls = "muted";
  if (exporter_.busy()) {
    text = "Processing video…";
    cls = "muted";
  } else if (video_path_.empty()) {
    text = "Choose a video to start.";
    cls = "muted";
  } else if (duration_ <= 0) {
    text = "Loading video…";
    cls = "muted";
  } else if (composing_) {
    std::string err;
    if (!validate_draft(err)) {
      text = "⚠ " + err + " — fix it and click Put.";
      cls = "warn";
    } else if (draft_has_area_) {
      text = "New blur time: " + format_time(draft_start_) + " → " +
             format_time(draft_end_) +
             " with its blur box — click Put to add this time + area.";
      cls = "warn";
    } else {
      text = "New blur time: " + format_time(draft_start_) + " → " +
             format_time(draft_end_) +
             " — drag a blur box on the video (before or after Put), then click Put to "
             "add it, or Cancel new time.";
      cls = "warn";
    }
  } else if (timings_.empty()) {
    text = "⚠ No blur time yet — click “+ Add another blur time”, drag the S / E circles, "
           "click Put, then drag a box on the preview.";
    cls = "warn";
  } else if (editing_range_pending()) {
    std::string err;
    if (!validate_draft(err)) {
      text = "⚠ " + err + " — fix S / E and click Put.";
    } else {
      text = "⚠ Blur time #" + std::to_string(active_timing_ + 1) +
             " time changed — click Put to apply it before saving.";
    }
    cls = "warn";
  } else {
    size_t ready = 0;
    std::string first_err;
    for (size_t i = 0; i < timings_.size(); ++i) {
      std::string e;
      if (validate_timing(i, e))
        ++ready;
      else if (first_err.empty())
        first_err = e;
    }
    if (!first_err.empty()) {
      text = "⚠ " + first_err;
      cls = "warn";
    } else {
      text = "✓ Ready — " + std::to_string(ready) +
             (ready == 1 ? " blur time is set." : " blur times are set.") +
             " The blurred copy is saved next to the original; the original stays unchanged.";
      cls = "ok";
    }
  }
  gtk_label_set_text(GTK_LABEL(readiness_label_), text.c_str());
  set_label_state(readiness_label_, cls);
}

void BlurEditor::update_controls_state() {
  if (!choose_btn_) return;
  const bool b = exporter_.busy();
  const bool have = !video_path_.empty();
  const bool ready = have && duration_ > 0.0;
  const bool has_active = active_timing_ >= 0 && active_timing_ < int(timings_.size());
  const bool has_box =
      (composing_ && draft_has_area_) || (has_active && timings_[active_timing_].has_area);
  const bool time_controls = !b && ready && (range_visible_ || has_active);

  gtk_widget_set_sensitive(choose_btn_, !b);
  gtk_widget_set_sensitive(apply_btn_,
                           !b && ready && !composing_ && !editing_range_pending());
  gtk_widget_set_sensitive(add_timing_btn_, !b && ready);
  gtk_widget_set_sensitive(clear_btn_, !b && ready && has_box);
  gtk_widget_set_sensitive(put_btn_, !b && ready && range_visible_);
  gtk_widget_set_sensitive(seek_scale_, !b && ready);
  gtk_widget_set_sensitive(timeline_, !b && ready);
  gtk_widget_set_sensitive(timings_box_, !b);
  gtk_widget_set_sensitive(preview_, !b);
  gtk_widget_set_sensitive(play_btn_, !b && ready);
  gtk_widget_set_sensitive(preview_toggle_, !b);
  if (add_timing_btn_)
    gtk_button_set_label(GTK_BUTTON(add_timing_btn_),
                         composing_ ? "Cancel new time" : "+ Add another blur time");
  if (play_btn_)
    gtk_button_set_label(GTK_BUTTON(play_btn_), playing_ ? "⏸ Pause preview" : "▶ Play preview");
  for (GtkWidget* w : {start_entry_, end_entry_, set_start_btn_, set_end_btn_, full_range_btn_})
    gtk_widget_set_sensitive(w, time_controls);
  update_readiness();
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
    const char* msg =
        video_path_.empty()
            ? "Choose a video to add blur times."
            : (composing_
                   ? "No saved blur times yet. Drag the S / E circles above and click Put "
                     "to create the first one."
                   : "No blur times yet. Click “+ Add another blur time”, drag the S / E "
                     "circles and click Put.");
    GtkWidget* l = muted_label(msg);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_box_pack_start(GTK_BOX(timings_box_), l, FALSE, FALSE, 4);
  } else {
    updating_timing_ui_ = true;
    GSList* group = nullptr;
    for (size_t i = 0; i < timings_.size(); ++i) {
      const Timing& t = timings_[i];
      const bool selected = int(i) == active_timing_;
      GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      add_class(row, "timing-row");
      if (selected) add_class(row, "active-row");

      gchar* rlabel = g_strdup_printf("#%zu", i + 1);
      GtkWidget* rb = gtk_radio_button_new_with_label(group, rlabel);
      g_free(rlabel);
      group = gtk_radio_button_get_group(GTK_RADIO_BUTTON(rb));
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rb), selected);
      gtk_widget_set_valign(rb, GTK_ALIGN_CENTER);
      gtk_widget_set_tooltip_text(
          rb, "Click to select this blur time and show its S / E time circles for editing");
      g_object_set_data(G_OBJECT(rb), "index", GINT_TO_POINTER(int(i)));
      g_object_set_data(G_OBJECT(row), "radio", rb);
      g_signal_connect(rb, "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer d) {
        auto* self = static_cast<BlurEditor*>(d);
        if (self->updating_timing_ui_) return;
        const int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "index"));
        self->select_timing(idx);
      }), this);

      const bool time_bad = !t.start_ok || !t.end_ok || t.end_s <= t.start_s + 1e-9 ||
                            (duration_ > 0 && t.end_s > duration_ + 1e-3);
      const std::string range = (t.start_ok ? format_time(t.start_s) : std::string("start?")) +
                                "  →  " + (t.end_ok ? format_time(t.end_s) : std::string("end?"));

      GtkWidget* texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
      gtk_widget_set_hexpand(texts, TRUE);
      GtkWidget* range_lbl = gtk_label_new(range.c_str());
      gtk_label_set_xalign(GTK_LABEL(range_lbl), 0.0f);
      gtk_label_set_ellipsize(GTK_LABEL(range_lbl), PANGO_ELLIPSIZE_END);
      gtk_box_pack_start(GTK_BOX(texts), range_lbl, FALSE, FALSE, 0);

      std::string badge;
      const char* badge_cls = "muted";
      if (time_bad) {
        badge = "⚠ Check start / end time — click Edit time";
        badge_cls = "error";
      } else if (!t.has_area) {
        badge = "⚠ No blur box — drag one on the preview";
        badge_cls = "warn";
      } else if (vw > 0 && vh > 0) {
        badge = "✓ Blur box " + std::to_string(int(std::lround(t.w * vw))) + " × " +
                std::to_string(int(std::lround(t.h * vh))) + " px — ready";
        badge_cls = "ok";
      } else {
        badge = "✓ Blur box set — ready";
        badge_cls = "ok";
      }
      GtkWidget* badge_lbl = gtk_label_new(badge.c_str());
      gtk_label_set_xalign(GTK_LABEL(badge_lbl), 0.0f);
      gtk_label_set_ellipsize(GTK_LABEL(badge_lbl), PANGO_ELLIPSIZE_END);
      set_label_state(badge_lbl, badge_cls);
      gtk_box_pack_start(GTK_BOX(texts), badge_lbl, FALSE, FALSE, 0);

      std::string tip = "Click Edit time to show this time's S / E circles, then click Put "
                        "to apply a changed time. Drag a box on the preview to change its area.";
      if (t.has_area && vw > 0 && vh > 0)
        tip += " Box: " + std::to_string(int(std::lround(t.w * vw))) + " × " +
               std::to_string(int(std::lround(t.h * vh))) + " px at (" +
               std::to_string(int(std::lround(t.x * vw))) + ", " +
               std::to_string(int(std::lround(t.y * vh))) + ").";
      gtk_widget_set_tooltip_text(row, tip.c_str());

      GtkWidget* actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
      GtkWidget* edit = gtk_button_new_with_label("Edit time");
      add_class(edit, "small");
      gtk_widget_set_valign(edit, GTK_ALIGN_CENTER);
      gtk_widget_set_tooltip_text(
          edit, "Show the S / E circles to change this blur time, then click Put");
      g_object_set_data(G_OBJECT(edit), "index", GINT_TO_POINTER(int(i)));
      g_signal_connect(edit, "clicked", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
        auto* self = static_cast<BlurEditor*>(d);
        const int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "index"));
        self->select_timing(idx);
      }), this);

      GtkWidget* rm = gtk_button_new_with_label("Remove");
      add_class(rm, "small");
      gtk_widget_set_valign(rm, GTK_ALIGN_CENTER);
      g_object_set_data(G_OBJECT(rm), "index", GINT_TO_POINTER(int(i)));
      g_signal_connect(rm, "clicked", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
        auto* self = static_cast<BlurEditor*>(d);
        const int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "index"));
        self->remove_timing(idx);
      }), this);
      gtk_box_pack_start(GTK_BOX(actions), edit, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(actions), rm, FALSE, FALSE, 0);

      gtk_box_pack_start(GTK_BOX(row), rb, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(row), texts, TRUE, TRUE, 0);
      gtk_box_pack_end(GTK_BOX(row), actions, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(timings_box_), row, FALSE, FALSE, 0);
    }
    updating_timing_ui_ = false;
  }
  gtk_widget_show_all(timings_box_);
}

void BlurEditor::update_timing_selection_ui() {
  if (!timings_box_) return;
  updating_timing_ui_ = true;
  GList* children = gtk_container_get_children(GTK_CONTAINER(timings_box_));
  for (GList* it = children; it; it = it->next) {
    GtkWidget* row = GTK_WIDGET(it->data);
    GtkWidget* rb = GTK_WIDGET(g_object_get_data(G_OBJECT(row), "radio"));
    if (!rb) continue;
    const int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(rb), "index"));
    GtkStyleContext* c = gtk_widget_get_style_context(row);
    if (idx == active_timing_) {
      gtk_style_context_add_class(c, "active-row");
    } else {
      gtk_style_context_remove_class(c, "active-row");
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rb), idx == active_timing_);
  }
  g_list_free(children);
  updating_timing_ui_ = false;
}

bool BlurEditor::preview_rect(int W, int H, double& dx, double& dy, double& dw,
                              double& dh) const {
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
  bool have_frame = false;
  if (has) {
    std::lock_guard<std::mutex> lk(ed->frame_mu_);
    vw = ed->frame_w_;
    vh = ed->frame_h_;
    have_frame = ed->have_frame_ && vw > 0 && vh > 0;
  }

  // Rules whose blur is visible at the current preview moment.
  std::vector<size_t> active_rules;
  bool draft_rule = false;
  if (has && have_frame && ed->show_blur_preview_) {
    for (size_t i = 0; i < ed->timings_.size(); ++i) {
      const Timing& t = ed->timings_[i];
      if (!t.has_area || !t.start_ok || !t.end_ok || t.end_s <= t.start_s) continue;
      if (ed->preview_time_ + 1e-9 >= t.start_s && ed->preview_time_ < t.end_s)
        active_rules.push_back(i);
    }
    draft_rule = ed->composing_ && ed->range_visible_ && ed->draft_has_area_ &&
                 ed->draft_start_ok_ && ed->draft_end_ok_ &&
                 ed->draft_end_ > ed->draft_start_ &&
                 ed->preview_time_ + 1e-9 >= ed->draft_start_ &&
                 ed->preview_time_ < ed->draft_end_;
  }

  if (has && have_frame && (!active_rules.empty() || draft_rule)) {
    std::vector<uint8_t> img;
    {
      std::lock_guard<std::mutex> lk(ed->frame_mu_);
      if (ed->have_frame_ && ed->frame_w_ == vw && ed->frame_h_ == vh) img = ed->frame_;
    }
    if (!img.empty()) {
      cairo_surface_t* surf =
          cairo_image_surface_create_for_data(img.data(), CAIRO_FORMAT_RGB24, vw, vh, vw * 4);
      for (size_t idx : active_rules) {
        const Timing& t = ed->timings_[idx];
        const int bx = int(std::lround(t.x * vw));
        const int by = int(std::lround(t.y * vh));
        const int bw = int(std::lround(t.w * vw));
        const int bh = int(std::lround(t.h * vh));
        if (bw >= 2 && bh >= 2) blur_surface_region(surf, bx, by, bw, bh, 0);
      }
      if (draft_rule) {
        const int bx = int(std::lround(ed->draft_x_ * vw));
        const int by = int(std::lround(ed->draft_y_ * vh));
        const int bw = int(std::lround(ed->draft_w_ * vw));
        const int bh = int(std::lround(ed->draft_h_ * vh));
        if (bw >= 2 && bh >= 2) blur_surface_region(surf, bx, by, bw, bh, 0);
      }
      cairo_save(cr);
      cairo_rectangle(cr, dx, dy, dw, dh);
      cairo_clip(cr);
      cairo_translate(cr, dx, dy);
      cairo_scale(cr, dw / vw, dh / vh);
      cairo_set_source_surface(cr, surf, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
      cairo_paint(cr);
      cairo_restore(cr);
      cairo_surface_destroy(surf);
    }
  } else if (has) {
    std::lock_guard<std::mutex> lk(ed->frame_mu_);
    vw = ed->frame_w_;
    vh = ed->frame_h_;
    if (ed->have_frame_ && ed->frame_w_ > 0 && ed->frame_h_ > 0) {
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

  auto draw_box = [&](double rx, double ry, double rw, double rh, bool active_now,
                      bool selected, const std::string& label, bool dragging) {
    const double x = dx + rx * dw, y = dy + ry * dh;
    const double bw = rw * dw, bh = rh * dh;
    if (selected || dragging) {
      cairo_set_source_rgba(cr, 1, 1, 1, 0.07);
      cairo_rectangle(cr, x, y, bw, bh);
      cairo_fill(cr);
    }
    double r = 0.52, g = 0.58, b = 0.95;
    if (dragging) {
      r = 0.96; g = 0.66; b = 0.26;
    } else if (active_now) {
      r = 0.90; g = 0.28; b = 0.30;
    } else if (selected) {
      r = 0.95; g = 0.72; b = 0.35;
    }
    cairo_set_source_rgba(cr, r, g, b, (active_now || selected || dragging) ? 1.0 : 0.65);
    cairo_set_line_width(cr, (selected || dragging) ? 2.2 : 1.5);
    if (!dragging) {
      double dash[] = {7.0, 4.0};
      cairo_set_dash(cr, dash, 2, 0.0);
    } else {
      cairo_set_dash(cr, nullptr, 0, 0.0);
    }
    cairo_rectangle(cr, x + 0.5, y + 0.5, bw - 1, bh - 1);
    cairo_stroke(cr);
    cairo_set_dash(cr, nullptr, 0, 0.0);
    if (!label.empty()) {
      cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
      cairo_set_font_size(cr, 11);
      cairo_text_extents_t ext;
      cairo_text_extents(cr, label.c_str(), &ext);
      double ty = y > ext.height + 16 ? y - ext.height - 10 : y + bh + 6;
      if (ty + ext.height + 8 > dy + dh) ty = std::max(dy + 4, y - ext.height - 10);
      draw_label_chip(cr, x, ty, label);
    }
  };

  // Inactive boxes first, selected box on top.
  for (int pass = 0; pass < 2; ++pass) {
    for (size_t i = 0; i < ed->timings_.size(); ++i) {
      const Timing& t = ed->timings_[i];
      if (!t.has_area) continue;
      const bool selected = int(i) == ed->active_timing_;
      if ((pass == 0) == selected) continue;
      const bool active_now =
          t.start_ok && t.end_ok && t.end_s > t.start_s &&
          ed->preview_time_ + 1e-9 >= t.start_s && ed->preview_time_ < t.end_s;
      std::string lbl = "#" + std::to_string(i + 1);
      if (active_now)
        lbl += ed->show_blur_preview_ ? " · blurred" : " · blur here";
      else if (selected)
        lbl += " · outside its time";
      if (vw > 0 && vh > 0)
        lbl += " · " + std::to_string(int(std::lround(t.w * vw))) + "×" +
               std::to_string(int(std::lround(t.h * vh)));
      draw_box(t.x, t.y, t.w, t.h, active_now, selected, lbl, false);
    }
  }

  if (ed->composing_ && ed->range_visible_ && ed->draft_has_area_ && vw > 0 && vh > 0) {
    const bool active_now =
        ed->draft_start_ok_ && ed->draft_end_ok_ &&
        ed->draft_end_ > ed->draft_start_ &&
        ed->preview_time_ + 1e-9 >= ed->draft_start_ &&
        ed->preview_time_ < ed->draft_end_;
    std::string lbl = "#new";
    if (active_now)
      lbl += ed->show_blur_preview_ ? " · blurred" : " · blur here";
    else
      lbl += " · outside its time";
    lbl += " · " + std::to_string(int(std::lround(ed->draft_w_ * vw))) + "×" +
           std::to_string(int(std::lround(ed->draft_h_ * vh)));
    draw_box(ed->draft_x_, ed->draft_y_, ed->draft_w_, ed->draft_h_, active_now, true,
             lbl, false);
  }

  if (ed->dragging_) {
    const double l = std::min(ed->drag_x0_, ed->drag_x1_);
    const double t = std::min(ed->drag_y0_, ed->drag_y1_);
    const double rw = std::fabs(ed->drag_x1_ - ed->drag_x0_);
    const double rh = std::fabs(ed->drag_y1_ - ed->drag_y0_);
    if (rw > 0 && rh > 0) {
      std::string lbl = std::to_string(int(std::lround(rw * vw))) + " × " +
                        std::to_string(int(std::lround(rh * vh)));
      draw_box(l, t, rw, rh, true, true, lbl, true);
    }
  }

  // Onboarding hint inside the preview when the active blur time has no box.
  const bool active_no_box =
      !ed->composing_ && ed->active_timing_ >= 0 &&
      ed->active_timing_ < int(ed->timings_.size()) &&
      !ed->timings_[ed->active_timing_].has_area;
  const bool draft_no_box =
      ed->composing_ && ed->range_visible_ && !ed->draft_has_area_;
  if (!ed->dragging_ && (active_no_box || draft_no_box)) {
    const char* hint = ed->composing_ ? "Drag a box over what to hide, then click Put"
                                      : "Drag a box over what you want to hide";
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, hint, &ext);
    const double pw = ext.width + 20;
    const double ph = ext.height + 12;
    const double px = dx + (dw - pw) / 2.0;
    const double py = dy + dh - ph - 12;
    cairo_set_source_rgba(cr, 0.06, 0.06, 0.07, 0.82);
    rounded_rect(cr, px, py, pw, ph, 7);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.96, 0.97, 1.0);
    cairo_move_to(cr, px + 10 - ext.x_bearing, py + 6 - ext.y_bearing);
    cairo_show_text(cr, hint);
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
  const bool has_active =
      ed->active_timing_ >= 0 && ed->active_timing_ < int(ed->timings_.size());
  const bool can_drag = (ed->composing_ && ed->range_visible_) || has_active;
  if (!can_drag) {
    ed->set_status(ed->composing_
                       ? "Click Put first to add the blur time, then drag a box on the preview."
                       : "Select a blur time or add a new one first, then drag a box on the preview.",
                   true);
    return TRUE;
  }
  if (ed->playing_) ed->pause_preview();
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
  gchar* hint =
      ed->composing_
          ? g_strdup("Drag to size the blur box for the new blur time, then release.")
          : g_strdup_printf("Drag to size the blur box for blur time #%d, then release.",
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
  const bool composing_draft = composing_ && range_visible_;
  const bool has_active =
      active_timing_ >= 0 && active_timing_ < int(timings_.size());
  if (!composing_draft && !has_active) {
    set_status("Click Put to add or select a blur time first, then drag a box on the preview",
               true);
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
    set_status("Box is too small — drag a larger box on the preview.", true);
    return;
  }

  if (composing_draft) {
    draft_x_ = l;
    draft_y_ = t;
    draft_w_ = w;
    draft_h_ = h;
    draft_has_area_ = true;
    update_controls_state();
    update_preview_labels();
    if (preview_) gtk_widget_queue_draw(preview_);
    if (timeline_) gtk_widget_queue_draw(timeline_);
    std::string terr;
    const bool time_ok = validate_draft(terr);
    std::string msg = "✓ Blur box set for the new blur time (" +
                      std::to_string(int(std::lround(w * vw))) + " × " +
                      std::to_string(int(std::lround(h * vh))) + " px).";
    if (!time_ok)
      msg += " Fix the time first: " + terr + ".";
    else
      msg += " Click Put to save this time range + blur area.";
    set_status(msg, !time_ok);
    return;
  }

  Timing& tm = timings_[active_timing_];
  tm.x = l;
  tm.y = t;
  tm.w = w;
  tm.h = h;
  tm.has_area = true;
  if (range_visible_) {
    draft_x_ = l;
    draft_y_ = t;
    draft_w_ = w;
    draft_h_ = h;
    draft_has_area_ = true;
  }
  refresh_timings_ui();
  update_controls_state();
  update_preview_labels();
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);

  const std::string name = "Blur time #" + std::to_string(active_timing_ + 1);
  std::string terr;
  bool time_ok =
      validate_range_values(tm.start_s, tm.end_s, tm.start_ok, tm.end_ok, name, terr);
  std::string msg = "Blur box set for blur time #" + std::to_string(active_timing_ + 1) +
                    " (" + std::to_string(int(std::lround(w * vw))) + " × " +
                    std::to_string(int(std::lround(h * vh))) + " px).";
  bool error = false;
  if (!time_ok) {
    msg += " Fix the time: " + terr;
    error = true;
  } else if (editing_range_pending()) {
    msg += " Click Put to apply the changed time range before saving.";
  } else if (range_visible_) {
    msg += " Click Put to finish this time range.";
  } else {
    msg += " It applies " + format_time(tm.start_s) + " → " + format_time(tm.end_s) +
           ". Press Play to check, then Save blurred copy.";
  }
  set_status(msg, error);
}

double BlurEditor::timeline_x_to_time(double x) const {
  if (duration_ <= 0.0) return 0.0;
  const double W = timeline_ ? double(gtk_widget_get_allocated_width(timeline_)) : 0.0;
  const double span = std::max(1.0, W - 2.0 * kTimelinePad);
  return std::clamp((x - kTimelinePad) / span, 0.0, 1.0) * duration_;
}

double BlurEditor::timeline_time_to_x(double t, double W) const {
  const double span = std::max(1.0, W - 2.0 * kTimelinePad);
  if (duration_ <= 0.0) return kTimelinePad;
  return kTimelinePad + std::clamp(t / duration_, 0.0, 1.0) * span;
}

gboolean BlurEditor::on_timeline_draw(GtkWidget* w, cairo_t* cr, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  const double W = double(gtk_widget_get_allocated_width(w));
  const double H = double(gtk_widget_get_allocated_height(w));
  if (W < 4 || H < 4) return TRUE;
  const double x0 = kTimelinePad;
  const double span = std::max(1.0, W - 2.0 * kTimelinePad);

  // Top lane: saved blur times across the whole video.
  cairo_set_source_rgb(cr, 0.10, 0.11, 0.14);
  rounded_rect(cr, x0, kTimelineBarY, span, kTimelineBarH, 6.0);
  cairo_fill(cr);

  if (ed->duration_ > 0.0) {
    for (int pass = 0; pass < 2; ++pass) {
      for (size_t i = 0; i < ed->timings_.size(); ++i) {
        const BlurEditor::Timing& t = ed->timings_[i];
        const bool selected = int(i) == ed->active_timing_;
        if ((pass == 0) == selected) continue;
        if (!t.start_ok || !t.end_ok) continue;
        const double s = std::clamp(t.start_s, 0.0, ed->duration_);
        const double e = std::clamp(t.end_s, 0.0, ed->duration_);
        if (e <= s + 1e-9) continue;
        const double xs = ed->timeline_time_to_x(s, W);
        const double xe = ed->timeline_time_to_x(e, W);
        const double bw = std::max(2.0, xe - xs);
        std::string err;
        const bool ok = ed->validate_timing(i, err);
        double r = 0.27, g = 0.73, b = 0.47;
        if (!ok) {
          if (!t.has_area) {
            r = 0.96; g = 0.65; b = 0.14;
          } else {
            r = 0.90; g = 0.28; b = 0.30;
          }
        }
        const double alpha = selected ? 0.95 : 0.45;
        cairo_set_source_rgba(cr, r, g, b, alpha);
        const double by = selected ? kTimelineBarY : kTimelineBarY + 2.5;
        const double bh = selected ? kTimelineBarH : kTimelineBarH - 5.0;
        rounded_rect(cr, xs, by, bw, bh, 3.5);
        cairo_fill(cr);
        if (selected) {
          cairo_set_source_rgba(cr, 1, 1, 1, 0.6);
          cairo_set_line_width(cr, 1.0);
          rounded_rect(cr, xs + 0.5, by + 0.5, std::max(1.0, bw - 1.0), bh - 1.0, 3.0);
          cairo_stroke(cr);
        }
      }
    }
    const double px =
        ed->timeline_time_to_x(std::clamp(ed->preview_time_, 0.0, ed->duration_), W);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.95);
    cairo_set_line_width(cr, 1.5);
    cairo_move_to(cr, px, 2.0);
    cairo_line_to(cr, px, kTimelineBarY + kTimelineBarH + 4.0);
    cairo_stroke(cr);
    cairo_arc(cr, px, kTimelineBarY + kTimelineBarH / 2.0, 2.6, 0.0, 2.0 * kPi);
    cairo_fill(cr);
  }

  auto draw_centered = [&](const std::string& s, double cx, double baseline) {
    cairo_text_extents_t ext;
    cairo_text_extents(cr, s.c_str(), &ext);
    const double tx = std::clamp(cx - ext.width / 2.0 - ext.x_bearing, 2.0,
                                 std::max(2.0, W - ext.width - 2.0));
    cairo_move_to(cr, tx, baseline);
    cairo_show_text(cr, s.c_str());
  };

  // Lower lane: the two draggable S / E circles and the colored range line.
  if (ed->duration_ > 0.0 && ed->range_visible_) {
    const bool valid = ed->draft_start_ok_ && ed->draft_end_ok_ &&
                       ed->draft_end_ > ed->draft_start_ + 1e-9 &&
                       ed->draft_end_ <= ed->duration_ + 1e-3;
    const double xs = ed->timeline_time_to_x(ed->draft_start_, W);
    const double xe = ed->timeline_time_to_x(ed->draft_end_, W);

    if (xe > xs + 0.5) {
      cairo_pattern_t* pat = cairo_pattern_create_linear(xs, 0.0, xe, 0.0);
      if (valid) {
        cairo_pattern_add_color_stop_rgb(pat, 0.0, 0.24, 0.65, 1.0);
        cairo_pattern_add_color_stop_rgb(pat, 1.0, 0.82, 0.49, 1.0);
      } else {
        cairo_pattern_add_color_stop_rgb(pat, 0.0, 0.90, 0.28, 0.30);
        cairo_pattern_add_color_stop_rgb(pat, 1.0, 0.90, 0.28, 0.30);
      }
      cairo_set_source(cr, pat);
      cairo_set_line_width(cr, 5.0);
      cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
      cairo_move_to(cr, xs, kTimelineRangeY);
      cairo_line_to(cr, xe, kTimelineRangeY);
      cairo_stroke(cr);
      cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
      cairo_pattern_destroy(pat);
    }

    auto draw_handle = [&](double x, const char* letter, double r, double g, double b) {
      if (!valid) {
        r = 0.90; g = 0.28; b = 0.30;
      }
      cairo_arc(cr, x, kTimelineRangeY, kHandleR + 2.0, 0.0, 2.0 * kPi);
      cairo_set_source_rgba(cr, 1, 1, 1, 0.95);
      cairo_fill(cr);
      cairo_arc(cr, x, kTimelineRangeY, kHandleR, 0.0, 2.0 * kPi);
      cairo_set_source_rgb(cr, r, g, b);
      cairo_fill(cr);
      cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
      cairo_set_font_size(cr, 11.0);
      cairo_text_extents_t ext;
      cairo_text_extents(cr, letter, &ext);
      cairo_set_source_rgb(cr, 1, 1, 1);
      cairo_move_to(cr, x - ext.width / 2.0 - ext.x_bearing,
                    kTimelineRangeY - ext.height / 2.0 - ext.y_bearing);
      cairo_show_text(cr, letter);
    };
    draw_handle(xs, "S", 0.24, 0.65, 1.0);
    draw_handle(xe, "E", 0.82, 0.49, 1.0);

    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 10.0);
    const std::string s_txt = "Start " + ed->format_time(ed->draft_start_);
    const std::string e_txt = "End " + ed->format_time(ed->draft_end_);
    cairo_text_extents_t se, ee;
    cairo_text_extents(cr, s_txt.c_str(), &se);
    cairo_text_extents(cr, e_txt.c_str(), &ee);
    const double baseline = kTimelineRangeY + 32.0;
    if (std::fabs(xe - xs) < (se.width + ee.width) / 2.0 + 16.0) {
      const std::string both = "S " + ed->format_time(ed->draft_start_) + "  →  E " +
                               ed->format_time(ed->draft_end_);
      cairo_set_source_rgba(cr, 0.85, 0.87, 0.92, 0.95);
      draw_centered(both, W / 2.0, baseline);
    } else {
      cairo_set_source_rgba(cr, 0.62, 0.80, 1.0, 0.95);
      draw_centered(s_txt, xs, baseline);
      cairo_set_source_rgba(cr, 0.90, 0.72, 1.0, 0.95);
      draw_centered(e_txt, xe, baseline);
    }
  } else if (ed->duration_ > 0.0) {
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 10.0);
    cairo_set_source_rgba(cr, 0.55, 0.57, 0.62, 0.9);
    const std::string hint =
        ed->active_timing_ >= 0
            ? "Time saved — drag a box on the preview, or click Edit time to change S / E."
            : "Click “+ Add another blur time” to pick the next time range.";
    draw_centered(hint, W / 2.0, kTimelineRangeY + 4.0);
  }

  if (ed->duration_ > 0.0) {
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 9.5);
    cairo_set_source_rgba(cr, 0.55, 0.57, 0.62, 0.9);
    cairo_move_to(cr, x0, H - 5.0);
    cairo_show_text(cr, "0:00");
    const std::string dur = ed->format_time(ed->duration_);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, dur.c_str(), &ext);
    cairo_move_to(cr, W - x0 - ext.width, H - 5.0);
    cairo_show_text(cr, dur.c_str());
  }
  return TRUE;
}

gboolean BlurEditor::on_timeline_press(GtkWidget* w, GdkEventButton* e, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  if (e->button != 1 || ed->duration_ <= 0 || ed->exporter_.busy()) return TRUE;
  const double W = double(gtk_widget_get_allocated_width(w));
  if (W <= 2.0 * kTimelinePad + 2.0) return TRUE;
  if (ed->playing_) ed->pause_preview();
  ed->timeline_dragging_ = false;
  ed->timeline_drag_mode_ = 0;

  // 1) Clicking a saved blur-time bar selects it for editing (shows its S / E circles).
  if (e->y <= kTimelineBarY + kTimelineBarH + 12.0) {
    int found = -1;
    double best_width = 1e30;
    for (size_t i = 0; i < ed->timings_.size(); ++i) {
      const BlurEditor::Timing& t = ed->timings_[i];
      if (!t.start_ok || !t.end_ok) continue;
      const double s = std::clamp(t.start_s, 0.0, ed->duration_);
      const double en = std::clamp(t.end_s, 0.0, ed->duration_);
      if (en <= s + 1e-9) continue;
      const double xs = ed->timeline_time_to_x(s, W);
      const double xe = std::max(xs + 2.0, ed->timeline_time_to_x(en, W));
      if (e->x >= xs - 2.0 && e->x <= xe + 2.0) {
        const double width = xe - xs;
        if (found < 0 || width < best_width) {
          found = int(i);
          best_width = width;
        }
      }
    }
    if (found >= 0) {
      ed->select_timing(found);
      return TRUE;
    }
  }

  // 2) Dragging the S / E circles under the video.
  if (ed->range_visible_ && e->y >= 30.0 && e->y <= 94.0) {
    const double xs = ed->timeline_time_to_x(ed->draft_start_, W);
    const double xe = ed->timeline_time_to_x(ed->draft_end_, W);
    const double ds = std::hypot(e->x - xs, e->y - kTimelineRangeY);
    const double de = std::hypot(e->x - xe, e->y - kTimelineRangeY);
    const double hit_r = kHandleR + 8.0;
    if (ds <= hit_r || de <= hit_r) {
      ed->timeline_dragging_ = true;
      ed->timeline_drag_mode_ = ds <= de ? 1 : 2;
      ed->timeline_drag_range_to(e->x);
      return TRUE;
    }
  }

  // 3) Anywhere else on the timeline moves the preview playhead.
  ed->timeline_dragging_ = true;
  ed->timeline_drag_mode_ = 0;
  ed->timeline_seek_to(e->x);
  return TRUE;
}

gboolean BlurEditor::on_timeline_motion(GtkWidget* w, GdkEventMotion* e, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  (void)w;
  if (!ed->timeline_dragging_) return TRUE;
  if (ed->timeline_drag_mode_ == 0)
    ed->timeline_seek_to(e->x);
  else
    ed->timeline_drag_range_to(e->x);
  return TRUE;
}

gboolean BlurEditor::on_timeline_release(GtkWidget* w, GdkEventButton* e, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  (void)w;
  if (e->button != 1) return TRUE;
  if (ed->timeline_dragging_ && ed->timeline_drag_mode_ != 0 && ed->duration_ > 0.0) {
    ed->set_status("Time range: Start " + ed->format_time(ed->draft_start_) +
                   "  →  End " + ed->format_time(ed->draft_end_) +
                   ". Click Put to use this time.");
  }
  ed->timeline_dragging_ = false;
  ed->timeline_drag_mode_ = 0;
  return TRUE;
}

void BlurEditor::timeline_drag_range_to(double x) {
  if (!range_visible_ || duration_ <= 0.0) return;
  const double t = timeline_x_to_time(x);
  const double min_gap = std::min(0.001, std::max(1e-6, duration_ * 0.01));
  if (timeline_drag_mode_ == 1) {
    draft_start_ = std::clamp(t, 0.0, std::max(0.0, draft_end_ - min_gap));
    draft_start_ok_ = true;
    preview_time_ = draft_start_;
  } else if (timeline_drag_mode_ == 2) {
    draft_end_ = std::clamp(t, std::min(duration_, draft_start_ + min_gap), duration_);
    draft_end_ok_ = true;
    preview_time_ = draft_end_;
  } else {
    return;
  }
  updating_timing_ui_ = true;
  set_time_entry(start_entry_, draft_start_);
  set_time_entry(end_entry_, draft_end_);
  set_entry_error(start_entry_, false);
  set_entry_error(end_entry_, false);
  updating_timing_ui_ = false;
  if (seek_scale_) {
    syncing_ui_ = true;
    gtk_range_set_value(GTK_RANGE(seek_scale_),
                        std::clamp(preview_time_, 0.0, std::max(0.0, duration_)));
    syncing_ui_ = false;
  }
  schedule_seek(preview_time_);
  update_controls_state();
  update_preview_labels();
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);
}

void BlurEditor::timeline_seek_to(double x) {
  if (!timeline_ || duration_ <= 0) return;
  const double W = double(gtk_widget_get_allocated_width(timeline_));
  if (W <= 2.0 * kTimelinePad) return;
  preview_time_ = timeline_x_to_time(x);
  if (seek_scale_) {
    syncing_ui_ = true;
    gtk_range_set_value(GTK_RANGE(seek_scale_), preview_time_);
    syncing_ui_ = false;
  }
  update_preview_labels();
  schedule_seek(preview_time_);
  if (preview_) gtk_widget_queue_draw(preview_);
  if (timeline_) gtk_widget_queue_draw(timeline_);
}

gboolean BlurEditor::on_seek_changed(GtkRange* r, gpointer self) {
  auto* ed = static_cast<BlurEditor*>(self);
  if (ed->syncing_ui_) return FALSE;
  ed->preview_time_ = gtk_range_get_value(r);
  ed->update_preview_labels();
  ed->schedule_seek(ed->preview_time_);
  if (ed->preview_) gtk_widget_queue_draw(ed->preview_);
  if (ed->timeline_) gtk_widget_queue_draw(ed->timeline_);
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
    set_status("Preview paused. Drag on the timeline to check any moment, then save.");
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
  set_status("Playing preview — the blurred areas are shown as they will be saved.");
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
  if (timeline_) gtk_widget_queue_draw(timeline_);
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
  if (duration_ <= 0) {
    set_status("Video is still loading…", true);
    return;
  }
  if (composing_) {
    set_status("Click Put to add the new blur time first, or click Cancel new time.", true);
    return;
  }
  if (editing_range_pending()) {
    set_status("Click Put to apply the changed time for blur time #" +
                   std::to_string(active_timing_ + 1) + " before saving.",
               true);
    return;
  }
  std::vector<BlurRule> rules;
  std::string err;
  if (!collect_rules(rules, err)) {
    for (size_t i = 0; i < timings_.size(); ++i) {
      std::string e;
      if (!validate_timing(i, e)) {
        select_timing(int(i));
        break;
      }
    }
    set_status(err, true);
    update_readiness();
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
  gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), "Blurring… 0%");
  set_status("Blurring video — applying " + std::to_string(rules.size()) +
             " blur time(s). Keep this app open until it finishes.");
  const int q = quality_ ? quality_() : 1;
  bool started = exporter_.start(
      video_path_, out, mkv, rules, q,
      [this](bool ok, const std::string& path, const std::string& e,
             const std::vector<uint64_t>& frames) {
        finish_export(ok, path, e, frames);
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
    gchar* t = g_strdup_printf("Blurring… %d%%", int(p * 100));
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), t);
    g_free(t);
  } else {
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), "Blurring…");
  }
}

void BlurEditor::finish_export(bool ok, const std::string& output, const std::string& err,
                               const std::vector<uint64_t>& frames_blurred) {
  if (progress_) {
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress_), ok ? 1.0 : 0.0);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_), ok ? "✓ Saved" : "Blur failed");
  }

  size_t missed = 0;
  std::string details;
  if (ok) {
    for (size_t i = 0; i < timings_.size(); ++i) {
      const Timing& t = timings_[i];
      const uint64_t n = i < frames_blurred.size() ? frames_blurred[i] : 0;
      details += "Blur time #" + std::to_string(i + 1) + "  (" + format_time(t.start_s) +
                 " → " + format_time(t.end_s) + "):  ";
      if (n == 0) {
        ++missed;
        details += "⚠ 0 frames blurred — its time range may not overlap any video frame.\n";
      } else {
        details += "✓ blurred " + std::to_string(n) + (n == 1 ? " frame" : " frames") + "\n";
      }
    }
    gchar* b = g_path_get_basename(output.c_str());
    if (missed == 0) {
      set_status("✓ Blur saved: " + std::string(b ? b : output) + " — all " +
                 std::to_string(timings_.size()) + " blur time(s) applied.");
    } else {
      set_status("Blur saved, but " + std::to_string(missed) +
                     " blur time(s) did not blur any frame — check the warning.",
                 true);
    }
    g_free(b);
  } else {
    set_status("Blur failed: " + err, true);
  }
  update_controls_state();
  if (on_changed) on_changed();

  GtkWidget* top = page_ ? gtk_widget_get_toplevel(page_) : nullptr;
  GtkWindow* parent = (top && GTK_IS_WINDOW(top)) ? GTK_WINDOW(top) : nullptr;
  if (ok) {
    const bool warning = missed > 0;
    GtkWidget* dlg = gtk_message_dialog_new(
        parent, GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        warning ? GTK_MESSAGE_WARNING : GTK_MESSAGE_INFO, GTK_BUTTONS_NONE,
        warning ? "Blur Saved — Check Warnings" : "Blur Saved Successfully");
    gtk_window_set_title(GTK_WINDOW(dlg), warning ? "Check Blur Result" : "Blur Ready");
    std::string secondary = "Saved blurred copy:\n" + output + "\n\n" + details +
                            "\nThe original video was left unchanged.";
    if (warning)
      secondary += "\nTip: edit the timing with 0 frames and save again.";
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", secondary.c_str());
    gtk_dialog_add_button(GTK_DIALOG(dlg), "▶ Play video", 2);
    gtk_dialog_add_button(GTK_DIALOG(dlg), "Open folder", 1);
    gtk_dialog_add_button(GTK_DIALOG(dlg), "Done", GTK_RESPONSE_OK);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint response, gpointer) {
      const char* out = static_cast<const char*>(g_object_get_data(G_OBJECT(d), "out"));
      if (out) {
        if (response == 2) {
          gchar* uri = g_filename_to_uri(out, nullptr, nullptr);
          if (uri) {
            g_app_info_launch_default_for_uri(uri, nullptr, nullptr);
            g_free(uri);
          }
        } else if (response == 1) {
          gchar* dir = g_path_get_dirname(out);
          if (dir) {
            gchar* uri = g_filename_to_uri(dir, nullptr, nullptr);
            if (uri) {
              g_app_info_launch_default_for_uri(uri, nullptr, nullptr);
              g_free(uri);
            }
            g_free(dir);
          }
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
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(dlg),
        "Something went wrong while blurring your video.\n\n%s\n\nThe original video was not changed.",
        err.c_str());
    gtk_dialog_add_button(GTK_DIALOG(dlg), "Close", GTK_RESPONSE_CLOSE);
    g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) {
      gtk_widget_destroy(GTK_WIDGET(d));
    }), nullptr);
    gtk_widget_show_all(dlg);
  }
}

}  // namespace wr
