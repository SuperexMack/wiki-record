#pragma once
#include <gtk/gtk.h>
#include <gst/gst.h>
#include <functional>
#include <string>
#include "recorder.h"   // Rect

namespace wr {

// Order must match the entries of the "Shape" combo box and the saved config value.
enum class CameraShape { Rectangle, Circle, Oval, Rounded, Diamond, Hexagon, Star, Heart };

// Optional floating webcam window. The screen recorder captures it like any
// other window, so the recording pipeline stays untouched.
class CameraOverlay {
 public:
  ~CameraOverlay() { hide(); }
  GtkWidget* build_page();                 // the "Camera" tab
  void begin_recording();                  // call once a recording has started
  bool used_in_recording() const { return used_; }
  bool active() const { return win_ != nullptr; }  // camera window currently open
  std::function<Rect()> area;              // screen area being recorded (logical)

 private:
  bool show(std::string& err);
  void hide();
  bool tick();
  void draw(cairo_t* cr);
  void resize(int width);
  void place();
  void load();
  void save() const;
  void fill_devices();
  int height() const;                      // window height for the current shape
  void update_window_shape();              // click-through / cut-out outside the shape

  GtkWidget* win_ = nullptr;
  GtkWidget* view_ = nullptr;
  GtkWidget* switch_ = nullptr;
  GtkWidget* combo_ = nullptr;
  GtkWidget* scale_ = nullptr;
  GtkWidget* note_ = nullptr;
  GstElement* pipeline_ = nullptr;
  GstElement* sink_ = nullptr;
  GstSample* sample_ = nullptr;
  guint timer_ = 0;
  std::string device_;
  int width_ = 280, corner_ = 3;
  double aspect_ = 0.75;                   // height / width of the camera feed
  CameraShape shape_ = CameraShape::Rectangle;
  bool mirror_ = true, dragged_ = false, used_ = false;
};

}  // namespace wr