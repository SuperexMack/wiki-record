#pragma once
#include <cstdint>
#include <vector>

namespace wr {

// Plays the embedded pop sound (decoded from data/ogpopsound.mp3) and mixes it
// into a continuous 48 kHz stereo S16LE stream. The stream is generated in
// real time by the recorder, so click events land at exact sample offsets.
class ClickSynth {
 public:
  static constexpr int kRate = 48000;
  static constexpr int kChannels = 2;

  ClickSynth();

  // Schedule a click at the given absolute sample position in the stream.
  void trigger(int64_t at_sample);

  // Remove all scheduled clicks.
  void reset();

  // Fill `frames` stereo frames starting at `start_sample` with silence plus
  // any click tails that overlap this chunk. `out` must hold frames*2 samples.
  void mix(int64_t start_sample, int frames, int16_t* out);

  bool has_pending() const { return !pending_.empty(); }

 private:
  std::vector<int16_t> wave_;     // interleaved stereo click waveform
  std::vector<int64_t> pending_;  // sample positions of scheduled clicks
};

}  // namespace wr
