#pragma once
#include <gtk/gtk.h>
#include <gst/gst.h>

namespace wr {

// Places every video frame on the chosen background (needs the "border" cairooverlay element).
void attach_border(GstElement* pipeline, int style);

// The "Design" tab: on/off switch, background picker, padding, corners and live preview.
class BorderDesigner {
 public:
  GtkWidget* build_page();
  int active_style() const { return enabled_ ? style_ : -1; }  // -1 = off

  // Size of the screen content relative to the full video frame (1.0 = no border).
  double content_scale() const { return enabled_ ? 1.0 - 2.0 * padding_ / 100.0 : 1.0; }

 private:
  void load();
  void save() const;
  bool enabled_ = false;
  int style_ = 0;
  int padding_ = 8;   // percent of the frame on each side
  int corners_ = 18;  // corner radius in pixels at 1080p
  GtkWidget* switch_ = nullptr;
  GtkWidget* preview_ = nullptr;
};

}  // namespace wr