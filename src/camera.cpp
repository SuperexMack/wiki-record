#include "camera.h"
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace wr {
namespace {

std::string ini_path() {
  gchar* p = g_build_filename(g_get_user_config_dir(), "wiki-record", "camera.ini", nullptr);
  std::string s = p;
  g_free(p);
  return s;
}

GtkWidget* row(const char* text, GtkWidget* control) {
  GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget* label = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(label), 0);
  gtk_box_pack_start(GTK_BOX(box), label, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(box), control, FALSE, FALSE, 0);
  return box;
}

// Adds the outline of the given shape, filling a W x H box, to the current path.
void shape_path(cairo_t* cr, CameraShape shape, double W, double H) {
  const double cx = W / 2, cy = H / 2;
  cairo_new_path(cr);
  switch (shape) {
    case CameraShape::Rectangle:
      cairo_rectangle(cr, 0, 0, W, H);
      break;
    case CameraShape::Circle:
    case CameraShape::Oval:
      cairo_save(cr);
      cairo_translate(cr, cx, cy);
      cairo_scale(cr, cx, cy);
      cairo_arc(cr, 0, 0, 1, 0, 2 * G_PI);
      cairo_restore(cr);
      break;
    case CameraShape::Rounded: {
      const double r = std::min(W, H) * 0.15;
      cairo_arc(cr, W - r, r, r, -G_PI / 2, 0);
      cairo_arc(cr, W - r, H - r, r, 0, G_PI / 2);
      cairo_arc(cr, r, H - r, r, G_PI / 2, G_PI);
      cairo_arc(cr, r, r, r, G_PI, 3 * G_PI / 2);
      break;
    }
    case CameraShape::Diamond:
      cairo_move_to(cr, cx, 0);
      cairo_line_to(cr, W, cy);
      cairo_line_to(cr, cx, H);
      cairo_line_to(cr, 0, cy);
      break;
    case CameraShape::Hexagon:
      cairo_move_to(cr, W * 0.25, 0);
      cairo_line_to(cr, W * 0.75, 0);
      cairo_line_to(cr, W, cy);
      cairo_line_to(cr, W * 0.75, H);
      cairo_line_to(cr, W * 0.25, H);
      cairo_line_to(cr, 0, cy);
      break;
    case CameraShape::Star: {
      // The inner radius is larger than in a classic star so the face stays visible.
      const double R = W / (2 * std::sin(2 * G_PI / 5));
      for (int i = 0; i < 10; ++i) {
        const double a = -G_PI / 2 + i * G_PI / 5;
        const double r = (i % 2 == 0) ? R : R * 0.55;
        cairo_line_to(cr, cx + r * std::cos(a), R + r * std::sin(a));
      }
      break;
    }
    case CameraShape::Heart:
      cairo_move_to(cr, cx, H * 0.22);
      cairo_curve_to(cr, W * 0.62, -H * 0.06, W, H * 0.02, W, H * 0.34);
      cairo_curve_to(cr, W, H * 0.62, W * 0.70, H * 0.78, cx, H);
      cairo_curve_to(cr, W * 0.30, H * 0.78, 0, H * 0.62, 0, H * 0.34);
      cairo_curve_to(cr, 0, H * 0.02, W * 0.38, -H * 0.06, cx, H * 0.22);
      break;
  }
  cairo_close_path(cr);
}

}  // namespace

void CameraOverlay::load() {
  GKeyFile* kf = g_key_file_new();
  if (g_key_file_load_from_file(kf, ini_path().c_str(), G_KEY_FILE_NONE, nullptr)) {
    gchar* d = g_key_file_get_string(kf, "camera", "device", nullptr);
    if (d) { device_ = d; g_free(d); }
    int w = g_key_file_get_integer(kf, "camera", "width", nullptr);
    if (w >= 160 && w <= 640) width_ = w;
    if (g_key_file_has_key(kf, "camera", "corner", nullptr))
      corner_ = std::clamp(g_key_file_get_integer(kf, "camera", "corner", nullptr), 0, 5);
    if (g_key_file_has_key(kf, "camera", "mirror", nullptr))
      mirror_ = g_key_file_get_boolean(kf, "camera", "mirror", nullptr);
    if (g_key_file_has_key(kf, "camera", "shape", nullptr))
      shape_ = static_cast<CameraShape>(
          std::clamp(g_key_file_get_integer(kf, "camera", "shape", nullptr), 0, 7));
  }
  g_key_file_free(kf);
}

void CameraOverlay::save() const {
  GKeyFile* kf = g_key_file_new();
  g_key_file_set_string(kf, "camera", "device", device_.c_str());
  g_key_file_set_integer(kf, "camera", "width", width_);
  g_key_file_set_integer(kf, "camera", "corner", corner_);
  g_key_file_set_boolean(kf, "camera", "mirror", mirror_);
  g_key_file_set_integer(kf, "camera", "shape", static_cast<int>(shape_));
  gchar* dir = g_path_get_dirname(ini_path().c_str());
  g_mkdir_with_parents(dir, 0700);
  g_free(dir);
  g_key_file_save_to_file(kf, ini_path().c_str(), nullptr);
  g_key_file_free(kf);
}

void CameraOverlay::fill_devices() {
  std::string wanted = device_;
  gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo_));
  for (int i = 0; i < 16; ++i) {
    std::string n = "video" + std::to_string(i), dev = "/dev/" + n, sys = "/sys/class/video4linux/" + n;
    if (!g_file_test(dev.c_str(), G_FILE_TEST_EXISTS)) continue;
    gchar* index = nullptr;
    gchar* name = nullptr;
    g_file_get_contents((sys + "/index").c_str(), &index, nullptr, nullptr);
    bool extra = index && std::atoi(index) != 0;   // metadata node of the same webcam
    if (!extra) {
      g_file_get_contents((sys + "/name").c_str(), &name, nullptr, nullptr);
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo_), dev.c_str(), name ? g_strstrip(name) : dev.c_str());
    }
    g_free(index);
    g_free(name);
  }
  if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo_), wanted.c_str()))
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo_), 0);
}

bool CameraOverlay::show(std::string& err) {
  if (win_) return true;
  if (device_.empty()) { err = "No camera found"; return false; }
  if (!gst_is_initialized()) gst_init(nullptr, nullptr);
  // Capped at 640x480 and 15 FPS to stay light on slow machines.
  std::string desc = "v4l2src device=" + device_ +
      " ! capsfilter caps=\"video/x-raw,width=[1,640],height=[1,480];image/jpeg,width=[1,640],height=[1,480]\""
      " ! decodebin ! videorate drop-only=true max-rate=15 ! videoconvert ! video/x-raw,format=BGRx"
      " ! appsink name=sink max-buffers=1 drop=true sync=false";
  GError* e = nullptr;
  pipeline_ = gst_parse_launch(desc.c_str(), &e);
  if (!pipeline_ || e) {
    err = std::string("Camera: ") + (e ? e->message : "pipeline failed");
    g_clear_error(&e);
    hide();
    return false;
  }
  sink_ = gst_bin_get_by_name(GST_BIN(pipeline_), "sink");
  if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    err = "Could not open the camera (is another app using it?)";
    hide();
    return false;
  }

  win_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  GtkWindow* w = GTK_WINDOW(win_);
  gtk_window_set_title(w, "Wiki-Record camera");
  gtk_window_set_decorated(w, FALSE);
  gtk_window_set_resizable(w, FALSE);
  gtk_window_set_keep_above(w, TRUE);
  gtk_window_set_skip_taskbar_hint(w, TRUE);
  gtk_window_set_accept_focus(w, FALSE);
  gtk_window_stick(w);
  // An RGBA visual makes the area outside the shape transparent (needs a compositor).
  GdkVisual* visual = gdk_screen_get_rgba_visual(gtk_widget_get_screen(win_));
  if (visual) gtk_widget_set_visual(win_, visual);
  gtk_widget_set_app_paintable(win_, TRUE);
  view_ = gtk_drawing_area_new();
  gtk_container_add(GTK_CONTAINER(win_), view_);
  gtk_widget_add_events(win_, GDK_BUTTON_PRESS_MASK | GDK_SCROLL_MASK);
  g_signal_connect(view_, "size-allocate", G_CALLBACK(+[](GtkWidget*, GdkRectangle*, gpointer d) {
    static_cast<CameraOverlay*>(d)->update_window_shape();
  }), this);
  g_signal_connect(view_, "draw", G_CALLBACK(+[](GtkWidget*, cairo_t* cr, gpointer d) -> gboolean {
    static_cast<CameraOverlay*>(d)->draw(cr);
    return TRUE;
  }), this);
  // Left drag moves, right click closes, mouse wheel resizes.
  g_signal_connect(win_, "button-press-event", G_CALLBACK(+[](GtkWidget* win, GdkEventButton* ev, gpointer d) -> gboolean {
    auto* self = static_cast<CameraOverlay*>(d);
    if (ev->button == 1) {
      self->dragged_ = true;
      gtk_window_begin_move_drag(GTK_WINDOW(win), 1, int(ev->x_root), int(ev->y_root), ev->time);
    } else if (ev->button == 3) {
      gtk_switch_set_active(GTK_SWITCH(self->switch_), FALSE);
    }
    return TRUE;
  }), this);
  g_signal_connect(win_, "scroll-event", G_CALLBACK(+[](GtkWidget*, GdkEventScroll* ev, gpointer d) -> gboolean {
    auto* self = static_cast<CameraOverlay*>(d);
    int step = ev->direction == GDK_SCROLL_UP ? 20 : ev->direction == GDK_SCROLL_DOWN ? -20 : 0;
    if (ev->direction == GDK_SCROLL_SMOOTH) step = ev->delta_y < 0 ? 20 : ev->delta_y > 0 ? -20 : 0;
    gtk_range_set_value(GTK_RANGE(self->scale_), self->width_ + step);
    return TRUE;
  }), this);
  g_signal_connect(win_, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer d) -> gboolean {
    gtk_switch_set_active(GTK_SWITCH(static_cast<CameraOverlay*>(d)->switch_), FALSE);
    return TRUE;
  }), this);

  dragged_ = false;
  used_ = true;
  resize(width_);
  gtk_widget_show_all(win_);
  place();
  timer_ = g_timeout_add(66, [](gpointer d) -> gboolean {
    return static_cast<CameraOverlay*>(d)->tick() ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
  }, this);
  return true;
}

void CameraOverlay::hide() {
  if (timer_) { g_source_remove(timer_); timer_ = 0; }
  if (pipeline_) gst_element_set_state(pipeline_, GST_STATE_NULL);
  if (sink_) { gst_object_unref(sink_); sink_ = nullptr; }
  if (pipeline_) { gst_object_unref(pipeline_); pipeline_ = nullptr; }
  if (sample_) { gst_sample_unref(sample_); sample_ = nullptr; }
  if (win_) { gtk_widget_destroy(win_); win_ = view_ = nullptr; }
}

bool CameraOverlay::tick() {
  GstBus* bus = gst_element_get_bus(pipeline_);
  GstMessage* m = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
  gst_object_unref(bus);
  if (m) {
    gst_message_unref(m);
    timer_ = 0;   // this source is removed by returning false
    gtk_switch_set_active(GTK_SWITCH(switch_), FALSE);
    gtk_label_set_text(GTK_LABEL(note_), "Camera stopped. It may be unplugged or in use.");
    return false;
  }
  GstSample* s = gst_app_sink_try_pull_sample(GST_APP_SINK(sink_), 0);
  if (!s) return true;
  if (sample_) gst_sample_unref(sample_);
  sample_ = s;
  GstVideoInfo info;
  if (gst_video_info_from_caps(&info, gst_sample_get_caps(s))) {
    double a = double(GST_VIDEO_INFO_HEIGHT(&info)) / GST_VIDEO_INFO_WIDTH(&info);
    if (a != aspect_) { aspect_ = a; resize(width_); if (!dragged_) place(); }
  }
  gtk_widget_queue_draw(view_);
  return true;
}

void CameraOverlay::draw(cairo_t* cr) {
  int W = gtk_widget_get_allocated_width(view_), H = gtk_widget_get_allocated_height(view_);
  // Clear to fully transparent, then paint only inside the shape.
  cairo_save(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_set_source_rgba(cr, 0, 0, 0, 0);
  cairo_paint(cr);
  cairo_restore(cr);

  cairo_save(cr);
  shape_path(cr, shape_, W, H);
  cairo_clip(cr);
  cairo_set_source_rgb(cr, 0.06, 0.06, 0.07);
  cairo_paint(cr);
  GstVideoInfo info;
  GstVideoFrame f;
  if (sample_ && gst_video_info_from_caps(&info, gst_sample_get_caps(sample_)) &&
      gst_video_frame_map(&f, &info, gst_sample_get_buffer(sample_), GST_MAP_READ)) {
    int w = GST_VIDEO_INFO_WIDTH(&info), h = GST_VIDEO_INFO_HEIGHT(&info);
    cairo_surface_t* img = cairo_image_surface_create_for_data(
        static_cast<unsigned char*>(GST_VIDEO_FRAME_PLANE_DATA(&f, 0)), CAIRO_FORMAT_RGB24, w, h,
        GST_VIDEO_FRAME_PLANE_STRIDE(&f, 0));
    cairo_save(cr);
    if (mirror_) { cairo_translate(cr, W, 0); cairo_scale(cr, -1, 1); }
    // Fill the whole shape and crop the overflow, so the picture is never stretched.
    const double k = std::max(double(W) / w, double(H) / h);
    cairo_translate(cr, (W - w * k) / 2, (H - h * k) / 2);
    cairo_scale(cr, k, k);
    cairo_set_source_surface(cr, img, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_FAST);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(img);
    gst_video_frame_unmap(&f);
  }
  cairo_set_source_rgb(cr, 0.37, 0.42, 0.82);   // frame
  cairo_set_line_width(cr, 6);                  // half of the stroke is clipped away
  shape_path(cr, shape_, W, H);
  cairo_stroke(cr);
  cairo_restore(cr);
}

int CameraOverlay::height() const {
  double ratio = aspect_;   // Rectangle and Rounded follow the camera feed
  switch (shape_) {
    case CameraShape::Circle:
    case CameraShape::Diamond: ratio = 1.0; break;
    case CameraShape::Oval:    ratio = 1.25; break;
    case CameraShape::Hexagon: ratio = 0.866; break;
    case CameraShape::Star:    ratio = 0.951; break;
    case CameraShape::Heart:   ratio = 0.9; break;
    default: break;
  }
  return int(width_ * ratio);
}

void CameraOverlay::update_window_shape() {
  if (!win_ || !view_) return;
  const int W = gtk_widget_get_allocated_width(view_), H = gtk_widget_get_allocated_height(view_);
  cairo_surface_t* mask = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
  cairo_t* cr = cairo_create(mask);
  shape_path(cr, shape_, W, H);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill(cr);
  cairo_destroy(cr);
  cairo_region_t* region = gdk_cairo_region_create_from_surface(mask);
  // Clicks outside the shape go to whatever is behind the camera.
  gtk_widget_input_shape_combine_region(win_, region);
  // Without a compositor there is no transparency, so cut the window itself.
  const bool composited = gdk_screen_is_composited(gtk_widget_get_screen(win_));
  gtk_widget_shape_combine_region(win_, composited ? nullptr : region);
  cairo_region_destroy(region);
  cairo_surface_destroy(mask);
}

void CameraOverlay::resize(int width) {
  width_ = std::clamp(width, 160, 640);
  if (view_) gtk_widget_set_size_request(view_, width_, height());
}

void CameraOverlay::place() {
  if (!win_ || !area) return;
  Rect a = area();
  if (!a.valid()) return;
  const int gap = 24, h = height();
  int left = a.x + gap, right = a.x + a.w - width_ - gap;
  int top = a.y + gap, bottom = a.y + a.h - h - gap;
  int cx = a.x + (a.w - width_) / 2, cy = a.y + (a.h - h) / 2;
  const int xs[6] = {left, right, left, right, cx, cx};
  const int ys[6] = {top, top, bottom, bottom, bottom, cy};
  gtk_window_move(GTK_WINDOW(win_), xs[corner_], ys[corner_]);
}

void CameraOverlay::begin_recording() {
  used_ = win_ != nullptr;
  if (!win_ || !area) return;
  Rect a = area();
  int x = 0, y = 0;
  gtk_window_get_position(GTK_WINDOW(win_), &x, &y);
  x += width_ / 2;
  y += height() / 2;
  if (x < a.x || y < a.y || x > a.x + a.w || y > a.y + a.h) { dragged_ = false; place(); }
}

GtkWidget* CameraOverlay::build_page() {
  load();
  GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_container_set_border_width(GTK_CONTAINER(page), 20);
  switch_ = gtk_switch_new();
  combo_ = gtk_combo_box_text_new();
  scale_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 160, 640, 20);
  gtk_range_set_value(GTK_RANGE(scale_), width_);
  gtk_widget_set_size_request(scale_, 200, -1);
  GtkWidget* pos = gtk_combo_box_text_new();
  for (const char* p : {"Top left", "Top right", "Bottom left", "Bottom right", "Bottom center", "Center"})
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pos), p);
  gtk_combo_box_set_active(GTK_COMBO_BOX(pos), corner_);
  GtkWidget* shape = gtk_combo_box_text_new();
  for (const char* n : {"Rectangle", "Circle", "Oval", "Rounded rectangle", "Diamond", "Hexagon",
                        "Star", "Heart"})
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(shape), n);
  gtk_combo_box_set_active(GTK_COMBO_BOX(shape), static_cast<int>(shape_));
  GtkWidget* mirror = gtk_switch_new();
  gtk_switch_set_active(GTK_SWITCH(mirror), mirror_);
  GtkWidget* rescan = gtk_button_new_with_label("Rescan cameras");
  note_ = gtk_label_new("Drag to move, scroll to resize, right-click to close.\n"
                        "Smart zoom is skipped while the camera is used.");
  gtk_label_set_line_wrap(GTK_LABEL(note_), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(note_), 42);

  for (GtkWidget* w : {row("Show my camera", switch_), row("Camera", combo_), row("Shape", shape),
                       row("Size", scale_), row("Position", pos), row("Mirror", mirror), rescan, note_})
    gtk_box_pack_start(GTK_BOX(page), w, FALSE, FALSE, 0);

  g_signal_connect(combo_, "changed", G_CALLBACK(+[](GtkComboBox* c, gpointer d) {
    auto* self = static_cast<CameraOverlay*>(d);
    const gchar* id = gtk_combo_box_get_active_id(c);
    if (!id || self->device_ == id) return;
    self->device_ = id;
    self->save();
    gtk_switch_set_active(GTK_SWITCH(self->switch_), FALSE);
  }), this);
  fill_devices();
  g_signal_connect(switch_, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<CameraOverlay*>(d);
    if (!gtk_switch_get_active(GTK_SWITCH(o))) { self->hide(); return; }
    std::string err;
    if (!self->show(err)) {
      gtk_switch_set_active(GTK_SWITCH(o), FALSE);
      gtk_label_set_text(GTK_LABEL(self->note_), err.c_str());
    }
  }), this);
  g_signal_connect(scale_, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
    auto* self = static_cast<CameraOverlay*>(d);
    self->resize(int(gtk_range_get_value(r)));
    if (!self->dragged_) self->place();
    self->save();
  }), this);
  g_signal_connect(shape, "changed", G_CALLBACK(+[](GtkComboBox* c, gpointer d) {
    auto* self = static_cast<CameraOverlay*>(d);
    self->shape_ = static_cast<CameraShape>(std::max(0, gtk_combo_box_get_active(c)));
    self->resize(self->width_);
    if (self->view_) {
      self->update_window_shape();   // the size may be unchanged, so update explicitly
      gtk_widget_queue_draw(self->view_);
    }
    if (!self->dragged_) self->place();
    self->save();
  }), this);
  g_signal_connect(pos, "changed", G_CALLBACK(+[](GtkComboBox* c, gpointer d) {
    auto* self = static_cast<CameraOverlay*>(d);
    self->corner_ = std::max(0, gtk_combo_box_get_active(c));
    self->dragged_ = false;
    self->place();
    self->save();
  }), this);
  g_signal_connect(mirror, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<CameraOverlay*>(d);
    self->mirror_ = gtk_switch_get_active(GTK_SWITCH(o));
    self->save();
  }), this);
  g_signal_connect(rescan, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
    static_cast<CameraOverlay*>(d)->fill_devices();
  }), this);
  return page;
}

}  // namespace wr