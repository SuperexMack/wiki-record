#include "audio.h"
#include <glib.h>
#include <cstddef>
#include <sstream>
#include <string>
#include <vector>

namespace wr {

namespace {

bool run(const char* cmd, std::string& out) {
  gchar* so = nullptr;
  gint status = 0;
  GError* e = nullptr;
  // Short timeout guard: pactl returns immediately when no server is up.
  if (!g_spawn_command_line_sync(cmd, &so, nullptr, &status, &e)) {
    g_clear_error(&e);
    return false;
  }
  out = so ? so : "";
  g_free(so);
  return g_spawn_check_wait_status(status, nullptr);
}

std::string trim(std::string s) {
  size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

}  // namespace

bool list_audio_sources(std::vector<AudioDevice>& mics, std::vector<AudioDevice>& monitors) {
  std::string out;
  if (!run("pactl list sources", out)) return false;
  std::istringstream in(out);
  std::string line;
  AudioDevice cur;
  bool have = false;
  auto flush = [&]() {
    if (!have || cur.name.empty()) return;
    if (cur.description.empty()) cur.description = cur.name;
    (cur.monitor ? monitors : mics).push_back(cur);
  };
  while (std::getline(in, line)) {
    std::string t = trim(line);
    if (t.rfind("Source #", 0) == 0) { flush(); cur = AudioDevice(); have = true; }
    else if (t.rfind("Name: ", 0) == 0) {
      cur.name = trim(t.substr(6));
      cur.monitor = cur.name.size() > 8 && cur.name.compare(cur.name.size() - 8, 8, ".monitor") == 0;
    } else if (t.rfind("Description: ", 0) == 0) cur.description = trim(t.substr(13));
  }
  flush();
  return true;
}

std::string default_mic_name() {
  std::string out;
  return run("pactl get-default-source", out) ? trim(out) : "";
}

std::string default_system_name() {
  std::string out;
  if (!run("pactl get-default-sink", out)) return "";
  std::string sink = trim(out);
  return sink.empty() ? "" : sink + ".monitor";
}

}  // namespace wr
