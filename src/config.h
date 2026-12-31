#pragma once
#include <string>
#include <vector>

namespace wr {

struct LiveBlurArea {
  int x = 0, y = 0, w = 0, h = 0;
  bool valid() const { return w > 0 && h > 0; }
};

struct Config {
  int fps = 30;
  int quality = 1;
  std::string format = "mp4";
  std::string output_dir;
  bool show_cursor = true;
  bool mic = false;
  bool system_audio = false;
  std::string mic_device;
  std::string system_device;
  bool minimize_to_tray = true;
  bool auto_zoom = true;
  int zoom_level = 1;
  bool keep_original = true;
  bool click_sound = true;
  bool live_blur = false;
  std::vector<LiveBlurArea> live_blur_areas;
  bool laser_enabled = false;
  int laser_duration_sec = 3;  // 0 = permanent until the recording ends
  int laser_width = 8;         // trail thickness in output pixels

  static Config load();
  void save() const;
  static std::string config_path();
};

}  // namespace wr