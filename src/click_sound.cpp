#include "click_sound.h"
#include "click_sound_data.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace wr {

ClickSynth::ClickSynth() {
  // Use the pop sound from data/ogpopsound.mp3, decoded to 48 kHz mono PCM
  // and embedded so every click uses this exact sound with no runtime file
  // lookup. The previous popsound.mp4 sound is no longer used.
  //
  // Keep a single, gentle level for every click so it sits softly under
  // microphone/system audio instead of jumping out (and never clips when two
  // clicks overlap). The waveform itself stays identical on every click.
  static_assert(kPopPcmRate == kRate, "pop sound must be resampled to 48 kHz");
  constexpr double kTargetPeak = 0.40;  // ~ -8 dBFS, subtle and uniform
  int peak = 0;
  for (int i = 0; i < kPopPcmFrames; ++i) peak = std::max(peak, std::abs(int(kPopPcm[i])));
  const double scale = peak > 0 ? kTargetPeak * 32767.0 / peak : 0.0;
  wave_.resize(size_t(kPopPcmFrames) * kChannels);
  for (int i = 0; i < kPopPcmFrames; ++i) {
    const int16_t v = int16_t(std::lround(std::clamp(double(kPopPcm[i]) * scale,
                                                     -32767.0, 32767.0)));
    wave_[size_t(i) * 2] = v;
    wave_[size_t(i) * 2 + 1] = v;
  }
}

void ClickSynth::trigger(int64_t at_sample) {
  if (at_sample < 0) at_sample = 0;
  pending_.push_back(at_sample);
  std::sort(pending_.begin(), pending_.end());
}

void ClickSynth::reset() {
  pending_.clear();
}

void ClickSynth::mix(int64_t start_sample, int frames, int16_t* out) {
  std::memset(out, 0, size_t(frames) * kChannels * sizeof(int16_t));
  if (pending_.empty() || wave_.empty()) return;

  const int64_t click_frames = int64_t(wave_.size() / kChannels);
  const int64_t end_sample = start_sample + frames;
  std::vector<int32_t> acc(size_t(frames) * kChannels, 0);
  bool mixed = false;

  auto it = pending_.begin();
  while (it != pending_.end()) {
    const int64_t cs = *it;
    const int64_t ce = cs + click_frames;
    if (ce <= start_sample) {
      it = pending_.erase(it);
      continue;
    }
    if (cs >= end_sample) {
      ++it;
      continue;
    }
    const int64_t from = std::max(cs, start_sample);
    const int64_t to = std::min(ce, end_sample);
    for (int64_t pos = from; pos < to; ++pos) {
      const int64_t src_frame = pos - cs;
      const int64_t dst_frame = pos - start_sample;
      acc[size_t(dst_frame) * 2] += wave_[size_t(src_frame) * 2];
      acc[size_t(dst_frame) * 2 + 1] += wave_[size_t(src_frame) * 2 + 1];
    }
    mixed = true;
    // A click that ends in this chunk is fully consumed; keep ones still running.
    if (ce <= end_sample) it = pending_.erase(it);
    else ++it;
  }

  if (!mixed) return;
  for (size_t i = 0; i < acc.size(); ++i) {
    out[i] = int16_t(std::clamp(acc[i], -32768, 32767));
  }
}

}  // namespace wr
