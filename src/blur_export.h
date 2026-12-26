#pragma once
#include <cairo.h>
#include <gst/gst.h>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include "blur_rule.h"

namespace wr {

// Post-processes an existing video file, blurring the given normalized/timed
// regions and re-encoding video (H.264) while preserving audio when present.
class BlurExporter {
 public:
  using Done = std::function<void(bool ok, const std::string& output, const std::string& err,
                                 const std::vector<uint64_t>& frames_blurred)>;

  BlurExporter() = default;
  ~BlurExporter();
  BlurExporter(const BlurExporter&) = delete;
  BlurExporter& operator=(const BlurExporter&) = delete;

  bool start(const std::string& input, const std::string& output, bool mkv,
             const std::vector<BlurRule>& rules, int quality, Done done, std::string& err);
  bool busy() const { return pipeline_ != nullptr; }
  double progress() const;

 private:
  static gboolean bus_cb(GstBus*, GstMessage* msg, gpointer self);
  static void pad_added_cb(GstElement*, GstPad* pad, gpointer self);
  static void blur_draw_cb(GstElement*, cairo_t* cr, guint64 timestamp, guint64 duration,
                           gpointer self);

  void link_video(GstPad* pad);
  void link_audio(GstPad* pad);
  void teardown();
  void finish(bool ok, const std::string& err);

  GstElement* pipeline_ = nullptr;
  GstElement* dec_ = nullptr;
  GstElement* mux_ = nullptr;
  guint bus_watch_ = 0;
  bool video_linked_ = false;
  bool audio_linked_ = false;
  std::vector<BlurRule> rules_;
  mutable std::mutex counts_mu_;
  std::vector<uint64_t> frames_blurred_;
  Done done_;
  std::string out_, part_;
};

}  // namespace wr
