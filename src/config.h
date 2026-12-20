#pragma once
#include <string>

namespace wr {

struct Config {
  int fps = 30;                 // 15, 24, 30, 60
  int quality = 1;              // 0 low, 1 medium, 2 high
  std::string format = "mp4";   // mp4 | mkv
  std::string output_dir;
  bool show_cursor = true;
  bool mic = false;
  bool system_audio = false;
  std::string mic_device;       // empty = default
  std::string system_device;    // empty = default sink monitor
  bool minimize_to_tray = true;

  static Config load();
  void save() const;
  static std::string config_path();
};

}  // namespace wr
