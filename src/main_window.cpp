#include "main_window.h"
#include "region_selector.h"
#include "screenshot.h"
#include <glib/gstdio.h>
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace wr {

namespace {

const double kZoomLevels[3] = {1.5, 2.0, 2.5};

// Size of the screen inside the video frame for the current recording (1.0 = no border).
double g_content_scale = 1.0;

// Reads the same padding value that the border renderer uses.
double border_content_scale() {
  int padding = 8;
  gchar* path = g_build_filename(g_get_user_config_dir(), "wiki-record", "border.ini", nullptr);
  GKeyFile* kf = g_key_file_new();
  if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, nullptr) &&
      g_key_file_has_key(kf, "border", "padding", nullptr)) {
    padding = std::clamp(g_key_file_get_integer(kf, "border", "padding", nullptr), 3, 18);
  }
  g_key_file_free(kf);
  g_free(path);
  return 1.0 - 2.0 * padding / 100.0;
}

const char* kCss = R"CSS(
window.wr, .wr { background: #0f1012; color: #e6e6e8; font-family: "Inter", "Cantarell", "Noto Sans", sans-serif; font-size: 13px; }
headerbar.wr { background: #0f1012; border-bottom: 1px solid #1f2024; box-shadow: none; min-height: 44px; }
headerbar.wr .title { color: #e6e6e8; font-weight: 600; }
.wr stackswitcher button { background: transparent; border: none; box-shadow: none; color: #8b8d94; border-radius: 6px; padding: 4px 12px; min-height: 0; }
.wr stackswitcher button:checked { background: #1d1e22; color: #e6e6e8; }
.wr .card { background: #15161a; border: 1px solid #23252a; border-radius: 10px; padding: 14px; }
.wr .timer { font-size: 44px; font-weight: 300; font-feature-settings: "tnum"; letter-spacing: 1px; }
.wr .muted { color: #8b8d94; }
.wr .section { color: #8b8d94; font-size: 11px; font-weight: 600; letter-spacing: 1px; }
.wr .dot { color: #4a4c53; font-size: 14px; }
.wr .dot.rec { color: #e5484d; }
.wr .dot.paused { color: #f5a524; }
.wr .error { color: #ff6b70; }
.wr .ok { color: #44b978; }
.wr .warn { color: #f5a524; }
.wr .timing-row { padding: 5px 6px; border-radius: 8px; }
.wr .active-row { background: #1b1e2a; border: 1px solid #2c3354; }
.wr button { background: #1d1e22; color: #e6e6e8; border: 1px solid #2a2c32; border-radius: 8px; box-shadow: none; text-shadow: none; padding: 8px 14px; background-image: none; }
.wr button.small { padding: 4px 10px; font-size: 12px; }
.wr button:hover { background: #25262b; }
.wr button:disabled { color: #55575e; background: #15161a; border-color: #1f2024; }
.wr button.primary { background: #5e6ad2; border-color: #5e6ad2; color: #fff; font-weight: 600; }
.wr button.primary:hover { background: #6e7ae0; }
.wr button.primary:disabled { background: #2a2d4a; border-color: #2a2d4a; color: #6b6f99; }
.wr button.danger { background: #e5484d; border-color: #e5484d; color: #fff; font-weight: 600; }
.wr button.danger:disabled { background: #2b1b1d; border-color: #2b1b1d; color: #75484a; }
.wr combobox button, .wr combobox button.combo { padding: 5px 10px; }
.wr list, .wr row { background: transparent; }
.wr row { border-radius: 8px; padding: 8px 10px; }
.wr row:hover { background: #1a1b1f; }
.wr entry { background: #15161a; border: 1px solid #2a2c32; color: #e6e6e8; border-radius: 8px; }
.wr entry.error { border-color: #e5484d; color: #ff8a8e; }
.wr scrolledwindow, .wr viewport { background: transparent; }
.wr switch { background: #2a2c32; border: 1px solid #33353b; border-radius: 12px; color: transparent; }
.wr switch:checked { background: #5e6ad2; border-color: #5e6ad2; }
.wr switch slider { background: #e6e6e8; border: none; border-radius: 10px; }
.seltoolbar { background: #15161a; border: 1px solid #2a2c32; border-radius: 10px; padding: 8px 10px; }
.wr togglebutton, .wr radiobutton { color: #e6e6e8; }
.wr togglebutton:checked { background: #3a2a2b; border-color: #e5484d; color: #ff8a8e; }
window.laser-toolbar-window, window.laser-overlay-window { background-color: transparent; background-image: none; box-shadow: none; }
.laser-toolbar { background: #15161a; border: 1px solid #2a2c32; border-radius: 10px; }
.laser-toolbar button { padding: 5px 11px; color: #e6e6e8; }
.laser-toolbar button.laser-paused { background: #3a2a2b; border-color: #e5484d; color: #ff8a8e; }
.laser-grip { color: #8b8d94; padding: 0 3px; }
)CSS";

const char* kGrantInputScript = R"SH(
set -eu
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
cat > /etc/udev/rules.d/70-wiki-record-input.rules <<'EOF'
# Added by Wiki-Record: read access to pointer event devices (Wayland click sound / zoom)
SUBSYSTEM=="input", KERNEL=="event*", ENV{ID_INPUT_MOUSE}=="1", TAG+="uaccess"
SUBSYSTEM=="input", KERNEL=="event*", ENV{ID_INPUT_TOUCHPAD}=="1", TAG+="uaccess"
SUBSYSTEM=="input", KERNEL=="event*", ENV{ID_INPUT_POINTINGSTICK}=="1", TAG+="uaccess"
EOF
udevadm control --reload-rules
udevadm trigger --action=change --subsystem-match=input
)SH";

const char* kRemoveInputScript = R"SH(
set -eu
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
RULE=/etc/udev/rules.d/70-wiki-record-input.rules
USER_NAME="${1:-}"
rm -f "$RULE"
if command -v udevadm >/dev/null 2>&1; then
  udevadm control --reload-rules || true
  udevadm trigger --action=change --subsystem-match=input || true
fi
if command -v setfacl >/dev/null 2>&1 && [ -n "$USER_NAME" ] && [ "$USER_NAME" != "root" ]; then
  for dev in /dev/input/event*; do
    [ -e "$dev" ] || continue
    props="$(udevadm info --query=property --name="$dev" 2>/dev/null || true)"
    if printf '%s\n' "$props" | grep -qxE 'ID_INPUT_(MOUSE|TOUCHPAD|POINTINGSTICK)=1'; then
      setfacl -x "u:$USER_NAME" "$dev" >/dev/null 2>&1 || true
    fi
  done
fi
)SH";

std::string human_size(goffset n) {
  char buf[32];
  if (n >= (1 << 30)) std::snprintf(buf, sizeof buf, "%.1f GB", n / double(1 << 30));
  else if (n >= (1 << 20)) std::snprintf(buf, sizeof buf, "%.1f MB", n / double(1 << 20));
  else std::snprintf(buf, sizeof buf, "%.0f KB", n / 1024.0);
  return buf;
}

GtkWidget* css_label(const char* text, const char* cls, float xalign = 0.0f) {
  GtkWidget* l = gtk_label_new(text);
  gtk_style_context_add_class(gtk_widget_get_style_context(l), cls);
  gtk_label_set_xalign(GTK_LABEL(l), xalign);
  return l;
}

void add_class(GtkWidget* w, const char* cls) {
  gtk_style_context_add_class(gtk_widget_get_style_context(w), cls);
}

GtkWidget* labeled_row(const char* label, GtkWidget* control) {
  GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget* l = gtk_label_new(label);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_box_pack_start(GTK_BOX(row), l, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(row), control, FALSE, FALSE, 0);
  return row;
}

}  // namespace

#define ON_CLICK(w, body) \
  g_signal_connect(w, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer d) { auto* self = static_cast<MainWindow*>(d); (void)self; body; }), this)
#define ON_CHANGED(w, body) \
  g_signal_connect(w, "changed", G_CALLBACK(+[](GtkWidget* widget, gpointer d) { auto* self = static_cast<MainWindow*>(d); (void)self; (void)widget; body; }), this)

MainWindow::MainWindow(GtkApplication* app) : app_(app) {
  cfg_ = Config::load();
  click_backend_ok_ = !session_is_wayland() || EvdevClickWatcher::available();
  build_ui();
  recorder_.on_state = [this](RecState st) {
    if (st != RecState::Recording) {
      if (st == RecState::Paused && laser_mode_ && laser_recording_enabled_)
        laser_resume_after_rec_pause_ = true;
      if (laser_mode_ || laser_capture_.active()) set_laser_mode(false);
    } else if (laser_resume_after_rec_pause_) {
      laser_resume_after_rec_pause_ = false;
      if (laser_recording_enabled_) set_laser_mode(true);
    }
    if (st == RecState::Idle || st == RecState::Stopping) {
      laser_resume_after_rec_pause_ = false;
      laser_recording_enabled_ = false;
      laser_toolbar_.hide();
      laser_capture_.stop();
      laser_capture_.stop_live();
    }
    if (st == RecState::Idle) evdev_clicks_.stop();
    if (tray_) tray_->set_state(st);
    refresh_ui();
  };
  recorder_.on_error = [this](const std::string& e) {
    laser_resume_after_rec_pause_ = false;
    set_laser_mode(false);
    laser_toolbar_.hide();
    laser_capture_.stop();
    laser_capture_.stop_live();
    zoom_tracker_.stop();
    set_status("Recording failed: " + e, true);
    gtk_window_present(GTK_WINDOW(win_));
    if (quit_after_) g_application_quit(G_APPLICATION(app_));
  };
  zoom_tracker_.on_click = [this](const ClickEvent&) { recorder_.trigger_click_sound(); };
  evdev_clicks_.on_click = [this]() {
    recorder_.trigger_click_sound();
    zoom_tracker_.note_click();
  };
  evdev_clicks_.on_left_button = [this](bool down) { recorder_.laser_button(down); };
  laser_capture_.on_escape = [this]() { set_laser_mode(false); };
  laser_capture_.on_pointer = [this](bool down, bool have, double nx, double ny) {
    recorder_.set_laser_pointer(down, have, nx, ny);
  };
  laser_capture_.on_draw = [this](cairo_t* cr, int width, int height) {
    recorder_.draw_laser_live(cr, width, height);
  };
  auto toggle_laser = [this]() {
    if (recorder_.state() != RecState::Recording) {
      set_status("Laser mode is only available while recording");
      return;
    }
    set_laser_mode(!laser_mode_);
  };
  laser_toolbar_.on_toggle_laser = toggle_laser;
  laser_toolbar_.on_escape = [this]() {
    if (laser_mode_) set_laser_mode(false);
  };
  auto erase_laser = [this]() {
    recorder_.clear_laser();
    laser_capture_.refresh();
    set_status("Erased all laser trails");
  };
  laser_toolbar_.on_erase_all = erase_laser;
  laser_toolbar_.on_geometry_changed = [this](const Rect& r) {
    recorder_.set_laser_block_rect(laser_toolbar_.dragging() ? laser_area_ : r);
    laser_capture_.set_pointer_block_rect(r);
  };
  recorder_.on_finished = [this](const std::string& p) {
    ZoomLog log = zoom_tracker_.stop();
    gchar* b = g_path_get_basename(p.c_str());
    set_status(std::string("Saved ") + b);
    g_free(b);
    refresh_library();
    bool zooming = begin_zoom(p, log);
    refresh_ui();
    if (quit_after_ && !zooming) g_application_quit(G_APPLICATION(app_));
  };

  tray_ = std::make_unique<Tray>();
  tray_->on_action = [this](const char* a) { g_action_group_activate_action(G_ACTION_GROUP(app_), a, nullptr); };
  const char* s_acc[] = {"<Ctrl><Alt>s", nullptr}; const char* r_acc[] = {"<Ctrl><Alt>r", nullptr};
  const char* p_acc[] = {"<Ctrl><Alt>p", nullptr}; const char* q_acc[] = {"<Ctrl><Alt>q", nullptr};
  const char* l_acc[] = {"<Ctrl><Alt>l", nullptr};
  gtk_application_set_accels_for_action(app_, "app.screenshot-region", s_acc);
  gtk_application_set_accels_for_action(app_, "app.show", r_acc);
  gtk_application_set_accels_for_action(app_, "app.pause-toggle", p_acc);
  gtk_application_set_accels_for_action(app_, "app.stop", q_acc);
  gtk_application_set_accels_for_action(app_, "app.laser-toggle", l_acc);
  bool global = shortcuts_.install([this](const char* a) {
    g_action_group_activate_action(G_ACTION_GROUP(app_), a, nullptr);
  });
  if (!global) g_message("Global shortcuts unavailable (Wayland or key combo in use); in-window shortcuts only.");
  refresh_ui();
  tick_id_ = g_timeout_add(200, [](gpointer d) -> gboolean {
    return static_cast<MainWindow*>(d)->tick() ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
  }, this);
}

MainWindow::~MainWindow() {
  laser_capture_.stop();
  laser_capture_.stop_live();
  laser_toolbar_.hide();
}

void MainWindow::present() { gtk_window_present(GTK_WINDOW(win_)); }

void MainWindow::apply_css() {
  GtkCssProvider* p = gtk_css_provider_new();
  gtk_css_provider_load_from_data(p, kCss, -1, nullptr);
  gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(p),
                                            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref(p);
  g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, nullptr);
}

void MainWindow::build_ui() {
  apply_css();
  win_ = gtk_application_window_new(app_);
  gtk_window_set_title(GTK_WINDOW(win_), "Wiki-Record");
  gtk_window_set_default_size(GTK_WINDOW(win_), 420, 600);
  add_class(win_, "wr");

  stack_ = gtk_stack_new();
  gtk_stack_add_titled(GTK_STACK(stack_), build_record_page(), "record", "Record");
  camera_.area = [this]() {
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(area_region_)) && region_.valid()) return region_;
    return monitors_.empty() ? Rect{} : monitors_[selected_monitor()];
  };
  gtk_stack_add_titled(GTK_STACK(stack_), camera_.build_page(), "camera", "Camera");
  blur_editor_.on_changed = [this]() {
    refresh_ui();
    refresh_library();
    if (quit_after_ && recorder_.state() == RecState::Idle && !zoom_export_.busy() &&
        !blur_editor_.busy())
      g_application_quit(G_APPLICATION(app_));
  };
  gtk_stack_add_titled(GTK_STACK(stack_),
                       blur_editor_.build_page([this]() { return cfg_.output_dir; },
                                               [this]() { return cfg_.quality; }),
                       "blur", "Blur");
  gtk_stack_add_titled(GTK_STACK(stack_), border_.build_page(), "design", "Design");
  gtk_stack_add_titled(GTK_STACK(stack_), build_library_page(), "library", "Recent");
  gtk_stack_add_titled(GTK_STACK(stack_), build_settings_page(), "settings", "Settings");
  g_signal_connect(stack_, "notify::visible-child-name",
                   G_CALLBACK(+[](GObject*, GParamSpec*, gpointer d) {
                     static_cast<MainWindow*>(d)->refresh_library();
                   }), this);

  GtkWidget* header = gtk_header_bar_new();
  add_class(header, "wr");
  gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(header), TRUE);
  GtkWidget* sw = gtk_stack_switcher_new();
  gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(sw), GTK_STACK(stack_));
  gtk_header_bar_set_custom_title(GTK_HEADER_BAR(header), sw);
  gtk_window_set_titlebar(GTK_WINDOW(win_), header);

  gtk_container_add(GTK_CONTAINER(win_), stack_);
  g_signal_connect(win_, "delete-event", G_CALLBACK(+[](GtkWidget* w, GdkEvent*, gpointer d) -> gboolean {
    auto* self = static_cast<MainWindow*>(d);
    bool tray = self->tray_ && self->tray_->available();
    bool busy = self->recorder_.state() != RecState::Idle || self->zoom_export_.busy() ||
                self->blur_editor_.busy();
    if (tray && (busy || self->cfg_.minimize_to_tray)) { gtk_widget_hide(w); return TRUE; }
    if (busy) { gtk_window_iconify(GTK_WINDOW(w)); return TRUE; }
    self->quit_app();
    return TRUE;
  }), this);
  gtk_widget_show_all(win_);
  update_click_card_ui();
}

GtkWidget* MainWindow::build_record_page() {
  GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
  gtk_container_set_border_width(GTK_CONTAINER(page), 20);

  GtkWidget* srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  dot_ = css_label("●", "dot");
  status_ = css_label("Ready", "muted");
  gtk_box_pack_start(GTK_BOX(srow), dot_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(srow), status_, TRUE, TRUE, 0);
  gtk_label_set_ellipsize(GTK_LABEL(status_), PANGO_ELLIPSIZE_END);
  gtk_box_pack_start(GTK_BOX(page), srow, FALSE, FALSE, 0);

  timer_ = css_label("00:00:00", "timer", 0.5f);
  gtk_widget_set_margin_top(timer_, 8);
  gtk_widget_set_margin_bottom(timer_, 8);
  gtk_box_pack_start(GTK_BOX(page), timer_, FALSE, FALSE, 0);

  GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  add_class(card, "card");
  gtk_box_pack_start(GTK_BOX(card), css_label("CAPTURE", "section"), FALSE, FALSE, 0);
  display_combo_ = gtk_combo_box_text_new();
  gtk_box_pack_start(GTK_BOX(card), labeled_row("Display", display_combo_), FALSE, FALSE, 0);
  refresh_displays();

  GtkWidget* modes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  area_full_ = gtk_radio_button_new_with_label(nullptr, "Full screen");
  area_region_ = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(area_full_), "Region");
  gtk_box_pack_start(GTK_BOX(modes), area_full_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(modes), area_region_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(card), labeled_row("Area", modes), FALSE, FALSE, 0);
  region_btn_ = gtk_button_new_with_label("Select region…");
  region_label_ = css_label("No region selected", "muted");
  GtkWidget* rrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_box_pack_start(GTK_BOX(rrow), region_label_, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(rrow), region_btn_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(card), rrow, FALSE, FALSE, 0);
  ON_CLICK(region_btn_, self->choose_region(false));
  g_signal_connect(area_region_, "toggled", G_CALLBACK(+[](GtkToggleButton*, gpointer d) {
    static_cast<MainWindow*>(d)->refresh_ui();
  }), this);
  gtk_box_pack_start(GTK_BOX(page), card, FALSE, FALSE, 0);

  GtkWidget* bcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  add_class(bcard, "card");
  gtk_box_pack_start(GTK_BOX(bcard), css_label("PRIVACY BLUR (LIVE DURING RECORDING)", "section"),
                     FALSE, FALSE, 0);
  GtkWidget* brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget* bswitch_lbl = gtk_label_new("Blur selected areas while recording");
  gtk_label_set_xalign(GTK_LABEL(bswitch_lbl), 0.0f);
  live_blur_switch_ = gtk_switch_new();
  gtk_widget_set_valign(live_blur_switch_, GTK_ALIGN_CENTER);
  gtk_switch_set_active(GTK_SWITCH(live_blur_switch_), cfg_.live_blur);
  gtk_box_pack_start(GTK_BOX(brow), bswitch_lbl, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(brow), live_blur_switch_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(bcard), brow, FALSE, FALSE, 0);
  live_blur_note_ = css_label("", "muted");
  gtk_label_set_line_wrap(GTK_LABEL(live_blur_note_), TRUE);
  gtk_box_pack_start(GTK_BOX(bcard), live_blur_note_, FALSE, FALSE, 0);
  live_blur_list_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
  gtk_box_pack_start(GTK_BOX(bcard), live_blur_list_, FALSE, FALSE, 0);
  GtkWidget* bbtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  live_blur_add_btn_ = gtk_button_new_with_label("Add blur area…");
  gtk_widget_set_tooltip_text(
      live_blur_add_btn_,
      "Drag a rectangle on screen to choose an exact width × height area; "
      "it stays blurred for the whole recording");
  live_blur_clear_btn_ = gtk_button_new_with_label("Clear all");
  gtk_box_pack_start(GTK_BOX(bbtns), live_blur_add_btn_, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(bbtns), live_blur_clear_btn_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(bcard), bbtns, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(page), bcard, FALSE, FALSE, 0);

  g_signal_connect(live_blur_switch_, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    if (self->recorder_.state() != RecState::Idle) return;
    self->cfg_.live_blur = gtk_switch_get_active(GTK_SWITCH(o));
    self->cfg_.save();
    self->refresh_live_blur_ui();
    self->refresh_ui();
  }), this);
  ON_CLICK(live_blur_add_btn_, self->add_live_blur_area());
  ON_CLICK(live_blur_clear_btn_, {
    if (self->recorder_.state() != RecState::Idle) return;
    if (self->cfg_.live_blur_areas.empty()) return;
    self->cfg_.live_blur_areas.clear();
    self->cfg_.save();
    self->refresh_live_blur_ui();
    self->refresh_ui();
    self->set_status("Cleared all live blur areas");
  });
  refresh_live_blur_ui();

  GtkWidget* acard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  add_class(acard, "card");
  gtk_box_pack_start(GTK_BOX(acard), css_label("AUDIO", "section"), FALSE, FALSE, 0);
  auto audio_row = [&](const char* label, GtkWidget** sw, GtkWidget** mute) {
    *sw = gtk_switch_new();
    gtk_widget_set_valign(*sw, GTK_ALIGN_CENTER);
    *mute = gtk_toggle_button_new_with_label("Mute");
    GtkWidget* right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(right), *mute, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), *sw, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(acard), labeled_row(label, right), FALSE, FALSE, 0);
  };
  audio_row("Microphone", &mic_switch_, &mic_mute_);
  audio_row("System audio", &sys_switch_, &sys_mute_);
  gtk_switch_set_active(GTK_SWITCH(mic_switch_), cfg_.mic);
  gtk_switch_set_active(GTK_SWITCH(sys_switch_), cfg_.system_audio);
  g_signal_connect(mic_switch_, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    self->cfg_.mic = gtk_switch_get_active(GTK_SWITCH(o)); self->cfg_.save(); self->refresh_ui();
  }), this);
  g_signal_connect(sys_switch_, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    self->cfg_.system_audio = gtk_switch_get_active(GTK_SWITCH(o)); self->cfg_.save(); self->refresh_ui();
  }), this);
  g_signal_connect(mic_mute_, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer d) {
    static_cast<MainWindow*>(d)->recorder_.set_mic_muted(gtk_toggle_button_get_active(b));
  }), this);
  g_signal_connect(sys_mute_, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer d) {
    static_cast<MainWindow*>(d)->recorder_.set_system_muted(gtk_toggle_button_get_active(b));
  }), this);
  gtk_box_pack_start(GTK_BOX(page), acard, FALSE, FALSE, 0);

  GtkWidget* shots = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_set_homogeneous(GTK_BOX(shots), TRUE);
  shot_full_ = gtk_button_new_with_label("Screenshot");
  shot_region_ = gtk_button_new_with_label("Screenshot region…");
  ON_CLICK(shot_full_, self->screenshot(Rect{}));
  ON_CLICK(shot_region_, self->choose_region(true));
  gtk_box_pack_start(GTK_BOX(shots), shot_full_, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(shots), shot_region_, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(page), shots, FALSE, FALSE, 0);

  GtkWidget* ctl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_set_homogeneous(GTK_BOX(ctl), TRUE);
  start_btn_ = gtk_button_new_with_label("Start recording");
  add_class(start_btn_, "primary");
  pause_btn_ = gtk_button_new_with_label("Pause");
  stop_btn_ = gtk_button_new_with_label("Stop");
  add_class(stop_btn_, "danger");
  ON_CLICK(start_btn_, self->start_recording());
  ON_CLICK(pause_btn_, self->toggle_pause());
  ON_CLICK(stop_btn_, self->stop_recording());
  gtk_box_pack_start(GTK_BOX(ctl), start_btn_, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(ctl), pause_btn_, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(ctl), stop_btn_, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(page), ctl, FALSE, FALSE, 0);

  hint_ = css_label("", "muted");
  gtk_label_set_ellipsize(GTK_LABEL(hint_), PANGO_ELLIPSIZE_MIDDLE);
  gtk_box_pack_end(GTK_BOX(page), hint_, FALSE, FALSE, 0);
  GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(sc), page);
  return sc;
}

GtkWidget* MainWindow::build_library_page() {
  GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_container_set_border_width(GTK_CONTAINER(page), 16);
  GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  library_list_ = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(library_list_), GTK_SELECTION_NONE);
  gtk_container_add(GTK_CONTAINER(sc), library_list_);
  g_signal_connect(library_list_, "row-activated",
                   G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer) {
                     auto* path = static_cast<const char*>(g_object_get_data(G_OBJECT(row), "path"));
                     if (!path) return;
                     gchar* uri = g_filename_to_uri(path, nullptr, nullptr);
                     if (uri) { g_app_info_launch_default_for_uri(uri, nullptr, nullptr); g_free(uri); }
                   }), nullptr);
  gtk_box_pack_start(GTK_BOX(page), sc, TRUE, TRUE, 0);
  GtkWidget* open = gtk_button_new_with_label("Open folder");
  ON_CLICK(open, {
    g_mkdir_with_parents(self->cfg_.output_dir.c_str(), 0755);
    gchar* uri = g_filename_to_uri(self->cfg_.output_dir.c_str(), nullptr, nullptr);
    if (uri) { g_app_info_launch_default_for_uri(uri, nullptr, nullptr); g_free(uri); }
  });
  gtk_box_pack_start(GTK_BOX(page), open, FALSE, FALSE, 0);
  refresh_library();
  return page;
}

GtkWidget* MainWindow::build_settings_page() {
  GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
  gtk_container_set_border_width(GTK_CONTAINER(page), 20);

  GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  add_class(card, "card");
  gtk_box_pack_start(GTK_BOX(card), css_label("VIDEO", "section"), FALSE, FALSE, 0);

  GtkWidget* fps = gtk_combo_box_text_new();
  for (const char* f : {"15", "24", "30", "60"}) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(fps), f, f);
  gtk_combo_box_set_active_id(GTK_COMBO_BOX(fps), std::to_string(cfg_.fps).c_str());
  if (gtk_combo_box_get_active(GTK_COMBO_BOX(fps)) < 0) gtk_combo_box_set_active_id(GTK_COMBO_BOX(fps), "30");
  ON_CHANGED(fps, {
    const gchar* id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(widget));
    if (id) { self->cfg_.fps = atoi(id); self->cfg_.save(); }
  });
  gtk_box_pack_start(GTK_BOX(card), labeled_row("Frame rate (FPS)", fps), FALSE, FALSE, 0);

  GtkWidget* q = gtk_combo_box_text_new();
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(q), "0", "Low (small files)");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(q), "1", "Medium");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(q), "2", "High");
  gtk_combo_box_set_active(GTK_COMBO_BOX(q), cfg_.quality);
  ON_CHANGED(q, {
    int i = gtk_combo_box_get_active(GTK_COMBO_BOX(widget));
    if (i >= 0) { self->cfg_.quality = i; self->cfg_.save(); }
  });
  gtk_box_pack_start(GTK_BOX(card), labeled_row("Quality", q), FALSE, FALSE, 0);

  GtkWidget* fmt = gtk_combo_box_text_new();
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(fmt), "mp4", "MP4");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(fmt), "mkv", "MKV (crash-safe)");
  gtk_combo_box_set_active_id(GTK_COMBO_BOX(fmt), cfg_.format.c_str());
  ON_CHANGED(fmt, {
    const gchar* id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(widget));
    if (id) { self->cfg_.format = id; self->cfg_.save(); }
  });
  gtk_box_pack_start(GTK_BOX(card), labeled_row("Format", fmt), FALSE, FALSE, 0);

  GtkWidget* cur = gtk_switch_new();
  gtk_switch_set_active(GTK_SWITCH(cur), cfg_.show_cursor);
  g_signal_connect(cur, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    self->cfg_.show_cursor = gtk_switch_get_active(GTK_SWITCH(o));
    self->cfg_.save();
  }), this);
  gtk_box_pack_start(GTK_BOX(card), labeled_row("Show mouse cursor", cur), FALSE, FALSE, 0);

  GtkWidget* tray_sw = gtk_switch_new();
  gtk_switch_set_active(GTK_SWITCH(tray_sw), cfg_.minimize_to_tray);
  g_signal_connect(tray_sw, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    self->cfg_.minimize_to_tray = gtk_switch_get_active(GTK_SWITCH(o));
    self->cfg_.save();
  }), this);
  gtk_box_pack_start(GTK_BOX(card), labeled_row("Close to tray", tray_sw), FALSE, FALSE, 0);

  GtkWidget* folder = gtk_file_chooser_button_new("Choose output folder", GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER);
  g_mkdir_with_parents(cfg_.output_dir.c_str(), 0755);
  gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(folder), cfg_.output_dir.c_str());
  g_signal_connect(folder, "selection-changed", G_CALLBACK(+[](GtkFileChooser* c, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    gchar* f = gtk_file_chooser_get_filename(c);
    if (f) { self->cfg_.output_dir = f; self->cfg_.save(); g_free(f); self->refresh_ui(); }
  }), this);
  gtk_box_pack_start(GTK_BOX(card), labeled_row("Save to", folder), FALSE, FALSE, 0);

  gtk_box_pack_start(GTK_BOX(page), card, FALSE, FALSE, 0);

  GtkWidget* zcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  add_class(zcard, "card");
  gtk_box_pack_start(GTK_BOX(zcard), css_label("SMART ZOOM", "section"), FALSE, FALSE, 0);

  GtkWidget* zsw = gtk_switch_new();
  zoom_switch_ = zsw;
  gtk_switch_set_active(GTK_SWITCH(zsw), cfg_.auto_zoom);
  g_signal_connect(zsw, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    self->cfg_.auto_zoom = gtk_switch_get_active(GTK_SWITCH(o));
    self->cfg_.save();
    self->refresh_ui();
  }), this);
  gtk_box_pack_start(GTK_BOX(zcard), labeled_row("Zoom on click", zsw), FALSE, FALSE, 0);

  GtkWidget* zlevel = gtk_combo_box_text_new();
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(zlevel), "0", "Subtle (1.5×)");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(zlevel), "1", "Medium (2×)");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(zlevel), "2", "Strong (2.5×)");
  gtk_combo_box_set_active(GTK_COMBO_BOX(zlevel), cfg_.zoom_level);
  ON_CHANGED(zlevel, {
    int i = gtk_combo_box_get_active(GTK_COMBO_BOX(widget));
    if (i >= 0) { self->cfg_.zoom_level = i; self->cfg_.save(); }
  });
  gtk_box_pack_start(GTK_BOX(zcard), labeled_row("Zoom level", zlevel), FALSE, FALSE, 0);

  GtkWidget* keep = gtk_switch_new();
  gtk_switch_set_active(GTK_SWITCH(keep), cfg_.keep_original);
  g_signal_connect(keep, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    self->cfg_.keep_original = gtk_switch_get_active(GTK_SWITCH(o));
    self->cfg_.save();
  }), this);
  gtk_box_pack_start(GTK_BOX(zcard), labeled_row("Keep original recording", keep), FALSE, FALSE, 0);

  zoom_note_ = css_label("", "muted");
  gtk_label_set_line_wrap(GTK_LABEL(zoom_note_), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(zoom_note_), 42);
  gtk_box_pack_start(GTK_BOX(zcard), zoom_note_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(page), zcard, FALSE, FALSE, 0);
  update_zoom_card_ui();

  GtkWidget* lcard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  add_class(lcard, "card");
  gtk_box_pack_start(GTK_BOX(lcard), css_label("LASER POINTER", "section"), FALSE, FALSE, 0);

  laser_switch_ = gtk_switch_new();
  gtk_switch_set_active(GTK_SWITCH(laser_switch_), cfg_.laser_enabled);
  g_signal_connect(laser_switch_, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    self->cfg_.laser_enabled = gtk_switch_get_active(GTK_SWITCH(o));
    self->cfg_.save();
    self->update_laser_card_ui();
    self->refresh_ui();
  }), this);
  gtk_widget_set_tooltip_text(
      laser_switch_,
      "Draw a glowing laser trail on the recording without selecting or dragging content underneath");
  gtk_box_pack_start(GTK_BOX(lcard),
                     labeled_row("Laser pointer trail while recording", laser_switch_),
                     FALSE, FALSE, 0);

  laser_permanent_switch_ = gtk_switch_new();
  gtk_switch_set_active(GTK_SWITCH(laser_permanent_switch_), cfg_.laser_duration_sec == 0);
  g_signal_connect(laser_permanent_switch_, "notify::active",
                   G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    if (gtk_switch_get_active(GTK_SWITCH(o))) {
      self->cfg_.laser_duration_sec = 0;
    } else {
      int sec = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(self->laser_duration_spin_));
      self->cfg_.laser_duration_sec = std::clamp(sec, 1, 3600);
    }
    self->cfg_.save();
    self->update_laser_card_ui();
  }), this);
  gtk_widget_set_tooltip_text(
      laser_permanent_switch_,
      "Keep laser trails until the recording ends instead of removing them after a set duration");
  gtk_box_pack_start(GTK_BOX(lcard),
                     labeled_row("Keep trails until recording ends (permanent)",
                                 laser_permanent_switch_),
                     FALSE, FALSE, 0);

  laser_duration_spin_ = gtk_spin_button_new_with_range(1, 3600, 1);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(laser_duration_spin_),
                            cfg_.laser_duration_sec > 0 ? cfg_.laser_duration_sec : 3);
  g_signal_connect(laser_duration_spin_, "value-changed",
                   G_CALLBACK(+[](GtkSpinButton* s, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    if (self->cfg_.laser_duration_sec == 0) return;
    self->cfg_.laser_duration_sec =
        std::clamp(gtk_spin_button_get_value_as_int(s), 1, 3600);
    self->cfg_.save();
    self->update_laser_card_ui();
  }), this);
  gtk_widget_set_tooltip_text(
      laser_duration_spin_,
      "Seconds a laser trail stays visible after you release the left mouse button");
  gtk_box_pack_start(GTK_BOX(lcard), labeled_row("Trail duration (seconds)", laser_duration_spin_),
                     FALSE, FALSE, 0);

  laser_width_spin_ = gtk_spin_button_new_with_range(1, 40, 1);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(laser_width_spin_), cfg_.laser_width);
  g_signal_connect(laser_width_spin_, "value-changed",
                   G_CALLBACK(+[](GtkSpinButton* s, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    self->cfg_.laser_width = std::clamp(gtk_spin_button_get_value_as_int(s), 1, 40);
    self->cfg_.save();
    self->update_laser_card_ui();
  }), this);
  gtk_widget_set_tooltip_text(laser_width_spin_,
                              "Laser trail thickness in output video pixels");
  gtk_box_pack_start(GTK_BOX(lcard), labeled_row("Trail thickness (pixels)", laser_width_spin_),
                     FALSE, FALSE, 0);

  laser_note_ = css_label("", "muted");
  gtk_label_set_line_wrap(GTK_LABEL(laser_note_), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(laser_note_), 42);
  gtk_box_pack_start(GTK_BOX(lcard), laser_note_, FALSE, FALSE, 0);

  GtkWidget* safe_note = css_label(
      "Laser mode keeps clicks away from apps while it is on, so text and items "
      "in websites or other apps are never selected or dragged. Press Esc (or "
      "right-click) to hand the mouse back to apps. Press Ctrl+Alt+L (X11) or bind "
      "the command wiki-record --laser-toggle (Wayland) to re-enter Laser mode. "
      "While recording, the floating bar at the top of the screen also pauses or "
      "resumes laser drawing, erases all trails, and can be dragged anywhere via "
      "its grip.", "muted");
  gtk_label_set_line_wrap(GTK_LABEL(safe_note), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(safe_note), 42);
  gtk_box_pack_start(GTK_BOX(lcard), safe_note, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(page), lcard, FALSE, FALSE, 0);
  update_laser_card_ui();

  GtkWidget* cs_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  add_class(cs_card, "card");
  gtk_box_pack_start(GTK_BOX(cs_card), css_label("CLICK SOUND", "section"), FALSE, FALSE, 0);

  click_switch_ = gtk_switch_new();
  gtk_switch_set_active(GTK_SWITCH(click_switch_), cfg_.click_sound);
  g_signal_connect(click_switch_, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer d) {
    auto* self = static_cast<MainWindow*>(d);
    self->cfg_.click_sound = gtk_switch_get_active(GTK_SWITCH(o));
    self->cfg_.save();
    self->refresh_ui();
  }), this);
  gtk_box_pack_start(GTK_BOX(cs_card), labeled_row("Click sound in recording", click_switch_), FALSE, FALSE, 0);

  click_note_ = css_label("", "muted");
  gtk_label_set_line_wrap(GTK_LABEL(click_note_), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(click_note_), 42);
  gtk_box_pack_start(GTK_BOX(cs_card), click_note_, FALSE, FALSE, 0);

  click_grant_ = gtk_button_new_with_label("Grant input access…");
  // Visibility is managed explicitly: never let show_all() reveal it on X11.
  gtk_widget_set_no_show_all(click_grant_, TRUE);
  gtk_widget_set_tooltip_text(click_grant_,
      "Install a udev rule giving your user read access to mouse and touchpad devices "
      "for click sound and Smart Zoom");
  ON_CLICK(click_grant_, self->request_click_permission());
  gtk_box_pack_start(GTK_BOX(cs_card), click_grant_, FALSE, FALSE, 0);

  click_remove_ = gtk_button_new_with_label("Remove input access…");
  gtk_widget_set_no_show_all(click_remove_, TRUE);
  gtk_widget_set_tooltip_text(click_remove_,
      "Remove Wiki-Record's udev rule and revoke pointer input access for click sound and Smart Zoom");
  ON_CLICK(click_remove_, self->request_remove_click_permission());
  gtk_box_pack_start(GTK_BOX(cs_card), click_remove_, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(page), cs_card, FALSE, FALSE, 0);
  update_click_card_ui();

  GtkWidget* acard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  add_class(acard, "card");
  gtk_box_pack_start(GTK_BOX(acard), css_label("AUDIO DEVICES", "section"), FALSE, FALSE, 0);
  mic_combo_ = gtk_combo_box_text_new();
  sys_combo_ = gtk_combo_box_text_new();
  gtk_widget_set_size_request(mic_combo_, 210, -1);
  gtk_widget_set_size_request(sys_combo_, 210, -1);
  gtk_box_pack_start(GTK_BOX(acard), labeled_row("Microphone", mic_combo_), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(acard), labeled_row("System audio", sys_combo_), FALSE, FALSE, 0);
  ON_CHANGED(mic_combo_, {
    const gchar* id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(widget));
    if (id) { self->cfg_.mic_device = id; self->cfg_.save(); }
  });
  ON_CHANGED(sys_combo_, {
    const gchar* id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(widget));
    if (id) { self->cfg_.system_device = id; self->cfg_.save(); }
  });
  GtkWidget* rescan = gtk_button_new_with_label("Rescan devices");
  ON_CLICK(rescan, { self->refresh_audio_devices(); self->refresh_ui(); });
  gtk_box_pack_start(GTK_BOX(acard), rescan, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(page), acard, FALSE, FALSE, 0);
  refresh_audio_devices();

  GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(sc), page);
  return sc;
}

void MainWindow::refresh_audio_devices() {
  mic_devs_.clear(); sys_devs_.clear();
  audio_ok_ = list_audio_sources(mic_devs_, sys_devs_);
  auto fill = [&](GtkWidget* combo, const std::vector<AudioDevice>& devs, const char* dflt, const std::string& sel) {
    g_signal_handlers_block_matched(combo, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, this);
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), "", dflt);
    for (auto& d : devs) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), d.name.c_str(), d.description.c_str());
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), sel.c_str())) gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
    g_signal_handlers_unblock_matched(combo, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, this);
  };
  fill(mic_combo_, mic_devs_, "System default", cfg_.mic_device);
  fill(sys_combo_, sys_devs_, "Default output (monitor)", cfg_.system_device);
}

void MainWindow::update_click_card_ui() {
  if (!click_switch_ || !click_note_ || !click_grant_ || !click_remove_) return;
  const bool wayland = session_is_wayland();
  gtk_widget_set_sensitive(click_switch_, click_backend_ok_);
  gtk_widget_set_visible(click_grant_, wayland && !click_backend_ok_);
  gtk_widget_set_sensitive(click_grant_, TRUE);
  gtk_widget_set_visible(click_remove_, wayland && click_backend_ok_);
  gtk_widget_set_sensitive(click_remove_, TRUE);
  gtk_widget_set_tooltip_text(click_switch_, click_backend_ok_
      ? nullptr
      : "Click sound and Smart Zoom need read access to /dev/input mouse and touchpad devices");
  const char* text =
      !click_backend_ok_
          ? "Click sound and Smart Zoom on Wayland need read access to mouse "
            "and touchpad devices (/dev/input). Click below to grant it (asks for administrator "
            "authentication)."
          : wayland
              ? "Plays a soft mouse-click effect in the recording using mouse button events "
                "(Wayland). Pointer input access is enabled; you can remove it below."
              : "Plays a soft mouse-click effect in the recording whenever you click.";
  gtk_label_set_text(GTK_LABEL(click_note_), text);
  update_laser_card_ui();
}

void MainWindow::update_laser_card_ui() {
  if (!laser_note_ || !laser_duration_spin_) return;
  const bool permanent = cfg_.laser_duration_sec == 0;
  gtk_widget_set_sensitive(laser_duration_spin_, !permanent);
  if (!cfg_.laser_enabled) {
    gtk_label_set_text(GTK_LABEL(laser_note_),
                       "Off — no laser trail will be drawn while recording.");
    return;
  }
  gchar* text = nullptr;
  if (permanent) {
    text = g_strdup_printf(
        "On — Laser mode starts with recording. Drag to draw live on screen and in the "
        "video without touching the app underneath; trails stay until the recording ends. "
        "Use the top screen bar to pause laser drawing or erase all trails. Thickness: %d px.",
        cfg_.laser_width);
  } else {
    text = g_strdup_printf(
        "On — Laser mode starts with recording. Drag to draw live on screen and in the "
        "video without touching the app underneath; each trail disappears %d second(s) "
        "after release. Use the top screen bar to pause laser drawing or erase all trails. "
        "Thickness: %d px.",
        cfg_.laser_duration_sec, cfg_.laser_width);
  }
  gtk_label_set_text(GTK_LABEL(laser_note_), text);
  g_free(text);
}

void MainWindow::update_zoom_card_ui() {
  if (!zoom_switch_ || !zoom_note_) return;
  const bool wayland = session_is_wayland();
  const bool usable = !wayland || click_backend_ok_;
  gtk_widget_set_sensitive(zoom_switch_, usable);
  gtk_widget_set_tooltip_text(zoom_switch_, usable
      ? nullptr
      : "Smart Zoom on Wayland needs read access to mouse and touchpad devices (/dev/input)");
  const char* text =
      !usable
          ? "Zoom after recording follows mouse clicks and the cursor. On Wayland it needs read "
            "access to mouse and touchpad devices; grant it under Click sound below."
          : wayland
              ? "Zoom is applied after you stop recording. It follows your clicks and cursor "
                "(drawn as a standard arrow on Wayland)."
              : "Zoom is applied after you stop recording. It follows your clicks and cursor.";
  gtk_label_set_text(GTK_LABEL(zoom_note_), text);
}

void MainWindow::refresh_click_backend() {
  click_backend_ok_ = !session_is_wayland() || EvdevClickWatcher::available();
  update_click_card_ui();
  update_zoom_card_ui();
  refresh_ui();
}

void MainWindow::request_click_permission() {
  if (!session_is_wayland() || EvdevClickWatcher::available()) {
    refresh_click_backend();
    return;
  }
  GtkWidget* dlg = gtk_message_dialog_new(
      GTK_WINDOW(win_), GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
      GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "Allow pointer input access on Wayland?");
  gtk_message_dialog_format_secondary_text(
      GTK_MESSAGE_DIALOG(dlg),
      "Wiki-Record needs read access to mouse and touchpad event devices (/dev/input/event*) "
      "to detect clicks and drags on Wayland for click sound and Smart Zoom.\n\n"
      "This installs a udev rule that grants your logged-in desktop user read access to pointer "
      "devices only (not keyboards). Administrator authentication is required.");
  gtk_dialog_add_button(GTK_DIALOG(dlg), "Cancel", GTK_RESPONSE_CANCEL);
  gtk_dialog_add_button(GTK_DIALOG(dlg), "Continue", GTK_RESPONSE_ACCEPT);
  gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
  g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint response, gpointer data) {
    auto* self = static_cast<MainWindow*>(data);
    gtk_widget_destroy(GTK_WIDGET(d));
    if (response == GTK_RESPONSE_ACCEPT) self->run_click_permission_helper();
  }), this);
  gtk_widget_show_all(dlg);
}

void MainWindow::run_click_permission_helper() {
  gchar* pkexec = g_find_program_in_path("pkexec");
  if (!pkexec) {
    show_click_permission_error(
        "PolicyKit's pkexec was not found. Install policykit-1 or use the manual command below.");
    return;
  }
  const gchar* argv[] = {pkexec, "/bin/sh", "-c", kGrantInputScript, nullptr};
  GError* e = nullptr;
  GPid pid = 0;
  gboolean ok = g_spawn_async(
      nullptr, const_cast<gchar**>(argv), nullptr,
      GSpawnFlags(G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL |
                  G_SPAWN_STDERR_TO_DEV_NULL),
      nullptr, nullptr, &pid, &e);
  g_free(pkexec);
  if (!ok) {
    std::string msg = e ? e->message : "Failed to launch pkexec";
    g_clear_error(&e);
    show_click_permission_error(msg);
    return;
  }
  if (click_grant_) gtk_widget_set_sensitive(click_grant_, FALSE);
  set_status("Waiting for administrator permission…");
  g_child_watch_add(pid, +[](GPid p, gint status, gpointer data) {
    auto* self = static_cast<MainWindow*>(data);
    g_spawn_close_pid(p);
    GError* err = nullptr;
    if (!g_spawn_check_wait_status(status, &err)) {
      std::string msg = err ? err->message : "Permission request was cancelled or failed";
      g_clear_error(&err);
      self->show_click_permission_error(msg);
      return;
    }
    self->set_status("Permission granted, checking pointer devices…");
    self->click_check_tries_ = 0;
    self->poll_click_backend();
  }, this);
}

void MainWindow::request_remove_click_permission() {
  if (!session_is_wayland() || !EvdevClickWatcher::available()) {
    refresh_click_backend();
    return;
  }
  GtkWidget* dlg = gtk_message_dialog_new(
      GTK_WINDOW(win_), GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
      GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "Remove pointer input access on Wayland?");
  gtk_message_dialog_format_secondary_text(
      GTK_MESSAGE_DIALOG(dlg),
      "This removes the udev rule installed by Wiki-Record and revokes the read access it gave "
      "to mouse and touchpad event devices.\n\n"
      "Click sound and Smart Zoom will be disabled until input access is granted again. "
      "Administrator authentication is required.");
  gtk_dialog_add_button(GTK_DIALOG(dlg), "Cancel", GTK_RESPONSE_CANCEL);
  gtk_dialog_add_button(GTK_DIALOG(dlg), "Remove", GTK_RESPONSE_ACCEPT);
  gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);
  g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint response, gpointer data) {
    auto* self = static_cast<MainWindow*>(data);
    gtk_widget_destroy(GTK_WIDGET(d));
    if (response == GTK_RESPONSE_ACCEPT) self->run_remove_click_permission_helper();
  }), this);
  gtk_widget_show_all(dlg);
}

void MainWindow::run_remove_click_permission_helper() {
  gchar* pkexec = g_find_program_in_path("pkexec");
  if (!pkexec) {
    show_remove_click_permission_error(
        "PolicyKit's pkexec was not found. Install policykit-1 or remove the rule manually.");
    return;
  }
  const gchar* user = g_get_user_name();
  const gchar* argv[] = {pkexec, "/bin/sh", "-c", kRemoveInputScript, "wiki-record",
                         user ? user : "", nullptr};
  GError* e = nullptr;
  GPid pid = 0;
  gboolean ok = g_spawn_async(
      nullptr, const_cast<gchar**>(argv), nullptr,
      GSpawnFlags(G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL |
                  G_SPAWN_STDERR_TO_DEV_NULL),
      nullptr, nullptr, &pid, &e);
  g_free(pkexec);
  if (!ok) {
    std::string msg = e ? e->message : "Failed to launch pkexec";
    g_clear_error(&e);
    show_remove_click_permission_error(msg);
    return;
  }
  if (click_remove_) gtk_widget_set_sensitive(click_remove_, FALSE);
  set_status("Waiting for administrator permission…");
  g_child_watch_add(pid, +[](GPid p, gint status, gpointer data) {
    auto* self = static_cast<MainWindow*>(data);
    g_spawn_close_pid(p);
    GError* err = nullptr;
    if (!g_spawn_check_wait_status(status, &err)) {
      std::string msg = err ? err->message : "Permission request was cancelled or failed";
      g_clear_error(&err);
      self->show_remove_click_permission_error(msg);
      return;
    }
    self->set_status("Removing pointer input access…");
    self->click_check_tries_ = 0;
    self->poll_click_backend_removed();
  }, this);
}

void MainWindow::poll_click_backend() {
  if (!session_is_wayland() || EvdevClickWatcher::available()) {
    refresh_click_backend();
    if (click_backend_ok_) {
      set_status("Pointer input access enabled (click sound, Smart Zoom)");
      return;
    }
  }
  if (++click_check_tries_ <= 15) {
    g_timeout_add(300, +[](gpointer data) -> gboolean {
      static_cast<MainWindow*>(data)->poll_click_backend();
      return G_SOURCE_REMOVE;
    }, this);
    return;
  }
  refresh_click_backend();
  show_click_permission_error(
      "The udev rule was installed, but no readable mouse device appeared yet. "
      "Try replugging the mouse or log out and back in.");
}

void MainWindow::poll_click_backend_removed() {
  if (!session_is_wayland() || !EvdevClickWatcher::available()) {
    refresh_click_backend();
    if (!click_backend_ok_) {
      set_status("Pointer input access removed");
      return;
    }
  }
  if (++click_check_tries_ <= 15) {
    g_timeout_add(300, +[](gpointer data) -> gboolean {
      static_cast<MainWindow*>(data)->poll_click_backend_removed();
      return G_SOURCE_REMOVE;
    }, this);
    return;
  }
  refresh_click_backend();
  show_remove_click_permission_error(
      "The udev rule was removed, but pointer input is still readable. This usually means "
      "your user was added to the input group outside Wiki-Record, or the system grants "
      "read access to input devices. Remove that access or log out and back in.");
}

void MainWindow::show_click_permission_error(const std::string& detail) {
  if (click_grant_) gtk_widget_set_sensitive(click_grant_, TRUE);
  GtkWidget* dlg = gtk_message_dialog_new(
      GTK_WINDOW(win_), GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
      GTK_MESSAGE_ERROR, GTK_BUTTONS_OK, "Could not enable pointer input access");
  gtk_message_dialog_format_secondary_text(
      GTK_MESSAGE_DIALOG(dlg),
      "%s\n\nYou can also grant access manually:\n"
      "  sudo usermod -aG input \"$USER\"\n"
      "then log out and back in.", detail.c_str());
  g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) {
    gtk_widget_destroy(GTK_WIDGET(d));
  }), nullptr);
  gtk_widget_show_all(dlg);
}

void MainWindow::show_remove_click_permission_error(const std::string& detail) {
  if (click_remove_) gtk_widget_set_sensitive(click_remove_, TRUE);
  GtkWidget* dlg = gtk_message_dialog_new(
      GTK_WINDOW(win_), GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
      GTK_MESSAGE_ERROR, GTK_BUTTONS_OK, "Could not remove pointer input access");
  gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", detail.c_str());
  g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) {
    gtk_widget_destroy(GTK_WIDGET(d));
  }), nullptr);
  gtk_widget_show_all(dlg);
}

int MainWindow::selected_monitor() const {
  int i = gtk_combo_box_get_active(GTK_COMBO_BOX(display_combo_));
  return (i >= 0 && i < (int)monitors_.size()) ? i : 0;
}

Rect MainWindow::to_capture(const Rect& r, int sf) const {
  if (session_is_wayland()) return r;
  return Rect{r.x * sf, r.y * sf, r.w * sf, r.h * sf};
}

void MainWindow::update_region_label() {
  if (!region_.valid()) { gtk_label_set_text(GTK_LABEL(region_label_), "No region selected"); return; }
  gchar* t = g_strdup_printf("%d × %d at %d, %d", region_.w, region_.h, region_.x, region_.y);
  gtk_label_set_text(GTK_LABEL(region_label_), t);
  g_free(t);
}

void MainWindow::update_live_blur_controls() {
  if (!live_blur_switch_) return;
  const bool idle = recorder_.state() == RecState::Idle;
  const bool can = idle && !zoom_export_.busy() && !blur_editor_.busy();
  gtk_widget_set_sensitive(live_blur_switch_, can);
  gtk_widget_set_sensitive(live_blur_add_btn_, can);
  gtk_widget_set_sensitive(live_blur_clear_btn_, can && !cfg_.live_blur_areas.empty());
  for (GtkWidget* b : live_blur_remove_btns_)
    if (b) gtk_widget_set_sensitive(b, can);
  gtk_widget_set_tooltip_text(
      live_blur_add_btn_,
      can ? "Drag a rectangle on screen to choose an exact width × height area; "
            "it stays blurred for the whole recording"
          : "Finish the current recording/processing before editing live blur areas");
}

void MainWindow::refresh_live_blur_ui() {
  if (!live_blur_list_ || !live_blur_note_) return;
  GList* children = gtk_container_get_children(GTK_CONTAINER(live_blur_list_));
  for (GList* it = children; it; it = it->next) gtk_widget_destroy(GTK_WIDGET(it->data));
  g_list_free(children);
  live_blur_remove_btns_.clear();

  if (cfg_.live_blur_areas.empty()) {
    GtkWidget* l = css_label("No live blur areas yet. Click “Add blur area…” and drag a box.",
                             "muted");
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_box_pack_start(GTK_BOX(live_blur_list_), l, FALSE, FALSE, 2);
  } else {
    for (size_t i = 0; i < cfg_.live_blur_areas.size(); ++i) {
      const LiveBlurArea& a = cfg_.live_blur_areas[i];
      GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      gchar* txt = g_strdup_printf("#%zu   %d × %d px   at (%d, %d)", i + 1, a.w, a.h, a.x, a.y);
      GtkWidget* lbl = gtk_label_new(txt);
      g_free(txt);
      gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
      gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
      gtk_widget_set_hexpand(lbl, TRUE);
      gtk_widget_set_tooltip_text(
          lbl, "Exact pixel width × height and screen position. Blurred for the entire recording.");
      GtkWidget* rm = gtk_button_new_with_label("Remove");
      g_object_set_data(G_OBJECT(rm), "index", GINT_TO_POINTER(int(i)));
      g_signal_connect(rm, "clicked", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        if (self->recorder_.state() != RecState::Idle) return;
        const int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "index"));
        if (idx < 0 || idx >= int(self->cfg_.live_blur_areas.size())) return;
        self->cfg_.live_blur_areas.erase(self->cfg_.live_blur_areas.begin() + idx);
        self->cfg_.save();
        self->refresh_live_blur_ui();
        self->refresh_ui();
        self->set_status("Removed live blur area");
      }), this);
      live_blur_remove_btns_.push_back(rm);
      gtk_box_pack_start(GTK_BOX(row), lbl, TRUE, TRUE, 0);
      gtk_box_pack_end(GTK_BOX(row), rm, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(live_blur_list_), row, FALSE, FALSE, 0);
    }
  }
  gchar* note = nullptr;
  if (!cfg_.live_blur)
    note = g_strdup("Off — no blur will be applied while recording.");
  else if (cfg_.live_blur_areas.empty())
    note = g_strdup("On — add at least one area to blur, or switch off.");
  else
    note = g_strdup_printf(
        "On — %zu area(s) will be blurred for the entire recording at their exact selected "
        "width and height. Switch off to record with no blur.",
        cfg_.live_blur_areas.size());
  gtk_label_set_text(GTK_LABEL(live_blur_note_), note);
  g_free(note);
  gtk_widget_show_all(live_blur_list_);
  update_live_blur_controls();
}

void MainWindow::add_live_blur_area() {
  if (region_pending_) return;
  if (recorder_.state() != RecState::Idle || zoom_export_.busy() || blur_editor_.busy()) return;
  region_pending_ = true;
  const int mon = selected_monitor();
  gtk_widget_hide(win_);
  RegionSelector::run(mon, "Live blur area (blurred while recording)", "Add blur area", Rect{},
                      [this](bool ok, Rect r, const std::string& prefetched) {
    region_pending_ = false;
    if (!prefetched.empty()) g_remove(prefetched.c_str());
    gtk_widget_show(win_);
    if (!ok || !r.valid()) {
      refresh_live_blur_ui();
      return;
    }
    cfg_.live_blur_areas.push_back(LiveBlurArea{r.x, r.y, r.w, r.h});
    if (!cfg_.live_blur && live_blur_switch_) {
      gtk_switch_set_active(GTK_SWITCH(live_blur_switch_), TRUE);
    } else {
      cfg_.save();
      refresh_live_blur_ui();
    }
    refresh_ui();
    gchar* msg = g_strdup_printf("Live blur area added: %d × %d px at (%d, %d)", r.w, r.h,
                                 r.x, r.y);
    set_status(msg);
    g_free(msg);
  });
}

void MainWindow::choose_region(bool for_screenshot) {
  if (region_pending_) return;
  if (recorder_.state() != RecState::Idle && !for_screenshot) return;
  region_pending_ = true;
  int mon = selected_monitor();
  gtk_widget_hide(win_);
  Rect initial = (region_.valid() && region_monitor_ == mon) ? region_ : Rect{};
  RegionSelector::run(mon, for_screenshot ? "Screenshot area" : "Recording area",
                      for_screenshot ? "Capture" : "Use this region", initial,
                      [this, for_screenshot, mon](bool ok, Rect r, const std::string& prefetched) {
    region_pending_ = false;
    if (!for_screenshot) {
      if (!prefetched.empty()) g_remove(prefetched.c_str());
      if (ok) { region_ = r; region_monitor_ = mon; gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(area_region_), TRUE); }
      update_region_label();
      gtk_widget_show(win_);
      refresh_ui();
    } else if (ok) {
      region_monitor_ = mon;
      screenshot(r, prefetched);
    } else {
      if (!prefetched.empty()) g_remove(prefetched.c_str());
      gtk_widget_show(win_);
    }
  });
}

void MainWindow::screenshot(const Rect& logical_area, const std::string& prefetched_full) {
  int mon = selected_monitor();
  Rect area = logical_area, m = monitors_.empty() ? Rect{} : monitors_[mon];
  int sf = scales_.empty() ? 1 : scales_[mon];
  gtk_widget_hide(win_);
  struct Job { MainWindow* self; Rect m, a; int sf; std::string prefetched; };
  auto* job = new Job{this, m, area, sf, prefetched_full};
  // If the selector already captured the desktop for its fallback backdrop, use
  // that image immediately; delaying again would just add latency.
  g_timeout_add(prefetched_full.empty() ? 350 : 0, [](gpointer d) -> gboolean {
    auto* j = static_cast<Job*>(d);
    MainWindow* self = j->self;
    std::string path = self->next_output_path("png"), err;
    bool ok = take_screenshot(self->to_capture(j->m, j->sf), j->a.valid() ? self->to_capture(j->a, j->sf) : Rect{},
                              self->cfg_.show_cursor, path, err, j->prefetched);
    gtk_widget_show(self->win_);
    if (ok) {
      gchar* b = g_path_get_basename(path.c_str());
      self->set_status(std::string("Screenshot saved: ") + b);
      g_free(b);
      self->refresh_library();
    } else self->set_status("Screenshot failed: " + err, true);
    delete j;
    return G_SOURCE_REMOVE;
  }, job);
}

void MainWindow::refresh_displays() {
  monitors_.clear();
  scales_.clear();
  gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(display_combo_));
  GdkDisplay* d = gdk_display_get_default();
  int n = gdk_display_get_n_monitors(d);
  for (int i = 0; i < n; ++i) {
    GdkMonitor* m = gdk_display_get_monitor(d, i);
    GdkRectangle g;
    gdk_monitor_get_geometry(m, &g);
    int sf = gdk_monitor_get_scale_factor(m);
    monitors_.push_back({g.x, g.y, g.width, g.height});
    scales_.push_back(sf);
    const char* model = gdk_monitor_get_model(m);
    gchar* label = g_strdup_printf("Display %d%s%s — %d×%d", i + 1, model ? " · " : "", model ? model : "",
                                   g.width * sf, g.height * sf);
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(display_combo_), label);
    g_free(label);
  }
  gtk_combo_box_set_active(GTK_COMBO_BOX(display_combo_), 0);
  gtk_widget_set_sensitive(display_combo_, !session_is_wayland());
}

std::string MainWindow::next_output_path(const char* ext) const {
  GDateTime* now = g_date_time_new_now_local();
  gchar* ts = g_date_time_format(now, "%Y%m%d-%H%M%S");
  gchar* name = g_strdup_printf("wiki-record-%s.%s", ts, ext);
  gchar* full = g_build_filename(cfg_.output_dir.c_str(), name, nullptr);
  std::string s = full;
  g_free(full); g_free(name); g_free(ts);
  g_date_time_unref(now);
  return s;
}

void MainWindow::set_status(const std::string& text, bool error) {
  gtk_label_set_text(GTK_LABEL(status_), text.c_str());
  gtk_widget_set_tooltip_text(status_, error ? text.c_str() : nullptr);
  GtkStyleContext* c = gtk_widget_get_style_context(status_);
  if (error) { gtk_style_context_add_class(c, "error"); gtk_style_context_remove_class(c, "muted"); }
  else { gtk_style_context_remove_class(c, "error"); gtk_style_context_add_class(c, "muted"); }
}

void MainWindow::refresh_ui() {
  RecState s = recorder_.state();
  bool idle = s == RecState::Idle;
  bool zooming = zoom_export_.busy();
  gtk_widget_set_sensitive(start_btn_, idle && !zooming && !blur_editor_.busy());
  gtk_widget_set_sensitive(pause_btn_, s == RecState::Recording || s == RecState::Paused);
  gtk_widget_set_sensitive(stop_btn_, s == RecState::Recording || s == RecState::Paused);
  gtk_widget_set_sensitive(display_combo_, idle && !session_is_wayland());
  bool region_mode = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(area_region_));
  gtk_widget_set_sensitive(area_full_, idle);
  gtk_widget_set_sensitive(area_region_, idle);
  gtk_widget_set_sensitive(region_btn_, idle && region_mode);
  gtk_widget_set_sensitive(shot_full_, idle);
  gtk_widget_set_sensitive(shot_region_, idle);
  gtk_widget_set_sensitive(mic_switch_, idle && audio_ok_);
  gtk_widget_set_sensitive(sys_switch_, idle && audio_ok_);
  bool live = s == RecState::Recording || s == RecState::Paused;
  gtk_widget_set_sensitive(mic_mute_, live && cfg_.mic && audio_ok_);
  gtk_widget_set_sensitive(sys_mute_, live && cfg_.system_audio && audio_ok_);
  if (!audio_ok_) {
    gtk_widget_set_tooltip_text(mic_switch_, "No PulseAudio/PipeWire sound server found (is pactl installed?)");
    gtk_widget_set_tooltip_text(sys_switch_, "No PulseAudio/PipeWire sound server found (is pactl installed?)");
  }
  gtk_button_set_label(GTK_BUTTON(pause_btn_), s == RecState::Paused ? "Resume" : "Pause");
  GtkStyleContext* dc = gtk_widget_get_style_context(dot_);
  gtk_style_context_remove_class(dc, "rec");
  gtk_style_context_remove_class(dc, "paused");
  if (s == RecState::Recording) { gtk_style_context_add_class(dc, "rec"); set_status("Recording"); }
  else if (s == RecState::Paused) { gtk_style_context_add_class(dc, "paused"); set_status("Paused"); }
  else if (s == RecState::Stopping) set_status("Saving…");
  bool x11 = !session_is_wayland();
  bool zoom_on = cfg_.auto_zoom && (x11 || click_backend_ok_);
  bool click_on = cfg_.click_sound && click_backend_ok_;
  bool laser_on = cfg_.laser_enabled;
  std::string extras;
  if (zoom_on) extras += " · Smart zoom";
  if (click_on) extras += " · Click sound";
  if (laser_on) extras += laser_mode_ ? " · Laser mode ON" : " · Laser mode off";
  gchar* h = g_strdup_printf("%s · %d FPS · %s%s", cfg_.output_dir.c_str(), cfg_.fps,
                             cfg_.format == "mp4" ? "MP4" : "MKV", extras.c_str());
  gtk_label_set_text(GTK_LABEL(hint_), h);
  g_free(h);
  update_live_blur_controls();
}

bool MainWindow::tick() {
  int t = int(recorder_.elapsed());
  gchar* s = g_strdup_printf("%02d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
  gtk_label_set_text(GTK_LABEL(timer_), s);
  g_free(s);
  blur_editor_.tick();
  if (zoom_export_.busy() && recorder_.state() == RecState::Idle) {
    double p = zoom_export_.progress();
    if (p >= 0) {
      gchar* m = g_strdup_printf("Applying smart zoom… %d%%", int(p * 100));
      set_status(m);
      g_free(m);
    } else {
      set_status("Applying smart zoom…");
    }
  }
  return true;
}

bool MainWindow::begin_zoom(const std::string& path, const ZoomLog& log) {
  if (camera_.used_in_recording()) return false;
  if (!cfg_.auto_zoom || log.clicks.empty()) return false;

  // With a border, the screen is scaled down and centred in the frame,
  // so move the click and cursor positions to match.
  ZoomLog mapped = log;
  const double k = g_content_scale;
  const double offset = (1.0 - k) / 2.0;
  for (auto& c : mapped.clicks) {
    c.x = offset + c.x * k;
    c.y = offset + c.y * k;
  }
  for (auto& m : mapped.moves) {
    m.x = offset + m.x * k;
    m.y = offset + m.y * k;
  }

  size_t dot = path.find_last_of('.');
  std::string base = dot == std::string::npos ? path : path.substr(0, dot);
  std::string ext = dot == std::string::npos ? "" : path.substr(dot);
  std::string out = base + "-zoomed" + ext;
  bool mkv = ext == ".mkv";
  std::string err;
  bool started = zoom_export_.start(
      path, out, mkv, mapped, kZoomLevels[std::clamp(cfg_.zoom_level, 0, 2)], cfg_.quality,
      [this, path, out](bool ok, const std::string& e) {
        if (ok) {
          if (!cfg_.keep_original) g_remove(path.c_str());
          gchar* b = g_path_get_basename(out.c_str());
          set_status(std::string("Saved ") + b);
          g_free(b);
        } else {
          set_status("Smart zoom failed: " + e + " (original recording kept)", true);
        }
        refresh_library();
        refresh_ui();
        if (quit_after_) g_application_quit(G_APPLICATION(app_));
      },
      err);
  if (!started) {
    set_status("Smart zoom unavailable: " + err, true);
    return false;
  }
  set_status("Applying smart zoom…");
  return true;
}

void MainWindow::start_recording() {
  if (recorder_.state() != RecState::Idle || zoom_export_.busy() || blur_editor_.busy()) return;
  RecordOptions o;
  o.fps = cfg_.fps;
  o.quality = cfg_.quality;
  o.format = cfg_.format;
  o.show_cursor = cfg_.show_cursor;
  o.path = next_output_path(cfg_.format.c_str());
  int idx = selected_monitor();
  int sf = scales_.empty() ? 1 : scales_[idx];
  Rect logical_area = monitors_.empty() ? Rect{} : monitors_[idx];
  if (!monitors_.empty()) o.monitor = to_capture(monitors_[idx], sf);
  if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(area_region_))) {
    if (!region_.valid()) { set_status("Select a region first, or switch to Full screen", true); return; }
    int rsf = scales_.empty() ? 1 : scales_[std::min<int>(region_monitor_, scales_.size() - 1)];
    o.area = to_capture(region_, rsf);
    logical_area = region_;
  }
  o.live_blur_rules.clear();
  if (cfg_.live_blur && logical_area.valid()) {
    for (const LiveBlurArea& a : cfg_.live_blur_areas) {
      const int x0 = std::max(a.x, logical_area.x);
      const int y0 = std::max(a.y, logical_area.y);
      const int x1 = std::min(a.x + a.w, logical_area.x + logical_area.w);
      const int y1 = std::min(a.y + a.h, logical_area.y + logical_area.h);
      if (x1 <= x0 || y1 <= y0) continue;  // outside the recorded screen/region
      BlurRule r;
      r.x = double(x0 - logical_area.x) / double(logical_area.w);
      r.y = double(y0 - logical_area.y) / double(logical_area.h);
      r.w = double(x1 - x0) / double(logical_area.w);
      r.h = double(y1 - y0) / double(logical_area.h);
      r.start = 0.0;
      r.end = 1e9;
      o.live_blur_rules.push_back(r);
    }
  }
  o.live_blur = cfg_.live_blur && !o.live_blur_rules.empty();
  o.laser = cfg_.laser_enabled;
  o.laser_duration_sec = cfg_.laser_duration_sec;
  o.laser_width = cfg_.laser_width;
  o.laser_area = logical_area;
  o.mic = cfg_.mic && audio_ok_;
  o.mic_device = cfg_.mic_device;
  o.system_audio = cfg_.system_audio && audio_ok_;
  o.system_device = cfg_.system_device.empty() ? default_system_name() : cfg_.system_device;
  o.click_sound = cfg_.click_sound && click_backend_ok_;
  o.track_cursor = session_is_wayland() && cfg_.auto_zoom && click_backend_ok_ &&
                   !camera_.active();
  o.border_style = border_.active_style();
  g_content_scale = o.border_style >= 0 ? border_content_scale() : 1.0;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mic_mute_), FALSE);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sys_mute_), FALSE);
  laser_mode_ = false;
  laser_recording_enabled_ = false;
  laser_resume_after_rec_pause_ = false;
  laser_area_ = logical_area;
  laser_capture_.set_pointer_block_rect(Rect{});
  recorder_.set_laser_block_rect(Rect{});
  recorder_.set_laser_drawing(false);
  bool laser_live_ok = false;
  const bool wayland = session_is_wayland();
  if (o.laser && logical_area.valid()) {
    std::string live_err;
    if (wayland) {
      // Check support before the portal picker opens instead of mapping a
      // fullscreen overlay on top of the desktop's share-selection dialog.
      laser_live_ok = laser_capture_.live_supported(live_err);
    } else {
      laser_live_ok = laser_capture_.start_live(logical_area, live_err);
    }
    if (!laser_live_ok)
      g_message("Live laser overlay unavailable: %s", live_err.c_str());
    // Always burn the laser into the recorded frames too, on top of the live
    // on-screen overlay. Depending only on the capture source grabbing the
    // live overlay window loses the laser in the saved file whenever the
    // compositor/display server does not capture that overlay (or it fails
    // to start after the recorder, Wayland path below). The user must see
    // the laser on screen while recording AND have it in the recording;
    // the two draws use identical coordinates, so overlap at worst renders
    // the same glow slightly stronger.
    o.laser_burn_in = true;
  }
  std::string err;
  set_status("Starting…");
  if (!recorder_.start(o, err)) {
    laser_capture_.stop_live();
    laser_toolbar_.hide();
    set_status(err, true);
    refresh_ui();
    return;
  }
  if (o.laser && wayland && laser_live_ok) {
    std::string live_err;
    if (!laser_capture_.start_live(logical_area, live_err)) {
      g_message("Live laser overlay unavailable: %s", live_err.c_str());
      laser_live_ok = false;
    }
  }
  if (!wayland) {
    if (cfg_.auto_zoom || o.click_sound) {
      zoom_tracker_.start(logical_area, [this]() { return recorder_.elapsed(); },
                          [this]() { return recorder_.state() == RecState::Recording; });
    }
  } else {
    bool zoom_track = o.track_cursor && recorder_.cursor_metadata_active();
    if (o.track_cursor && !recorder_.cursor_metadata_active())
      g_message("Wayland Smart Zoom unavailable: portal does not support cursor metadata");
    if (zoom_track) {
      zoom_tracker_.start_wayland([this]() { return recorder_.elapsed(); },
                                  [this]() { return recorder_.state() == RecState::Recording; },
                                  [this](double& x, double& y) {
                                    return recorder_.cursor_normalized(x, y);
                                  });
    }
    if (o.click_sound || zoom_track) {
      if (!evdev_clicks_.start())
        g_message("Wayland pointer tracking unavailable: no readable mouse devices");
    }
  }
  if (o.laser) {
    // Transparent full-monitor overlay with a draggable control bar. Its input
    // region covers only the bar, so clicks everywhere else pass through.
    laser_toolbar_.show(logical_area, true);
    laser_recording_enabled_ = true;
    set_laser_mode(true);
  }
  camera_.begin_recording();
  gtk_window_iconify(GTK_WINDOW(win_));
}

bool MainWindow::set_laser_mode(bool on) {
  if (!on) {
    const bool was_active = laser_mode_ || laser_capture_.active();
    laser_toolbar_.set_laser_on(false);
    if (!was_active) return true;
    recorder_.set_laser_drawing(false);
    // Release pointer/keyboard capture on both X11 and Wayland so apps get
    // normal input back. The floating bar stays available to resume or erase.
    laser_capture_.stop();
    laser_mode_ = false;
    laser_capture_.refresh();
    if (tray_) tray_->set_laser_active(false);
    refresh_ui();
    set_status("Laser paused — mouse clicks apps normally; use the top bar to resume");
    return true;
  }
  if (recorder_.state() != RecState::Recording || !laser_recording_enabled_) return false;
  if (laser_mode_) return true;
  std::string err;
  if (!laser_capture_.start(laser_area_, err)) {
    laser_toolbar_.set_laser_on(false);
    g_message("Laser mode unavailable: %s", err.c_str());
    set_status("Laser mode unavailable: " + err, true);
    return false;
  }
  laser_mode_ = true;
  recorder_.set_laser_drawing(true);
  laser_toolbar_.set_laser_on(true);
  laser_capture_.refresh();
  if (tray_) tray_->set_laser_active(true);
  refresh_ui();
  set_status("Laser mode on — drag to draw, Esc exits");
  return true;
}

void MainWindow::toggle_laser_mode() {
  if (recorder_.state() != RecState::Recording) {
    set_status("Laser mode is only available while recording");
    return;
  }
  if (!laser_recording_enabled_) {
    set_status(cfg_.laser_enabled
                   ? "Laser mode is unavailable in this recording"
                   : "Turn on Laser pointer in Settings first");
    return;
  }
  set_laser_mode(!laser_mode_);
}

void MainWindow::quit_app() {
  bool recording = recorder_.state() != RecState::Idle;
  if (!recording && !zoom_export_.busy() && !blur_editor_.busy()) {
    g_application_quit(G_APPLICATION(app_));
    return;
  }
  quit_after_ = true;
  if (recording) recorder_.stop();
}

void MainWindow::toggle_pause() {
  if (recorder_.state() == RecState::Recording) recorder_.pause();
  else if (recorder_.state() == RecState::Paused) recorder_.resume();
}

void MainWindow::stop_recording() { recorder_.stop(); }

void MainWindow::refresh_library() {
  if (!library_list_) return;
  gtk_container_foreach(GTK_CONTAINER(library_list_), [](GtkWidget* w, gpointer) { gtk_widget_destroy(w); }, nullptr);
  struct Item { std::string path, name; gint64 mtime; goffset size; };
  std::vector<Item> items;
  GDir* dir = g_dir_open(cfg_.output_dir.c_str(), 0, nullptr);
  if (dir) {
    while (const gchar* n = g_dir_read_name(dir)) {
      if (!g_str_has_suffix(n, ".mp4") && !g_str_has_suffix(n, ".mkv") && !g_str_has_suffix(n, ".png")) continue;
      gchar* full = g_build_filename(cfg_.output_dir.c_str(), n, nullptr);
      GStatBuf st;
      if (g_stat(full, &st) == 0) items.push_back({full, n, (gint64)st.st_mtime, (goffset)st.st_size});
      g_free(full);
    }
    g_dir_close(dir);
  }
  std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.mtime > b.mtime; });
  if (items.size() > 40) items.resize(40);
  if (items.empty()) {
    GtkWidget* row = gtk_list_box_row_new();
    gtk_container_add(GTK_CONTAINER(row), css_label("Nothing recorded yet.", "muted"));
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    gtk_container_add(GTK_CONTAINER(library_list_), row);
  }
  for (auto& it : items) {
    GtkWidget* row = gtk_list_box_row_new();
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(texts, TRUE);
    GDateTime* dt = g_date_time_new_from_unix_local(it.mtime);
    gchar* when = g_date_time_format(dt, "%d %b %Y, %H:%M");
    gchar* meta = g_strdup_printf("%s · %s", when, human_size(it.size).c_str());
    gtk_box_pack_start(GTK_BOX(texts), css_label(it.name.c_str(), ""), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(texts), css_label(meta, "muted"), FALSE, FALSE, 0);
    g_free(meta); g_free(when); g_date_time_unref(dt);
    gtk_box_pack_start(GTK_BOX(box), texts, TRUE, TRUE, 0);

    const bool is_video = g_str_has_suffix(it.name.c_str(), ".mp4") ||
                          g_str_has_suffix(it.name.c_str(), ".mkv");
    if (is_video) {
      GtkWidget* blur_btn = gtk_button_new_with_label("Blur");
      add_class(blur_btn, "small");
      gtk_widget_set_valign(blur_btn, GTK_ALIGN_CENTER);
      gtk_widget_set_tooltip_text(
          blur_btn, "Open in the Blur tab to hide private parts and save a blurred copy");
      gtk_widget_set_sensitive(blur_btn, !blur_editor_.busy());
      g_object_set_data_full(G_OBJECT(blur_btn), "path", g_strdup(it.path.c_str()), g_free);
      g_signal_connect(blur_btn, "clicked", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        const char* p = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "path"));
        if (!p || self->blur_editor_.busy()) return;
        gtk_stack_set_visible_child_name(GTK_STACK(self->stack_), "blur");
        self->blur_editor_.open_video(p);
      }), this);
      gtk_box_pack_end(GTK_BOX(box), blur_btn, FALSE, FALSE, 0);
    }

    gtk_container_add(GTK_CONTAINER(row), box);
    g_object_set_data_full(G_OBJECT(row), "path", g_strdup(it.path.c_str()), g_free);
    gtk_container_add(GTK_CONTAINER(library_list_), row);
  }
  gtk_widget_show_all(library_list_);
}

}  // namespace wr