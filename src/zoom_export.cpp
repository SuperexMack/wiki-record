#include "zoom_export.h"
#include <cairo.h>
#include <glib/gstdio.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace wr {

namespace {

// Timing of the smart-zoom camera. The click itself is the anchor: the zoom
// starts gently just before the click, reaches full level shortly after it,
// holds the focus, then glides back to the full frame.
constexpr double kLead = 0.25;       // anticipation before a click (seconds)
constexpr double kZoomIn = 0.45;     // zoom in duration
constexpr double kHold = 1.20;       // hold at full zoom after the last click
constexpr double kZoomOut = 0.65;    // zoom out duration
constexpr double kMergeGap = 0.30;   // combine nearby clicks without dipping out
constexpr double kDeadZone = 0.16;   // cursor free zone, fraction of visible frame
constexpr double kFollowOmega = 12.0;  // critically damped follow stiffness
constexpr double kMaxStep = 0.20;    // cap for huge frame gaps

std::string quote(const std::string& s) {
  std::string o = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') o += '\\';
    o += c;
  }
  return o + "\"";
}

bool has_element(const char* name) {
  GstElementFactory* f = gst_element_factory_find(name);
  if (!f) return false;
  gst_object_unref(f);
  return true;
}

int quantizer_for(int quality) {
  static const int q[3] = {30, 25, 20};
  return q[std::clamp(quality, 0, 2)];
}

// Smootherstep (C2 continuous): zero velocity and acceleration at both ends.
double ease(double v) {
  v = std::clamp(v, 0.0, 1.0);
  return v * v * v * (v * (v * 6 - 15) + 10);
}

// Exact integration of a critically damped spring for a constant target.
// This is frame-rate independent and never overshoots, so the camera pans
// smoothly even when frames are dropped or exported at a different FPS.
void spring_step(double& x, double& v, double target, double dt, double omega) {
  if (dt <= 0.0) return;
  double d = x - target;
  double e = std::exp(-omega * dt);
  double c = v + omega * d;
  x = target + (d + c * dt) * e;
  v = (v - omega * c * dt) * e;
}

}  // namespace

class ZoomCamera {
 public:
  ZoomCamera(const ZoomLog& log, double level) : moves_(log.moves), level_(std::max(1.0, level)) {
    std::vector<ClickEvent> clicks = log.clicks;
    std::sort(moves_.begin(), moves_.end(),
              [](const PointerSample& a, const PointerSample& b) { return a.t < b.t; });
    std::sort(clicks.begin(), clicks.end(),
              [](const ClickEvent& a, const ClickEvent& b) { return a.t < b.t; });
    for (const auto& c : clicks) {
      double s = std::max(0.0, c.t - kLead);
      double e = c.t + kHold + kZoomOut;
      if (!segs_.empty() && s <= segs_.back().e + kMergeGap) {
        // Keep the zoom engaged while the user is clicking in quick succession.
        segs_.back().e = std::max(segs_.back().e, e);
        segs_.back().clicks.push_back(c);
      } else {
        Segment sg;
        sg.s = s;
        sg.e = e;
        sg.first = c.t;
        sg.fx = c.x;
        sg.fy = c.y;
        sg.clicks.push_back(c);
        segs_.push_back(std::move(sg));
      }
    }
  }

  void at(double t, double& zoom, double& cx, double& cy) {
    int idx = find_segment(t);
    if (idx < 0) {
      active_ = -1;
      last_t_ = t;
      zoom = 1.0;
      cx = cy = 0.5;
      return;
    }
    const Segment& sg = segs_[idx];
    if (active_ != idx) {
      active_ = idx;
      next_click_ = 0;
      ax_ = sx_ = sg.fx;
      ay_ = sy_ = sg.fy;
      vx_ = vy_ = 0.0;
      last_t_ = t;
    }
    double dt = (t >= last_t_) ? std::clamp(t - last_t_, 0.0, kMaxStep) : 0.0;
    last_t_ = t;

    double w = 1.0;
    if (t < sg.s + kZoomIn) w = ease((t - sg.s) / kZoomIn);
    else if (t > sg.e - kZoomOut) w = ease((sg.e - t) / kZoomOut);
    w = std::clamp(w, 0.0, 1.0);
    zoom = 1.0 + (level_ - 1.0) * w;

    // Focus target. Before the click it stays pinned to the click point; after
    // the click it follows the cursor through a soft dead zone so small hand
    // movements do not make the camera swim, while leaving the frame stays safe.
    double tx = sg.fx, ty = sg.fy;
    if (t >= sg.first) {
      double m = kDeadZone / zoom;
      while (next_click_ < sg.clicks.size() && sg.clicks[next_click_].t <= t) {
        const ClickEvent& c = sg.clicks[next_click_++];
        ax_ = std::clamp(ax_, c.x - m, c.x + m);
        ay_ = std::clamp(ay_, c.y - m, c.y + m);
      }
      if (!moves_.empty()) {
        double px, py;
        cursor(t, px, py);
        ax_ = std::clamp(ax_, px - m, px + m);
        ay_ = std::clamp(ay_, py - m, py + m);
      }
      tx = ax_;
      ty = ay_;
    } else {
      ax_ = tx;
      ay_ = ty;
    }

    // Spring the actual camera toward the target. Centering is blended by the
    // zoom weight so the move starts from the middle of the full frame and
    // returns there smoothly on zoom-out.
    spring_step(sx_, vx_, tx, dt, kFollowOmega);
    spring_step(sy_, vy_, ty, dt, kFollowOmega);
    cx = 0.5 + (sx_ - 0.5) * w;
    cy = 0.5 + (sy_ - 0.5) * w;
    double half = 0.5 / zoom;
    cx = std::clamp(cx, half, 1.0 - half);
    cy = std::clamp(cy, half, 1.0 - half);
  }

 private:
  struct Segment {
    double s = 0, e = 0, first = 0, fx = 0.5, fy = 0.5;
    std::vector<ClickEvent> clicks;
  };

  int find_segment(double t) const {
    int lo = 0, hi = int(segs_.size()) - 1, found = -1;
    while (lo <= hi) {
      int mid = (lo + hi) / 2;
      if (t < segs_[mid].s) {
        hi = mid - 1;
      } else if (t >= segs_[mid].e) {
        lo = mid + 1;
      } else {
        found = mid;
        break;
      }
    }
    return found;
  }

  void cursor(double t, double& x, double& y) const {
    if (moves_.empty()) { x = y = 0.5; return; }
    if (t <= moves_.front().t) { x = moves_.front().x; y = moves_.front().y; return; }
    if (t >= moves_.back().t) { x = moves_.back().x; y = moves_.back().y; return; }
    size_t lo = 0, hi = moves_.size() - 1;
    while (lo + 1 < hi) {
      size_t mid = (lo + hi) / 2;
      if (moves_[mid].t <= t) lo = mid;
      else hi = mid;
    }
    const PointerSample& a = moves_[lo];
    const PointerSample& b = moves_[hi];
    double span = b.t - a.t;
    double k = span > 1e-6 ? std::clamp((t - a.t) / span, 0.0, 1.0) : 1.0;
    x = a.x + (b.x - a.x) * k;
    y = a.y + (b.y - a.y) * k;
  }

  std::vector<Segment> segs_;
  std::vector<PointerSample> moves_;
  double level_;
  int active_ = -1;
  size_t next_click_ = 0;
  double ax_ = 0.5, ay_ = 0.5, sx_ = 0.5, sy_ = 0.5;
  double vx_ = 0.0, vy_ = 0.0, last_t_ = 0.0;
};

ZoomExporter::ZoomExporter() = default;

ZoomExporter::~ZoomExporter() {
  if (pipeline_) {
    teardown();
    if (!part_.empty()) g_remove(part_.c_str());
  }
}

bool ZoomExporter::start(const std::string& input, const std::string& output, bool mkv, const ZoomLog& log,
                         double level, int quality, Done done, std::string& err) {
  if (pipeline_) { err = "Zoom processing is already running"; return false; }
  if (!gst_is_initialized()) gst_init(nullptr, nullptr);
  std::vector<const char*> required = {"filesrc", "filesink", "decodebin", "appsink", "appsrc",
                                       "videoconvert", "x264enc", "h264parse",
                                       mkv ? "matroskamux" : "mp4mux"};
  for (const char* el : required) {
    if (!has_element(el)) {
      err = std::string("Missing GStreamer element '") + el + "'. Install the GStreamer base, good, ugly and libav plugins.";
      return false;
    }
  }
  bool have_dec = false;
  for (const char* el : {"avdec_h264", "openh264dec", "vah264dec", "vaapih264dec", "nvh264dec", "msdkh264dec"})
    if (has_element(el)) { have_dec = true; break; }
  if (!have_dec) { err = "No H.264 decoder found. Install gstreamer1.0-libav."; return false; }

  out_ = output;
  part_ = output + ".part";
  g_remove(part_.c_str());

  std::string desc =
      "filesrc location=" + quote(input) + " ! decodebin name=dec "
      "videoconvert name=vin ! video/x-raw,format=BGRx ! appsink name=sink sync=false "
      "appsrc name=src ! videoconvert ! video/x-raw,format=I420 "
      "! x264enc speed-preset=veryfast pass=quant quantizer=" + std::to_string(quantizer_for(quality)) +
      " key-int-max=60 ! h264parse"
      " ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=3000000000 ! mux. " +
      std::string(mkv ? "matroskamux name=mux" : "mp4mux name=mux") + " ! filesink async=false location=" + quote(part_);

  GError* e = nullptr;
  GstElement* pl = gst_parse_launch(desc.c_str(), &e);
  if (!pl || e) {
    err = std::string("Pipeline error: ") + (e ? e->message : "unknown");
    g_clear_error(&e);
    if (pl) gst_object_unref(pl);
    return false;
  }
  pipeline_ = pl;
  dec_ = gst_bin_get_by_name(GST_BIN(pipeline_), "dec");
  vin_ = gst_bin_get_by_name(GST_BIN(pipeline_), "vin");
  sink_ = gst_bin_get_by_name(GST_BIN(pipeline_), "sink");
  src_ = gst_bin_get_by_name(GST_BIN(pipeline_), "src");
  mux_ = gst_bin_get_by_name(GST_BIN(pipeline_), "mux");
  if (!dec_ || !vin_ || !sink_ || !src_ || !mux_) {
    err = "Could not build the zoom pipeline";
    teardown();
    return false;
  }

  camera_ = std::make_unique<ZoomCamera>(log, level);
  done_ = std::move(done);
  video_linked_ = audio_linked_ = configured_ = false;
  last_t_ = 0.0;

  g_object_set(src_, "format", GST_FORMAT_TIME, "block", TRUE, nullptr);
  GstAppSinkCallbacks cbs = {};
  cbs.eos = eos_cb;
  cbs.new_sample = sample_cb;
  gst_app_sink_set_callbacks(GST_APP_SINK(sink_), &cbs, this, nullptr);
  g_signal_connect(dec_, "pad-added", G_CALLBACK(pad_added_cb), this);

  GstBus* bus = gst_element_get_bus(pipeline_);
  bus_watch_ = gst_bus_add_watch(bus, bus_cb, this);
  gst_object_unref(bus);

  if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    err = "Could not start the zoom pipeline";
    teardown();
    g_remove(part_.c_str());
    return false;
  }
  return true;
}

double ZoomExporter::progress() const {
  if (!pipeline_) return -1;
  gint64 d = 0;
  if (!gst_element_query_duration(pipeline_, GST_FORMAT_TIME, &d) || d <= 0) return -1;
  return std::clamp(last_t_.load() * GST_SECOND / double(d), 0.0, 1.0);
}

gboolean ZoomExporter::bus_cb(GstBus*, GstMessage* msg, gpointer self) {
  auto* z = static_cast<ZoomExporter*>(self);
  switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_EOS:
      z->finish(true, "");
      break;
    case GST_MESSAGE_ERROR: {
      GError* e = nullptr;
      gchar* dbg = nullptr;
      gst_message_parse_error(msg, &e, &dbg);
      std::string text = e ? e->message : "Unknown pipeline error";
      g_clear_error(&e);
      g_free(dbg);
      z->finish(false, text);
      break;
    }
    default:
      break;
  }
  return G_SOURCE_CONTINUE;
}

void ZoomExporter::pad_added_cb(GstElement*, GstPad* pad, gpointer self) {
  auto* z = static_cast<ZoomExporter*>(self);
  GstCaps* caps = gst_pad_get_current_caps(pad);
  if (!caps) caps = gst_pad_query_caps(pad, nullptr);
  if (!caps) return;
  if (gst_caps_is_empty(caps)) { gst_caps_unref(caps); return; }
  const gchar* name = gst_structure_get_name(gst_caps_get_structure(caps, 0));
  if (g_str_has_prefix(name, "video/") && !z->video_linked_) {
    z->video_linked_ = true;
    z->link_video(pad);
  } else if (g_str_has_prefix(name, "audio/") && !z->audio_linked_) {
    z->audio_linked_ = true;
    z->link_audio(pad);
  }
  gst_caps_unref(caps);
}

void ZoomExporter::link_video(GstPad* pad) {
  GstPad* sp = gst_element_get_static_pad(vin_, "sink");
  if (sp) {
    if (!gst_pad_is_linked(sp)) gst_pad_link(pad, sp);
    gst_object_unref(sp);
  }
}

void ZoomExporter::link_audio(GstPad* pad) {
  const char* enc = has_element("avenc_aac") ? "avenc_aac" : has_element("voaacenc") ? "voaacenc" : nullptr;
  if (!enc) {
    GstElement* fs = gst_element_factory_make("fakesink", nullptr);
    g_object_set(fs, "sync", FALSE, "async", FALSE, nullptr);
    gst_bin_add(GST_BIN(pipeline_), fs);
    gst_element_sync_state_with_parent(fs);
    GstPad* sp = gst_element_get_static_pad(fs, "sink");
    gst_pad_link(pad, sp);
    gst_object_unref(sp);
    return;
  }
  GstElement* q = gst_element_factory_make("queue", nullptr);
  GstElement* conv = gst_element_factory_make("audioconvert", nullptr);
  GstElement* res = gst_element_factory_make("audioresample", nullptr);
  GstElement* ae = gst_element_factory_make(enc, nullptr);
  GstElement* parse = gst_element_factory_make("aacparse", nullptr);
  if (!q || !conv || !res || !ae || !parse) return;
  g_object_set(q, "max-size-buffers", 0u, "max-size-bytes", 0u, "max-size-time", guint64(5) * GST_SECOND, nullptr);
  g_object_set(ae, "bitrate", 128000, nullptr);
  gst_bin_add_many(GST_BIN(pipeline_), q, conv, res, ae, parse, nullptr);
  gst_element_link_many(q, conv, res, ae, parse, nullptr);
  for (GstElement* el : {q, conv, res, ae, parse}) gst_element_sync_state_with_parent(el);
  GstPad* qs = gst_element_get_static_pad(q, "sink");
  gst_pad_link(pad, qs);
  gst_object_unref(qs);
#if GST_CHECK_VERSION(1, 20, 0)
  GstPad* mp = gst_element_request_pad_simple(mux_, "audio_%u");
#else
  GstPad* mp = gst_element_get_request_pad(mux_, "audio_%u");
#endif
  GstPad* ps = gst_element_get_static_pad(parse, "src");
  if (mp && ps) gst_pad_link(ps, mp);
  if (ps) gst_object_unref(ps);
  if (mp) gst_object_unref(mp);
}

GstFlowReturn ZoomExporter::sample_cb(GstAppSink* sink, gpointer self) {
  GstSample* sample = gst_app_sink_pull_sample(sink);
  if (!sample) return GST_FLOW_EOS;
  GstFlowReturn r = static_cast<ZoomExporter*>(self)->process(sample);
  gst_sample_unref(sample);
  return r;
}

void ZoomExporter::eos_cb(GstAppSink*, gpointer self) {
  auto* z = static_cast<ZoomExporter*>(self);
  if (z->src_) gst_app_src_end_of_stream(GST_APP_SRC(z->src_));
}

GstFlowReturn ZoomExporter::process(GstSample* sample) {
  GstBuffer* in = gst_sample_get_buffer(sample);
  if (!in || !camera_) return GST_FLOW_OK;
  if (!configured_) {
    GstCaps* caps = gst_sample_get_caps(sample);
    if (!caps || !gst_video_info_from_caps(&info_, caps)) return GST_FLOW_ERROR;
    GstCaps* oc = gst_video_info_to_caps(&info_);
    gst_app_src_set_caps(GST_APP_SRC(src_), oc);
    gst_caps_unref(oc);
    frame_bytes_ = size_t(GST_VIDEO_INFO_WIDTH(&info_)) * GST_VIDEO_INFO_HEIGHT(&info_) * 4;
    g_object_set(src_, "max-bytes", guint64(frame_bytes_) * 6, nullptr);
    configured_ = true;
  }
  GstVideoFrame vf;
  if (!gst_video_frame_map(&vf, &info_, in, GST_MAP_READ)) return GST_FLOW_ERROR;
  const int w = GST_VIDEO_INFO_WIDTH(&info_);
  const int h = GST_VIDEO_INFO_HEIGHT(&info_);

  double t = GST_BUFFER_PTS_IS_VALID(in) ? double(GST_BUFFER_PTS(in)) / GST_SECOND : last_t_.load() + 1.0 / 30.0;
  last_t_ = t;
  double zoom, cx, cy;
  camera_->at(t, zoom, cx, cy);

  GstBuffer* out = gst_buffer_new_allocate(nullptr, frame_bytes_, nullptr);
  GstMapInfo mi;
  if (!gst_buffer_map(out, &mi, GST_MAP_WRITE)) {
    gst_buffer_unref(out);
    gst_video_frame_unmap(&vf);
    return GST_FLOW_ERROR;
  }
  cairo_surface_t* src = cairo_image_surface_create_for_data(
      static_cast<unsigned char*>(GST_VIDEO_FRAME_PLANE_DATA(&vf, 0)), CAIRO_FORMAT_RGB24, w, h,
      GST_VIDEO_FRAME_PLANE_STRIDE(&vf, 0));
  cairo_surface_t* dst = cairo_image_surface_create_for_data(mi.data, CAIRO_FORMAT_RGB24, w, h, w * 4);
  cairo_t* cr = cairo_create(dst);
  double vw = w / zoom, vh = h / zoom;
  double vx = std::clamp(cx * w - vw / 2, 0.0, w - vw);
  double vy = std::clamp(cy * h - vh / 2, 0.0, h - vh);
  cairo_scale(cr, zoom, zoom);
  cairo_translate(cr, -vx, -vy);
  cairo_set_source_surface(cr, src, 0, 0);
  cairo_pattern_t* pat = cairo_get_source(cr);
  cairo_pattern_set_filter(pat, CAIRO_FILTER_GOOD);
  cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_paint(cr);
  cairo_destroy(cr);
  cairo_surface_finish(dst);
  cairo_surface_destroy(dst);
  cairo_surface_destroy(src);
  gst_buffer_unmap(out, &mi);
  gst_video_frame_unmap(&vf);

  GST_BUFFER_PTS(out) = GST_BUFFER_PTS(in);
  GST_BUFFER_DTS(out) = GST_BUFFER_DTS(in);
  GST_BUFFER_DURATION(out) = GST_BUFFER_DURATION(in);
  return gst_app_src_push_buffer(GST_APP_SRC(src_), out);
}

void ZoomExporter::teardown() {
  if (bus_watch_) {
    g_source_remove(bus_watch_);
    bus_watch_ = 0;
  }
  if (pipeline_) {
    gst_element_set_state(pipeline_, GST_STATE_NULL);
    for (GstElement** el : {&dec_, &vin_, &sink_, &src_, &mux_}) {
      if (*el) { gst_object_unref(*el); *el = nullptr; }
    }
    gst_object_unref(pipeline_);
    pipeline_ = nullptr;
  }
  camera_.reset();
  configured_ = false;
}

void ZoomExporter::finish(bool ok, const std::string& err) {
  if (!pipeline_) return;
  teardown();
  Done cb = std::move(done_);
  done_ = nullptr;
  std::string e = err;
  if (ok && g_rename(part_.c_str(), out_.c_str()) != 0) {
    ok = false;
    e = "Could not write the zoomed file";
  }
  if (!ok) g_remove(part_.c_str());
  if (cb) cb(ok, e);
}

}  // namespace wr