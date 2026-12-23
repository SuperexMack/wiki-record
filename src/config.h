#pragma once
#include <string>

namespace wr {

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

  static Config load();
  void save() const;
  static std::string config_path();
};

}  // namespace wr