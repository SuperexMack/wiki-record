#pragma once
#include <string>
#include <vector>

namespace wr {

struct AudioDevice {
  std::string name;         // PulseAudio/PipeWire source name ("" = default)
  std::string description;  // human readable
  bool monitor = false;     // true => loopback of an output (system audio)
};

// Enumerates sources through `pactl` (works with PulseAudio and pipewire-pulse).
// Returns false if no sound server answers.
bool list_audio_sources(std::vector<AudioDevice>& mics, std::vector<AudioDevice>& monitors);

// Default source / default sink monitor names, empty if unknown.
std::string default_mic_name();
std::string default_system_name();

}  // namespace wr
