#pragma once
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>
#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include "zoom_tracker.h"

namespace wr {

class ZoomCamera;

class ZoomExporter {
 public:
  using Done = std::function<void(bool ok, const std::string& err)>;

  ZoomExporter();
  ~ZoomExporter();
  ZoomExporter(const ZoomExporter&) = delete;
  ZoomExporter& operator=(const ZoomExporter&) = delete;

  bool start(const std::string& input, const std::string& output, bool mkv, const ZoomLog& log,
             double level, int quality, Done done, std::string& err);
  bool busy() const { return pipeline_ != nullptr; }
  double progress() const;

 private:
  static gboolean bus_cb(GstBus*, GstMessage* msg, gpointer self);
  static void pad_added_cb(GstElement*, GstPad* pad, gpointer self);
  static GstFlowReturn sample_cb(GstAppSink* sink, gpointer self);
  static void eos_cb(GstAppSink*, gpointer self);

  GstFlowReturn process(GstSample* sample);
  void link_video(GstPad* pad);
  void link_audio(GstPad* pad);
  void finish(bool ok, const std::string& err);
  void teardown();

  GstElement* pipeline_ = nullptr;
  GstElement* dec_ = nullptr;
  GstElement* vin_ = nullptr;
  GstElement* sink_ = nullptr;
  GstElement* src_ = nullptr;
  GstElement* mux_ = nullptr;
  guint bus_watch_ = 0;
  bool video_linked_ = false;
  bool audio_linked_ = false;
  bool configured_ = false;
  GstVideoInfo info_;
  size_t frame_bytes_ = 0;
  std::unique_ptr<ZoomCamera> camera_;
  Done done_;
  std::string out_, part_;
  std::atomic<double> last_t_{0.0};
};

}  // namespace wr