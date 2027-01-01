#include "recorder.h"
#include "border.h"
#include "privacy_blur.h"
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>
#include <gdk/gdk.h>
#include <glib/gstdio.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unistd.h>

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

struct LiveBlurOverlay {
  std::vector<BlurRule> rules;
};

void live_blur_draw_cb(GstElement*, cairo_t* cr, guint64, guint64, gpointer data) {
  auto* ov = static_cast<LiveBlurOverlay*>(data);
  if (!ov || !cr) return;
  cairo_surface_t* surface = cairo_get_target(cr);
  if (!surface || cairo_surface_get_type(surface) != CAIRO_SURFACE_TYPE_IMAGE) return;
  const int W = cairo_image_surface_get_width(surface);
  const int H = cairo_image_surface_get_height(surface);
  if (W <= 0 || H <= 0) return;
  for (const BlurRule& r : ov->rules) {
    if (!r.rect_valid()) continue;
    const int x = int(std::lround(r.x * W));
    const int y = int(std::lround(r.y * H));
    const int w = int(std::lround(r.w * W));
    const int h = int(std::lround(r.h * H));
    if (w >= 2 && h >= 2) blur_surface_region(surface, x, y, w, h, 0);
  }
}

void attach_live_blur(GstElement* pipeline, const std::vector<BlurRule>& rules) {
  GstElement* el = gst_bin_get_by_name(GST_BIN(pipeline), "liveblur");
  if (!el) return;
  auto* ov = new LiveBlurOverlay{rules};
  g_object_set_data_full(G_OBJECT(el), "wr-live-blur", ov,
                         [](gpointer p) { delete static_cast<LiveBlurOverlay*>(p); });
  g_signal_connect(el, "draw", G_CALLBACK(live_blur_draw_cb), ov);
  gst_object_unref(el);
}

}  // namespace

Recorder::~Recorder() {
  cleanup_click_audio();
  if (pipeline_) {
    gst_element_set_state(pipeline_, GST_STATE_NULL);
    cleanup_cursor_overlay();
    gst_object_unref(pipeline_);
    pipeline_ = nullptr;
  }
  cleanup_cursor_overlay();
  cleanup_laser();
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

std::string Recorder::build_description(const RecordOptions& o, bool want_cursor_metadata,
                                        bool system_memory, std::string& err) {
  std::string src;
  const int fps = o.fps;
  crop_left_ = crop_top_ = crop_right_ = crop_bottom_ = 0;

  if (wayland_) {
    // Laser drawing also needs cursor position metadata, even when Smart Zoom
    // is off, so request it whenever either feature needs the pointer.
    if (!screencast_open(cast_, o.show_cursor, want_cursor_metadata, err)) return "";
    // Buffer memory type is decided by the start() retry ladder. DMABuf is
    // tried first: on mutter 50.1 SHM screencast streams freeze for the
    // duration of any fullscreen direct-scanout window. SystemMemory
    // (always-copy) is the fallback for backends whose DMABuf modifiers
    // cannot be imported (e.g. some COSMIC setups).
    if (system_memory) {
      src = "pipewiresrc name=pwsrc fd=" + std::to_string(cast_.fd) + " path=" +
            std::to_string(cast_.node) +
            " always-copy=true do-timestamp=true keepalive-time=1000"
            " ! video/x-raw(memory:SystemMemory)"
            " ! videoconvert ! videorate ! "
            "video/x-raw,framerate=" + std::to_string(fps) + "/1";
    } else {
      src = "pipewiresrc name=pwsrc fd=" + std::to_string(cast_.fd) + " path=" +
            std::to_string(cast_.node) +
            " always-copy=false do-timestamp=true keepalive-time=1000"
            " ! videoconvert ! videorate ! "
            "video/x-raw,framerate=" + std::to_string(fps) + "/1";
    }
    if (o.area.valid() && (!o.monitor.valid() || cast_.width <= 0))
      g_warning("Wayland region crop skipped: monitor %dx%d stream %dx%d", o.monitor.w,
                o.monitor.h, cast_.width, cast_.height);
    if (o.area.valid() && o.monitor.valid() && cast_.width > 0) {
      // Region given in logical screen coordinates -> scale to the stream's pixel size.
      double sx = double(cast_.width) / o.monitor.w, sy = double(cast_.height) / o.monitor.h;
      int l = int((o.area.x - o.monitor.x) * sx) & ~1, t = int((o.area.y - o.monitor.y) * sy) & ~1;
      int w = int(o.area.w * sx) & ~1, h = int(o.area.h * sy) & ~1;
      int r = std::max(0, cast_.width - l - w), b = std::max(0, cast_.height - t - h);
      crop_left_ = l;
      crop_top_ = t;
      crop_right_ = r;
      crop_bottom_ = b;
      src += " ! videocrop left=" + std::to_string(l) + " top=" + std::to_string(t) +
             " right=" + std::to_string(r) + " bottom=" + std::to_string(b);
    }
    // Cursor-metadata mode leaves the cursor out of the frames; draw a standard
    // arrow ourselves so the recording still shows it when requested.
    if (cast_.cursor_metadata && o.show_cursor) {
      src += " ! videoconvert ! video/x-raw,format=BGRx ! cairooverlay name=cursor";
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

  // Live privacy blur is applied to the ordinary screen frames during capture,
  // so the selected areas stay blurred in the recording for the whole video.
  const bool live_blur = o.live_blur && !o.live_blur_rules.empty();
  const std::string live =
      live_blur
          ? " ! videoconvert ! video/x-raw,format=BGRx ! cairooverlay name=liveblur"
          : "";
  // Laser strokes are drawn in the screen-frame space before any border
  // decoration, so they stay on the recorded screen content with a border.
  const std::string laser = (o.laser && o.laser_burn_in)
      ? " ! videoconvert ! video/x-raw,format=BGRx ! cairooverlay name=laser" : "";
  // The border is drawn on BGRx frames before they are converted for the encoder.
  const std::string border = o.border_style >= 0
      ? " ! videoconvert ! video/x-raw,format=BGRx ! cairooverlay name=border" : "";
  std::string enc =
      " ! queue leaky=downstream max-size-buffers=8 max-size-bytes=0 max-size-time=0" + live +
      laser + border +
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
  pipeline_desc_.clear();
  if (state_ != RecState::Idle) { err = "A recording is already in progress"; return false; }
  if (!gst_is_initialized()) gst_init(nullptr, nullptr);
  for (const char* el : {"x264enc", "videoconvert", "h264parse"}) {
    if (!has_element(el)) {
      err = std::string("Missing GStreamer element '") + el +
            "'. Install gstreamer1.0-plugins-ugly / -good / -base.";
      return false;
    }
  }
  if (((opts.live_blur && !opts.live_blur_rules.empty()) || opts.border_style >= 0 ||
       (opts.laser && opts.laser_burn_in)) &&
      !has_element("cairooverlay")) {
    err = "Missing GStreamer element 'cairooverlay'. Install gstreamer1.0-plugins-bad.";
    return false;
  }
  cleanup_laser();
  opts_ = opts;
  wayland_ = session_is_wayland();
  {
    std::lock_guard<std::mutex> lk(cursor_mu_);
    have_cursor_ = false;
    cursor_visible_ = false;
    cursor_nx_ = cursor_ny_ = 0.5;
    cursor_px_ = cursor_py_ = 0;
    cursor_frame_w_ = cursor_frame_h_ = 0;
  }

  gchar* dir = g_path_get_dirname(opts_.path.c_str());
  g_mkdir_with_parents(dir, 0755);
  g_free(dir);

  // Retry ladder for Wayland capture backends that advertise a mode they
  // then fail to deliver (cursor-metadata streams dying during preroll, or
  // DMABuf modifiers that cannot be imported): DMABuf first (SHM streams
  // freeze during fullscreen direct scanout on mutter 50.1), then embedded
  // cursor, then system-memory frames. Recording keeps working at the first
  // stage the backend can actually deliver; Smart Zoom / laser pointer
  // tracking degrade gracefully instead of aborting the recording.
  struct CaptureAttempt { bool want_metadata; bool system_memory; };
  std::vector<CaptureAttempt> attempts;
  if (opts_.track_cursor || opts_.laser) attempts.push_back({true, false});
  attempts.push_back({false, false});
  attempts.push_back({false, true});
  for (size_t attempt = 0; attempt < attempts.size(); ++attempt) {
  std::string desc =
      build_description(opts_, attempts[attempt].want_metadata, attempts[attempt].system_memory, err);
  if (desc.empty()) return false;
  pipeline_desc_ = desc;

  GError* e = nullptr;
  pipeline_ = gst_parse_launch(desc.c_str(), &e);
  if (!pipeline_ || e) {
    err = std::string("Pipeline error: ") + (e ? e->message : "unknown");
    g_clear_error(&e);
    if (pipeline_) { gst_object_unref(pipeline_); pipeline_ = nullptr; }
    cleanup_laser();
    if (wayland_) {
      screencast_close(cast_);
      if (cast_.fd >= 0) { close(cast_.fd); cast_.fd = -1; }
    }
    return false;
  }
  if (opts_.live_blur && !opts_.live_blur_rules.empty())
    attach_live_blur(pipeline_, opts_.live_blur_rules);
  if (opts_.laser) {
    laser_overlay_.configure(opts_.laser_duration_sec, opts_.laser_width);
    GstElement* el = gst_bin_get_by_name(GST_BIN(pipeline_), "laser");
    if (el) {
      g_signal_connect(el, "draw", G_CALLBACK(laser_draw_cb), this);
      gst_object_unref(el);
    }
  }
  if (opts_.border_style >= 0) attach_border(pipeline_, opts_.border_style);
  // Cursor metadata is needed even when the arrow itself is hidden, because
  // Wayland Smart Zoom and laser drawing both read the pointer position here.
  if (cast_.cursor_metadata) attach_cursor_overlay();
  if (opts_.click_sound) {
    click_src_ = gst_bin_get_by_name(GST_BIN(pipeline_), "clicksrc");
    if (!click_src_) {
      err = "Could not create the click sound audio source";
      gst_element_set_state(pipeline_, GST_STATE_NULL);
      cleanup_cursor_overlay();
      cleanup_laser();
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

  GstStateChangeReturn change = gst_element_set_state(pipeline_, GST_STATE_PLAYING);
  GstStateChangeReturn preroll = change;
  if (change == GST_STATE_CHANGE_ASYNC) {
    GstState cur = GST_STATE_NULL;
    preroll = gst_element_get_state(pipeline_, &cur, nullptr, 1 * GST_SECOND);
  }
  bool failed = change == GST_STATE_CHANGE_FAILURE || preroll == GST_STATE_CHANGE_FAILURE;
  if (!failed && wayland_ && cast_.cursor_metadata) {
    // Some backends accept the stream and kill it a few hundred ms later
    // (pipewiresrc "streaming stopped"). Pump the bus briefly so that early
    // error is caught here, where retrying without cursor metadata is safe.
    in_start_pump_ = true;
    early_failure_ = false;
    gint64 deadline = g_get_monotonic_time() + 2 * GST_SECOND;
    while (!early_failure_ && g_get_monotonic_time() < deadline) {
      g_main_context_iteration(nullptr, FALSE);
      g_usleep(5000);
    }
    in_start_pump_ = false;
    failed = early_failure_;
  }
  if (!failed) break;

  err = "Could not start the capture pipeline";
  gst_element_set_state(pipeline_, GST_STATE_NULL);
  cleanup_cursor_overlay();
  cleanup_laser();
  if (bus_watch_) { g_source_remove(bus_watch_); bus_watch_ = 0; }
  if (click_src_) { gst_object_unref(click_src_); click_src_ = nullptr; }
  gst_object_unref(pipeline_); pipeline_ = nullptr;
  if (wayland_) { screencast_close(cast_); if (cast_.fd >= 0) close(cast_.fd); cast_.fd = -1; }
  if (attempt + 1 >= attempts.size()) return false;
  g_message("Capture pipeline failed; retrying with fallback capture settings");
  }
  start_us_ = g_get_monotonic_time();
  paused_total_us_ = 0;
  if (opts_.laser) {
    laser_now_sec_.store(0.0);
    laser_wayland_button_down_ = false;
    laser_timer_ = g_timeout_add(10, laser_timer_cb, this);
  }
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
  if (laser_timer_) { g_source_remove(laser_timer_); laser_timer_ = 0; }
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

void Recorder::laser_button(bool down) {
  if (!opts_.laser || !wayland_) return;
  laser_wayland_button_down_ = down;
  if (state_ == RecState::Recording) laser_tick();
}

void Recorder::set_laser_drawing(bool on) {
  if (!on) {
    laser_overlay_pointer_active_ = false;
    laser_overlay_pointer_down_ = false;
    laser_overlay_pointer_have_ = false;
  }
  laser_drawing_.store(on);
  if (state_ == RecState::Recording) laser_tick();
}

void Recorder::set_laser_pointer(bool down, bool have, double nx, double ny) {
  if (!opts_.laser || !wayland_) return;
  laser_overlay_pointer_active_ = true;
  laser_overlay_pointer_down_ = down;
  laser_overlay_pointer_have_ = have;
  laser_overlay_pointer_nx_ = nx;
  laser_overlay_pointer_ny_ = ny;
  if (state_ == RecState::Recording) laser_tick();
}

void Recorder::clear_laser() {
  laser_overlay_.reset();
}

void Recorder::draw_laser_live(cairo_t* cr, int width, int height) const {
  laser_overlay_.draw(cr, laser_now_sec_.load(), width, height);
}

void Recorder::cleanup_laser() {
  if (laser_timer_) {
    g_source_remove(laser_timer_);
    laser_timer_ = 0;
  }
  laser_overlay_.reset();
  laser_now_sec_.store(0.0);
  laser_wayland_button_down_ = false;
  laser_overlay_pointer_active_ = false;
  laser_overlay_pointer_down_ = false;
  laser_overlay_pointer_have_ = false;
  laser_block_rect_ = Rect{};
}

gboolean Recorder::laser_timer_cb(gpointer self) {
  static_cast<Recorder*>(self)->laser_tick();
  return G_SOURCE_CONTINUE;
}

void Recorder::laser_tick() {
  if (!opts_.laser) return;
  const double now = elapsed();
  if (state_ != RecState::Recording) {
    if (state_ == RecState::Paused) {
      laser_now_sec_.store(now);
      laser_overlay_.finish_active(now);
    }
    return;
  }
  laser_now_sec_.store(now);
  if (!laser_drawing_.load()) {
    laser_overlay_.sample(now, false, false, 0.0, 0.0);
    return;
  }

  bool down = false, have = false;
  double nx = 0.0, ny = 0.0;
  if (wayland_ && laser_overlay_pointer_active_) {
    down = laser_overlay_pointer_down_;
    have = laser_overlay_pointer_have_;
    nx = laser_overlay_pointer_nx_;
    ny = laser_overlay_pointer_ny_;
  } else if (wayland_) {
    down = laser_wayland_button_down_;
    have = cursor_visible_position(nx, ny);
  } else {
    GdkDisplay* display = gdk_display_get_default();
    GdkSeat* seat = display ? gdk_display_get_default_seat(display) : nullptr;
    GdkDevice* ptr = seat ? gdk_seat_get_pointer(seat) : nullptr;
    GdkWindow* root = gdk_get_default_root_window();
    Rect area = opts_.laser_area.valid()
                    ? opts_.laser_area
                    : (opts_.area.valid() ? opts_.area : opts_.monitor);
    if (ptr && root && area.valid()) {
      gdouble px = 0, py = 0;
      GdkModifierType mask = GdkModifierType(0);
      gdk_window_get_device_position_double(root, ptr, &px, &py, &mask);
      const Rect& block = laser_block_rect_;
      const bool over_toolbar = block.valid() && px >= block.x && px < block.x + block.w &&
                                py >= block.y && py < block.y + block.h;
      if (!over_toolbar) {
        nx = (px - area.x) / double(area.w);
        ny = (py - area.y) / double(area.h);
        have = nx >= 0.0 && nx <= 1.0 && ny >= 0.0 && ny <= 1.0;
        down = (mask & GDK_BUTTON1_MASK) != 0;
      }
    }
  }
  laser_overlay_.sample(now, down, have, nx, ny);
}

void Recorder::laser_draw_cb(GstElement*, cairo_t* cr, guint64, guint64, gpointer self) {
  auto* r = static_cast<Recorder*>(self);
  r->laser_overlay_.draw(cr, r->laser_now_sec_.load());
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

void Recorder::attach_cursor_overlay() {
  GstElement* pwsrc = gst_bin_get_by_name(GST_BIN(pipeline_), "pwsrc");
  if (pwsrc) {
    GstPad* pad = gst_element_get_static_pad(pwsrc, "src");
    if (pad) {
      cursor_probe_pad_ = pad;  // keep the ref until cleanup
      cursor_probe_id_ = gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, cursor_probe_cb,
                                           this, nullptr);
    }
    gst_object_unref(pwsrc);
  }
  GstElement* el = gst_bin_get_by_name(GST_BIN(pipeline_), "cursor");
  if (el) {
    g_signal_connect(el, "draw", G_CALLBACK(cursor_draw_cb), this);
    gst_object_unref(el);
  }
}

void Recorder::cleanup_cursor_overlay() {
  if (cursor_probe_pad_) {
    if (cursor_probe_id_) gst_pad_remove_probe(cursor_probe_pad_, cursor_probe_id_);
    cursor_probe_id_ = 0;
    gst_object_unref(cursor_probe_pad_);
    cursor_probe_pad_ = nullptr;
  }
}

GstPadProbeReturn Recorder::cursor_probe_cb(GstPad*, GstPadProbeInfo* info, gpointer self) {
  auto* r = static_cast<Recorder*>(self);
  GstBuffer* buf = GST_PAD_PROBE_INFO_BUFFER(info);
  if (buf) r->update_cursor_from_buffer(buf);
  return GST_PAD_PROBE_OK;
}

void Recorder::update_cursor_from_buffer(GstBuffer* buf) {
  if (!buf || !cast_.cursor_metadata) return;
  GstVideoMeta* vm = gst_buffer_get_video_meta(buf);
  const int sw = vm ? int(vm->width) : cast_.width;
  const int sh = vm ? int(vm->height) : cast_.height;
  if (sw <= 0 || sh <= 0) return;
  const int fw = std::max(1, sw - crop_left_ - crop_right_);
  const int fh = std::max(1, sh - crop_top_ - crop_bottom_);
  const GQuark cursor_q = g_quark_from_static_string("cursor");
  GstVideoRegionOfInterestMeta* found = nullptr;
  gpointer state = nullptr;
  while (GstMeta* meta = gst_buffer_iterate_meta_filtered(
             buf, &state, GST_VIDEO_REGION_OF_INTEREST_META_API_TYPE)) {
    auto* roi = reinterpret_cast<GstVideoRegionOfInterestMeta*>(meta);
    if (roi->roi_type == cursor_q) {
      found = roi;
      break;
    }
  }
  std::lock_guard<std::mutex> lk(cursor_mu_);
  cursor_frame_w_ = fw;
  cursor_frame_h_ = fh;
  if (!found) {
    cursor_visible_ = false;
    return;
  }
  const int rx = int(found->x) - crop_left_;
  const int ry = int(found->y) - crop_top_;
  cursor_visible_ = true;
  cursor_px_ = rx;
  cursor_py_ = ry;
  cursor_nx_ = double(rx) / double(fw);
  cursor_ny_ = double(ry) / double(fh);
  have_cursor_ = true;
}

bool Recorder::cursor_normalized(double& x, double& y) const {
  std::lock_guard<std::mutex> lk(cursor_mu_);
  if (!have_cursor_) return false;
  x = cursor_nx_;
  y = cursor_ny_;
  return true;
}

bool Recorder::cursor_visible_position(double& x, double& y) const {
  std::lock_guard<std::mutex> lk(cursor_mu_);
  if (!have_cursor_ || !cursor_visible_) return false;
  x = cursor_nx_;
  y = cursor_ny_;
  return true;
}

void Recorder::cursor_draw_cb(GstElement*, cairo_t* cr, guint64, guint64, gpointer self) {
  auto* r = static_cast<Recorder*>(self);
  bool visible = false;
  int px = 0, py = 0, fh = 0;
  {
    std::lock_guard<std::mutex> lk(r->cursor_mu_);
    visible = r->cursor_visible_;
    px = r->cursor_px_;
    py = r->cursor_py_;
    fh = r->cursor_frame_h_;
  }
  if (!visible) return;
  cairo_surface_t* surf = cairo_get_target(cr);
  if (cairo_surface_get_type(surf) == CAIRO_SURFACE_TYPE_IMAGE) {
    fh = cairo_image_surface_get_height(surf);
  }
  const double size = std::clamp((fh > 0 ? fh / 45.0 : 24.0), 18.0, 48.0);
  cairo_save(cr);
  cairo_translate(cr, px, py);
  cairo_scale(cr, size / 24.0, size / 24.0);
  cairo_move_to(cr, 0, 0);
  cairo_line_to(cr, 0, 20);
  cairo_line_to(cr, 4.5, 15.5);
  cairo_line_to(cr, 8.0, 23.5);
  cairo_line_to(cr, 11.5, 22.0);
  cairo_line_to(cr, 8.0, 14.3);
  cairo_line_to(cr, 14.2, 14.3);
  cairo_close_path(cr);
  cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
  cairo_set_line_width(cr, 2.8);
  cairo_stroke_preserve(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);
  cairo_set_line_width(cr, 1.4);
  cairo_stroke(cr);
  cairo_restore(cr);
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
      // During the start pump an error is recorded for Recorder::start to
      // handle (possible retry without cursor metadata) instead of finishing.
      if (in_start_pump_) { early_failure_ = true; return; }
      GError* e = nullptr;
      gchar* dbg = nullptr;
      gst_message_parse_error(msg, &e, &dbg);
      const gchar* src = GST_MESSAGE_SRC_NAME(msg);
      std::string text = e ? e->message : "Unknown pipeline error";
      if (dbg && *dbg) {
        text += " (";
        if (src && *src) { text += src; text += ": "; }
        text += dbg;
        text += ")";
      }
      g_printerr("wiki-record: GStreamer error from %s: %s\n", src ? src : "pipeline",
                 text.c_str());
      if (!pipeline_desc_.empty())
        g_printerr("wiki-record: pipeline: %s\n", pipeline_desc_.c_str());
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
  cleanup_cursor_overlay();
  cleanup_laser();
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