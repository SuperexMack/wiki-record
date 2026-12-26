#include "blur_export.h"
#include "privacy_blur.h"
#include <cairo.h>
#include <glib/gstdio.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace wr {
namespace {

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

}  // namespace

BlurExporter::~BlurExporter() {
  if (pipeline_) {
    teardown();
    if (!part_.empty()) g_remove(part_.c_str());
  }
}

bool BlurExporter::start(const std::string& input, const std::string& output, bool mkv,
                         const std::vector<BlurRule>& rules, int quality, Done done,
                         std::string& err) {
  if (pipeline_) { err = "Blur processing is already running"; return false; }
  if (rules.empty()) { err = "No blur areas selected"; return false; }
  if (!gst_is_initialized()) gst_init(nullptr, nullptr);

  std::vector<const char*> required = {"filesrc", "filesink", "decodebin", "videoconvert",
                                       "cairooverlay", "x264enc", "h264parse",
                                       mkv ? "matroskamux" : "mp4mux"};
  for (const char* el : required) {
    if (!has_element(el)) {
      err = std::string("Missing GStreamer element '") + el +
            "'. Install the GStreamer base, good, ugly and libav plugins.";
      return false;
    }
  }
  rules_ = rules;
  frames_blurred_.assign(rules_.size(), 0);
  out_ = output;
  part_ = output + ".part";
  g_remove(part_.c_str());

  std::string desc =
      "filesrc location=" + quote(input) + " ! decodebin name=dec "
      "videoconvert name=vin ! video/x-raw,format=BGRx ! cairooverlay name=blur "
      "! videoconvert ! video/x-raw,format=I420 "
      "! x264enc speed-preset=veryfast pass=quant quantizer=" +
      std::to_string(quantizer_for(quality)) +
      " key-int-max=60 ! h264parse"
      " ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=3000000000 ! mux. " +
      std::string(mkv ? "matroskamux name=mux" : "mp4mux name=mux") +
      " ! filesink async=false location=" + quote(part_);

  GError* e = nullptr;
  GstElement* pl = gst_parse_launch(desc.c_str(), &e);
  // Let decodebin auto-select a decoder for the input video (H.264, VP9, etc.).
  // x264enc produces a standard H.264 output regardless of the source codec.

  if (!pl || e) {
    err = std::string("Pipeline error: ") + (e ? e->message : "unknown");
    g_clear_error(&e);
    if (pl) gst_object_unref(pl);
    return false;
  }
  pipeline_ = pl;
  dec_ = gst_bin_get_by_name(GST_BIN(pipeline_), "dec");
  mux_ = gst_bin_get_by_name(GST_BIN(pipeline_), "mux");
  if (!dec_ || !mux_) {
    err = "Could not build the blur pipeline";
    teardown();
    return false;
  }

  video_linked_ = audio_linked_ = false;
  done_ = std::move(done);

  GstElement* blur_el = gst_bin_get_by_name(GST_BIN(pipeline_), "blur");
  if (!blur_el) {
    err = "Blur overlay element is missing";
    teardown();
    done_ = nullptr;
    return false;
  }
  g_signal_connect(blur_el, "draw", G_CALLBACK(blur_draw_cb), this);
  gst_object_unref(blur_el);

  g_signal_connect(dec_, "pad-added", G_CALLBACK(pad_added_cb), this);

  GstBus* bus = gst_element_get_bus(pipeline_);
  bus_watch_ = gst_bus_add_watch(bus, bus_cb, this);
  gst_object_unref(bus);

  if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    err = "Could not start the blur pipeline";
    teardown();
    g_remove(part_.c_str());
    done_ = nullptr;
    return false;
  }
  return true;
}

double BlurExporter::progress() const {
  if (!pipeline_) return -1;
  gint64 pos = 0, dur = 0;
  if (!gst_element_query_position(pipeline_, GST_FORMAT_TIME, &pos)) return -1;
  if (!gst_element_query_duration(pipeline_, GST_FORMAT_TIME, &dur) || dur <= 0) return -1;
  return std::clamp(double(pos) / double(dur), 0.0, 1.0);
}

gboolean BlurExporter::bus_cb(GstBus*, GstMessage* msg, gpointer self) {
  auto* b = static_cast<BlurExporter*>(self);
  switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_EOS:
      b->finish(true, "");
      break;
    case GST_MESSAGE_ERROR: {
      GError* e = nullptr;
      gchar* dbg = nullptr;
      gst_message_parse_error(msg, &e, &dbg);
      std::string text = e ? e->message : "Unknown pipeline error";
      if (dbg && *dbg) { text += " ("; text += dbg; text += ")"; }
      g_clear_error(&e);
      g_free(dbg);
      b->finish(false, text);
      break;
    }
    default:
      break;
  }
  return G_SOURCE_CONTINUE;
}

void BlurExporter::pad_added_cb(GstElement*, GstPad* pad, gpointer self) {
  auto* b = static_cast<BlurExporter*>(self);
  GstCaps* caps = gst_pad_get_current_caps(pad);
  if (!caps) caps = gst_pad_query_caps(pad, nullptr);
  if (!caps) return;
  if (gst_caps_is_empty(caps)) { gst_caps_unref(caps); return; }
  const gchar* name = gst_structure_get_name(gst_caps_get_structure(caps, 0));
  const bool is_audio = name && g_str_has_prefix(name, "audio/");
  const bool is_video = name && (g_str_has_prefix(name, "video/") || g_str_equal(name, "ANY"));
  if (is_audio && !b->audio_linked_) {
    b->audio_linked_ = true;
    b->link_audio(pad);
  } else if (is_video && !b->video_linked_) {
    b->video_linked_ = true;
    b->link_video(pad);
  }
  gst_caps_unref(caps);
}

void BlurExporter::link_video(GstPad* pad) {
  GstElement* vin = gst_bin_get_by_name(GST_BIN(pipeline_), "vin");
  if (!vin) return;
  GstPad* sp = gst_element_get_static_pad(vin, "sink");
  if (sp) {
    if (!gst_pad_is_linked(sp)) gst_pad_link(pad, sp);
    gst_object_unref(sp);
  }
  gst_object_unref(vin);
}

void BlurExporter::link_audio(GstPad* pad) {
  const char* enc = has_element("avenc_aac") ? "avenc_aac"
                    : has_element("voaacenc") ? "voaacenc" : nullptr;
  if (!enc) {
    GstElement* fs = gst_element_factory_make("fakesink", nullptr);
    if (!fs) return;
    g_object_set(fs, "sync", FALSE, "async", FALSE, nullptr);
    gst_bin_add(GST_BIN(pipeline_), fs);
    gst_element_sync_state_with_parent(fs);
    GstPad* sp = gst_element_get_static_pad(fs, "sink");
    if (sp) {
      gst_pad_link(pad, sp);
      gst_object_unref(sp);
    }
    return;
  }
  GstElement* q = gst_element_factory_make("queue", nullptr);
  GstElement* conv = gst_element_factory_make("audioconvert", nullptr);
  GstElement* res = gst_element_factory_make("audioresample", nullptr);
  GstElement* ae = gst_element_factory_make(enc, nullptr);
  GstElement* parse = gst_element_factory_make("aacparse", nullptr);
  if (!q || !conv || !res || !ae || !parse) return;
  g_object_set(q, "max-size-buffers", 0u, "max-size-bytes", 0u, "max-size-time",
               guint64(5) * GST_SECOND, nullptr);
  g_object_set(ae, "bitrate", 128000, nullptr);
  gst_bin_add_many(GST_BIN(pipeline_), q, conv, res, ae, parse, nullptr);
  gst_element_link_many(q, conv, res, ae, parse, nullptr);
  for (GstElement* el : {q, conv, res, ae, parse}) gst_element_sync_state_with_parent(el);
  GstPad* qs = gst_element_get_static_pad(q, "sink");
  if (qs) {
    gst_pad_link(pad, qs);
    gst_object_unref(qs);
  }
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

void BlurExporter::blur_draw_cb(GstElement*, cairo_t* cr, guint64 timestamp, guint64 duration,
                                gpointer self) {
  auto* b = static_cast<BlurExporter*>(self);
  if (!b || !cr || b->rules_.empty() || timestamp == GST_CLOCK_TIME_NONE) return;
  cairo_surface_t* surface = cairo_get_target(cr);
  if (!surface || cairo_surface_get_type(surface) != CAIRO_SURFACE_TYPE_IMAGE) return;
  const int W = cairo_image_surface_get_width(surface);
  const int H = cairo_image_surface_get_height(surface);
  if (W <= 0 || H <= 0) return;
  const double t = double(timestamp) / double(GST_SECOND);
  const double fdur = (duration != GST_CLOCK_TIME_NONE && duration > 0)
                          ? double(duration) / double(GST_SECOND)
                          : 0.0;
  for (size_t i = 0; i < b->rules_.size(); ++i) {
    const BlurRule& r = b->rules_[i];
    if (!r.active_at(t, fdur)) continue;
    const int x = int(std::lround(r.x * W));
    const int y = int(std::lround(r.y * H));
    const int w = int(std::lround(r.w * W));
    const int h = int(std::lround(r.h * H));
    if (w >= 2 && h >= 2 && blur_surface_region(surface, x, y, w, h, 0)) {
      std::lock_guard<std::mutex> lk(b->counts_mu_);
      if (i < b->frames_blurred_.size()) ++b->frames_blurred_[i];
    }
  }
}

void BlurExporter::teardown() {
  if (bus_watch_) {
    g_source_remove(bus_watch_);
    bus_watch_ = 0;
  }
  if (pipeline_) {
    gst_element_set_state(pipeline_, GST_STATE_NULL);
    for (GstElement** el : {&dec_, &mux_}) {
      if (*el) { gst_object_unref(*el); *el = nullptr; }
    }
    gst_object_unref(pipeline_);
    pipeline_ = nullptr;
  }
  video_linked_ = audio_linked_ = false;
}

void BlurExporter::finish(bool ok, const std::string& err) {
  if (!pipeline_) return;
  std::vector<uint64_t> counts;
  {
    std::lock_guard<std::mutex> lk(counts_mu_);
    counts = frames_blurred_;
  }
  teardown();
  Done cb = std::move(done_);
  done_ = nullptr;
  std::string e = err;
  if (ok && g_rename(part_.c_str(), out_.c_str()) != 0) {
    ok = false;
    e = "Could not write the blurred video file";
  }
  if (!ok) g_remove(part_.c_str());
  if (cb) cb(ok, out_, e, counts);
}

}  // namespace wr
