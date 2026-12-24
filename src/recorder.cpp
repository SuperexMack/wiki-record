#include "recorder.h"
#include "border.h"
#include <gst/app/gstappsrc.h>
#include <glib/gstdio.h>
#include <cmath>
#include <unistd.h>
#include <algorithm>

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

Recorder::~Recorder() {
  cleanup_click_audio();
  if (pipeline_) {
    gst_element_set_state(pipeline_, GST_STATE_NULL);
    gst_object_unref(pipeline_);
  }
  if (bus_watch_) g_source_remove(bus_watch_);
  if (stop_timer_) g_source_remove(stop_timer_);
}

double Recorder::elapsed() const {
  if (state_ == RecState::Idle) return 0;
  gint64 now = g_get_monotonic_time();
  gint64 paused = paused_total_us_;
  if (state_ == RecState::Paused) paused += now - pause_start_us_;
  return std::max<gint64>(0, now - start_us_ - paused) / 1e6;
}

void Recorder::set_state(RecState s) {
  state_ = s;
  if (on_state) on_state(s);
}

std::string Recorder::build_description(const RecordOptions& o, std::string& err) {
  std::string src;
  const int fps = o.fps;

  if (wayland_) {
    if (!screencast_open(cast_, o.show_cursor, err)) return "";
    // always-copy=true keeps DMABuf frames from PipeWire out of the pipeline and
    // gives videoconvert plain system memory; without it compositors such as
    // Pop!_OS on Wayland fail caps negotiation with "Internal data stream error".
    src = "pipewiresrc fd=" + std::to_string(cast_.fd) + " path=" + std::to_string(cast_.node) +
          " always-copy=true do-timestamp=true keepalive-time=1000 ! videoconvert ! videorate ! "
          "video/x-raw,framerate=" + std::to_string(fps) + "/1";
    if (o.area.valid() && o.monitor.valid() && cast_.width > 0) {
      // Region given in logical screen coordinates -> scale to the stream's pixel size.
      double sx = double(cast_.width) / o.monitor.w, sy = double(cast_.height) / o.monitor.h;
      int l = int((o.area.x - o.monitor.x) * sx) & ~1, t = int((o.area.y - o.monitor.y) * sy) & ~1;
      int w = int(o.area.w * sx) & ~1, h = int(o.area.h * sy) & ~1;
      int r = std::max(0, cast_.width - l - w), b = std::max(0, cast_.height - t - h);
      src += " ! videocrop left=" + std::to_string(l) + " top=" + std::to_string(t) +
             " right=" + std::to_string(r) + " bottom=" + std::to_string(b);
    }
  } else {
    Rect r = o.area.valid() ? o.area : o.monitor;
    if (!r.valid()) { err = "No display geometry available"; return ""; }
    int w = r.w & ~1, h = r.h & ~1;               // encoders want even sizes
    src = "ximagesrc use-damage=false show-pointer=" + std::string(o.show_cursor ? "true" : "false") +
          " startx=" + std::to_string(r.x) + " starty=" + std::to_string(r.y) +
          " endx=" + std::to_string(r.x + w - 1) + " endy=" + std::to_string(r.y + h - 1) +
          " ! video/x-raw,framerate=" + std::to_string(fps) + "/1";
  }

  // The border is drawn on BGRx frames before they are converted for the encoder.
  const std::string border = o.border_style >= 0
      ? " ! videoconvert ! video/x-raw,format=BGRx ! cairooverlay name=border" : "";
  std::string enc =
      " ! queue leaky=downstream max-size-buffers=8 max-size-bytes=0 max-size-time=0" + border +
      " ! videoconvert ! video/x-raw,format=I420"
      " ! x264enc tune=zerolatency speed-preset=ultrafast pass=quant quantizer=" +
      std::to_string(quantizer_for(o.quality)) + " key-int-max=" + std::to_string(fps * 2) +
      " ! h264parse"
      " ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=3000000000 ! mux. ";

  std::string mux = (o.format == "mkv") ? "matroskamux name=mux" : "mp4mux name=mux";
  std::string audio;
  const bool audio_sources = o.mic || o.system_audio;
  if (audio_sources || o.click_sound) {
    const char* aenc = has_element("avenc_aac") ? "avenc_aac bitrate=128000"
                       : has_element("voaacenc") ? "voaacenc bitrate=128000" : nullptr;
    bool ok = aenc && has_element("audiomixer") && has_element("audioconvert");
    if (audio_sources) ok = ok && has_element("pulsesrc");
    if (o.click_sound) ok = ok && has_element("appsrc");
    if (!ok) {
      err = o.click_sound && !audio_sources
          ? "Click sound needs GStreamer audiomixer, appsrc and an AAC encoder (install gstreamer1.0-libav, -base and -good)."
          : "Audio recording needs gstreamer1.0-libav (AAC), -plugins-base and -pulseaudio.";
      return "";
    }
    auto branch = [&](const std::string& dev, const char* volname) {
      std::string s = "pulsesrc provide-clock=false do-timestamp=true";
      if (!dev.empty()) s += " device=" + quote(dev);
      s += " ! audio/x-raw ! audioconvert ! audioresample ! audio/x-raw,rate=48000,channels=2"
           " ! volume volume=0.7 name=" + std::string(volname) +
           " ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=3000000000 ! amix. ";
      return s;
    };
    audio = "audiomixer name=amix ! audio/x-raw,rate=48000,channels=2 ! audioconvert ! " +
            std::string(aenc) +
            " ! aacparse ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=3000000000 ! mux. ";
    if (o.click_sound) {
      // Deliberately non-live: the recorder pushes click-audio chunks from a
      // timer, so they can arrive a few ms after their PTS. If this source is
      // marked live, audiomixer clips those late chunks at its 10 ms output
      // block boundaries, chopping the pop into a blurry crackle. As a
      // non-live source the mixer simply waits for every pushed chunk.
      audio += "appsrc name=clicksrc format=time block=false "
               "! audioconvert ! audio/x-raw,rate=48000,channels=2,format=S16LE "
               "! queue max-size-buffers=0 max-size-bytes=0 max-size-time=3000000000 ! amix. ";
    }
    if (o.mic) audio += branch(o.mic_device, "micvol");
    if (o.system_audio) audio += branch(o.system_device, "sysvol");
  }
  return src + enc + audio + mux + " ! filesink location=" + quote(o.path);
}

bool Recorder::start(const RecordOptions& opts, std::string& err) {
  if (state_ != RecState::Idle) { err = "A recording is already in progress"; return false; }
  if (!gst_is_initialized()) gst_init(nullptr, nullptr);
  for (const char* el : {"x264enc", "videoconvert", "h264parse"}) {
    if (!has_element(el)) {
      err = std::string("Missing GStreamer element '") + el +
            "'. Install gstreamer1.0-plugins-ugly / -good / -base.";
      return false;
    }
  }
  opts_ = opts;
  wayland_ = session_is_wayland();

  gchar* dir = g_path_get_dirname(opts_.path.c_str());
  g_mkdir_with_parents(dir, 0755);
  g_free(dir);

  std::string desc = build_description(opts_, err);
  if (desc.empty()) return false;

  GError* e = nullptr;
  pipeline_ = gst_parse_launch(desc.c_str(), &e);
  if (!pipeline_ || e) {
    err = std::string("Pipeline error: ") + (e ? e->message : "unknown");
    g_clear_error(&e);
    if (pipeline_) { gst_object_unref(pipeline_); pipeline_ = nullptr; }
    if (wayland_) screencast_close(cast_);
    return false;
  }
  if (opts_.border_style >= 0) attach_border(pipeline_, opts_.border_style);
  if (opts_.click_sound) {
    click_src_ = gst_bin_get_by_name(GST_BIN(pipeline_), "clicksrc");
    if (!click_src_) {
      err = "Could not create the click sound audio source";
      gst_element_set_state(pipeline_, GST_STATE_NULL);
      gst_object_unref(pipeline_); pipeline_ = nullptr;
      if (wayland_) { screencast_close(cast_); if (cast_.fd >= 0) close(cast_.fd); cast_.fd = -1; }
      return false;
    }
    GstCaps* caps = gst_caps_new_simple("audio/x-raw",
                                        "format", G_TYPE_STRING, "S16LE",
                                        "layout", G_TYPE_STRING, "interleaved",
                                        "rate", G_TYPE_INT, ClickSynth::kRate,
                                        "channels", G_TYPE_INT, ClickSynth::kChannels, nullptr);
    gst_app_src_set_caps(GST_APP_SRC(click_src_), caps);
    gst_caps_unref(caps);
  }
  GstBus* bus = gst_element_get_bus(pipeline_);
  bus_watch_ = gst_bus_add_watch(bus, bus_cb, this);
  gst_object_unref(bus);

  if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    err = "Could not start the capture pipeline";
    gst_element_set_state(pipeline_, GST_STATE_NULL);
    g_source_remove(bus_watch_); bus_watch_ = 0;
    if (click_src_) { gst_object_unref(click_src_); click_src_ = nullptr; }
    gst_object_unref(pipeline_); pipeline_ = nullptr;
    if (wayland_) { screencast_close(cast_); if (cast_.fd >= 0) close(cast_.fd); cast_.fd = -1; }
    return false;
  }
  start_us_ = g_get_monotonic_time();
  paused_total_us_ = 0;
  if (click_src_) {
    click_synth_.reset();
    click_samples_ = 0;
    click_timer_ = g_timeout_add(10, click_timer_cb, this);
  }
  set_state(RecState::Recording);
  return true;
}

void Recorder::pause() {
  if (state_ != RecState::Recording || !pipeline_) return;
  // For live sources the running time stops while PAUSED, so the file has no gap.
  gst_element_set_state(pipeline_, GST_STATE_PAUSED);
  pause_start_us_ = g_get_monotonic_time();
  set_state(RecState::Paused);
}

void Recorder::resume() {
  if (state_ != RecState::Paused || !pipeline_) return;
  paused_total_us_ += g_get_monotonic_time() - pause_start_us_;
  gst_element_set_state(pipeline_, GST_STATE_PLAYING);
  set_state(RecState::Recording);
}

void Recorder::stop() {
  if (!pipeline_ || state_ == RecState::Idle || state_ == RecState::Stopping) return;
  if (state_ == RecState::Paused) {
    paused_total_us_ += g_get_monotonic_time() - pause_start_us_;
    gst_element_set_state(pipeline_, GST_STATE_PLAYING);
  }
  set_state(RecState::Stopping);
  end_click_audio();
  gst_element_send_event(pipeline_, gst_event_new_eos());   // muxer writes its index on EOS
  stop_timer_ = g_timeout_add_seconds(10, stop_timeout_cb, this);
}

void Recorder::set_mic_muted(bool m) {
  if (!pipeline_) return;
  GstElement* v = gst_bin_get_by_name(GST_BIN(pipeline_), "micvol");
  if (v) { g_object_set(v, "mute", m, nullptr); gst_object_unref(v); }
}

void Recorder::set_system_muted(bool m) {
  if (!pipeline_) return;
  GstElement* v = gst_bin_get_by_name(GST_BIN(pipeline_), "sysvol");
  if (v) { g_object_set(v, "mute", m, nullptr); gst_object_unref(v); }
}

void Recorder::trigger_click_sound() {
  if (!click_src_ || !opts_.click_sound || state_ != RecState::Recording) return;
  int64_t at = int64_t(std::llround(elapsed() * ClickSynth::kRate));
  if (at < click_samples_) at = click_samples_;
  click_synth_.trigger(at);
}

gboolean Recorder::click_timer_cb(gpointer self) {
  auto* r = static_cast<Recorder*>(self);
  if (r->state_ == RecState::Recording) r->push_click_audio();
  return G_SOURCE_CONTINUE;
}

void Recorder::push_click_audio() {
  if (!click_src_ || !pipeline_) return;
  const int64_t target = int64_t(std::llround(elapsed() * ClickSynth::kRate));
  int64_t frames = target - click_samples_;
  if (frames <= 0) return;

  // If the app was stalled for a long time, don't build a huge catch-up buffer.
  if (frames > ClickSynth::kRate) {
    click_samples_ = target - ClickSynth::kRate / 100;
    frames = target - click_samples_;
  }

  const size_t bytes = size_t(frames) * ClickSynth::kChannels * sizeof(int16_t);
  GstBuffer* buf = gst_buffer_new_allocate(nullptr, bytes, nullptr);
  if (!buf) return;
  GstMapInfo map;
  if (!gst_buffer_map(buf, &map, GST_MAP_WRITE)) {
    gst_buffer_unref(buf);
    return;
  }
  click_synth_.mix(click_samples_, int(frames), reinterpret_cast<int16_t*>(map.data));
  gst_buffer_unmap(buf, &map);
  GST_BUFFER_PTS(buf) = gst_util_uint64_scale(click_samples_, GST_SECOND, ClickSynth::kRate);
  GST_BUFFER_DURATION(buf) = gst_util_uint64_scale(frames, GST_SECOND, ClickSynth::kRate);
  gst_app_src_push_buffer(GST_APP_SRC(click_src_), buf);
  click_samples_ += frames;
}

void Recorder::end_click_audio() {
  if (click_timer_) {
    g_source_remove(click_timer_);
    click_timer_ = 0;
  }
  if (!click_src_) return;
  push_click_audio();
  gst_app_src_end_of_stream(GST_APP_SRC(click_src_));
}

void Recorder::cleanup_click_audio() {
  if (click_timer_) {
    g_source_remove(click_timer_);
    click_timer_ = 0;
  }
  if (click_src_) {
    gst_object_unref(click_src_);
    click_src_ = nullptr;
  }
  click_synth_.reset();
  click_samples_ = 0;
}

gboolean Recorder::bus_cb(GstBus*, GstMessage* msg, gpointer self) {
  static_cast<Recorder*>(self)->handle_message(msg);
  return G_SOURCE_CONTINUE;
}

gboolean Recorder::stop_timeout_cb(gpointer self) {
  auto* r = static_cast<Recorder*>(self);
  r->stop_timer_ = 0;
  if (r->state_ == RecState::Stopping) r->finish(false, "Timed out while finalizing the file");
  return G_SOURCE_REMOVE;
}

void Recorder::handle_message(GstMessage* msg) {
  switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_EOS:
      finish(true, "");
      break;
    case GST_MESSAGE_ERROR: {
      GError* e = nullptr;
      gchar* dbg = nullptr;
      gst_message_parse_error(msg, &e, &dbg);
      std::string text = e ? e->message : "Unknown pipeline error";
      g_clear_error(&e);
      g_free(dbg);
      finish(false, text);
      break;
    }
    default:
      break;
  }
}

void Recorder::finish(bool ok, const std::string& err) {
  if (!pipeline_) return;
  if (stop_timer_) { g_source_remove(stop_timer_); stop_timer_ = 0; }
  cleanup_click_audio();
  gst_element_set_state(pipeline_, GST_STATE_NULL);
  gst_object_unref(pipeline_);
  pipeline_ = nullptr;
  if (bus_watch_) { g_source_remove(bus_watch_); bus_watch_ = 0; }
  if (wayland_) {
    screencast_close(cast_);
    if (cast_.fd >= 0) { close(cast_.fd); cast_.fd = -1; }
  }
  std::string path = opts_.path;
  set_state(RecState::Idle);
  if (ok) { if (on_finished) on_finished(path); }
  else if (on_error) on_error(err);
}

}  // namespace wr