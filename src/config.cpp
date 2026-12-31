#include "config.h"
#include <glib.h>
#include <glib/gstdio.h>
#include <algorithm>
#include <cstdio>
#include <string>

namespace wr {

std::string Config::config_path() {
  gchar* p = g_build_filename(g_get_user_config_dir(), "wiki-record", "config.ini", nullptr);
  std::string s = p;
  g_free(p);
  return s;
}

static std::string default_output_dir() {
  const gchar* videos = g_get_user_special_dir(G_USER_DIRECTORY_VIDEOS);
  gchar* p = g_build_filename(videos ? videos : g_get_home_dir(), "Wiki-Record", nullptr);
  std::string s = p;
  g_free(p);
  return s;
}

Config Config::load() {
  Config c;
  c.output_dir = default_output_dir();
  GKeyFile* kf = g_key_file_new();
  if (g_key_file_load_from_file(kf, config_path().c_str(), G_KEY_FILE_NONE, nullptr)) {
    GError* e = nullptr;
    auto geti = [&](const char* k, int def) {
      int v = g_key_file_get_integer(kf, "main", k, &e);
      if (e) { g_clear_error(&e); return def; }
      return v;
    };
    auto getb = [&](const char* k, bool def) {
      gboolean v = g_key_file_get_boolean(kf, "main", k, &e);
      if (e) { g_clear_error(&e); return def; }
      return v != FALSE;
    };
    auto gets = [&](const char* k, const std::string& def) {
      gchar* v = g_key_file_get_string(kf, "main", k, nullptr);
      if (!v) return def;
      std::string s = v;
      g_free(v);
      return s;
    };
    c.fps = geti("fps", c.fps);
    c.quality = geti("quality", c.quality);
    c.format = gets("format", c.format);
    c.output_dir = gets("output_dir", c.output_dir);
    c.show_cursor = getb("show_cursor", c.show_cursor);
    c.mic = getb("mic", c.mic);
    c.system_audio = getb("system_audio", c.system_audio);
    c.mic_device = gets("mic_device", c.mic_device);
    c.system_device = gets("system_device", c.system_device);
    c.minimize_to_tray = getb("minimize_to_tray", c.minimize_to_tray);
    c.auto_zoom = getb("auto_zoom", c.auto_zoom);
    c.zoom_level = geti("zoom_level", c.zoom_level);
    c.keep_original = getb("keep_original", c.keep_original);
    c.click_sound = getb("click_sound", c.click_sound);
    c.live_blur = getb("live_blur", c.live_blur);
    const std::string regions = gets("live_blur_areas", "");
    if (!regions.empty()) {
      gchar** parts = g_strsplit(regions.c_str(), ";", -1);
      for (gchar** p = parts; p && *p; ++p) {
        int x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(*p, "%d,%d,%d,%d", &x, &y, &w, &h) == 4 && w > 0 && h > 0 &&
            w <= 100000 && h <= 100000) {
          c.live_blur_areas.push_back(LiveBlurArea{x, y, w, h});
        }
      }
      g_strfreev(parts);
    }
    c.laser_enabled = getb("laser_enabled", c.laser_enabled);
    c.laser_duration_sec = geti("laser_duration_sec", c.laser_duration_sec);
    c.laser_width = geti("laser_width", c.laser_width);
  }
  g_key_file_free(kf);
  if (c.fps < 5 || c.fps > 120) c.fps = 30;
  if (c.quality < 0 || c.quality > 2) c.quality = 1;
  if (c.zoom_level < 0 || c.zoom_level > 2) c.zoom_level = 1;
  if (c.format != "mp4" && c.format != "mkv") c.format = "mp4";
  c.laser_duration_sec = std::clamp(c.laser_duration_sec, 0, 3600);
  c.laser_width = std::clamp(c.laser_width, 1, 40);
  if (c.output_dir.empty()) c.output_dir = default_output_dir();
  return c;
}

void Config::save() const {
  GKeyFile* kf = g_key_file_new();
  g_key_file_set_integer(kf, "main", "fps", fps);
  g_key_file_set_integer(kf, "main", "quality", quality);
  g_key_file_set_string(kf, "main", "format", format.c_str());
  g_key_file_set_string(kf, "main", "output_dir", output_dir.c_str());
  g_key_file_set_boolean(kf, "main", "show_cursor", show_cursor);
  g_key_file_set_boolean(kf, "main", "mic", mic);
  g_key_file_set_boolean(kf, "main", "system_audio", system_audio);
  g_key_file_set_string(kf, "main", "mic_device", mic_device.c_str());
  g_key_file_set_string(kf, "main", "system_device", system_device.c_str());
  g_key_file_set_boolean(kf, "main", "minimize_to_tray", minimize_to_tray);
  g_key_file_set_boolean(kf, "main", "auto_zoom", auto_zoom);
  g_key_file_set_integer(kf, "main", "zoom_level", zoom_level);
  g_key_file_set_boolean(kf, "main", "keep_original", keep_original);
  g_key_file_set_boolean(kf, "main", "click_sound", click_sound);
  g_key_file_set_boolean(kf, "main", "live_blur", live_blur);
  std::string regions;
  for (const LiveBlurArea& a : live_blur_areas) {
    if (!regions.empty()) regions += ";";
    gchar* one = g_strdup_printf("%d,%d,%d,%d", a.x, a.y, a.w, a.h);
    regions += one;
    g_free(one);
  }
  g_key_file_set_string(kf, "main", "live_blur_areas", regions.c_str());
  g_key_file_set_boolean(kf, "main", "laser_enabled", laser_enabled);
  g_key_file_set_integer(kf, "main", "laser_duration_sec", laser_duration_sec);
  g_key_file_set_integer(kf, "main", "laser_width", laser_width);
  gchar* dir = g_path_get_dirname(config_path().c_str());
  g_mkdir_with_parents(dir, 0700);
  g_free(dir);
  g_key_file_save_to_file(kf, config_path().c_str(), nullptr);
  g_key_file_free(kf);
}

}  // namespace wr