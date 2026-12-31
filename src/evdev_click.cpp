#include "evdev_click.h"
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <string>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace wr {

namespace {

bool test_bit(const unsigned char* bits, int bit) {
  return bit >= 0 && (bits[bit / 8] & (1u << (bit % 8))) != 0;
}

bool is_pointer_fd(int fd) {
  unsigned char ev_bits[(EV_MAX + 7) / 8] = {};
  if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) < 0) return false;
  if (!test_bit(ev_bits, EV_KEY)) return false;
  if (!test_bit(ev_bits, EV_REL) && !test_bit(ev_bits, EV_ABS)) return false;

  unsigned char key_bits[(KEY_MAX + 7) / 8] = {};
  if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0) return false;
  return test_bit(key_bits, BTN_LEFT) || test_bit(key_bits, BTN_RIGHT) ||
         test_bit(key_bits, BTN_MIDDLE);
}

bool is_click_button(int code) {
  return code == BTN_LEFT || code == BTN_RIGHT || code == BTN_MIDDLE;
}

}  // namespace

EvdevClickWatcher::~EvdevClickWatcher() {
  stop();
}

int EvdevClickWatcher::open_pointer_device(const std::string& path) {
  int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return -1;
  if (!is_pointer_fd(fd)) {
    close(fd);
    return -1;
  }
  return fd;
}

bool EvdevClickWatcher::available() {
  GDir* dir = g_dir_open("/dev/input", 0, nullptr);
  if (!dir) return false;
  bool ok = false;
  while (const gchar* name = g_dir_read_name(dir)) {
    if (!g_str_has_prefix(name, "event")) continue;
    gchar* path = g_build_filename("/dev/input", name, nullptr);
    int fd = open_pointer_device(path);
    g_free(path);
    if (fd >= 0) {
      close(fd);
      ok = true;
      break;
    }
  }
  g_dir_close(dir);
  return ok;
}

bool EvdevClickWatcher::start() {
  stop();
  rescan();
  if (devices_.empty()) return false;
  rescan_timer_ = g_timeout_add_seconds(2, rescan_cb, this);
  return true;
}

void EvdevClickWatcher::stop() {
  if (rescan_timer_) {
    g_source_remove(rescan_timer_);
    rescan_timer_ = 0;
  }
  for (Device* d : devices_) {
    if (d->watch) g_source_remove(d->watch);
    if (d->fd >= 0) close(d->fd);
    delete d;
  }
  devices_.clear();
  last_button_us_ = 0;
  last_button_code_ = 0;
  last_button_pressed_ = false;
  last_click_us_ = 0;
  last_click_code_ = 0;
}

bool EvdevClickWatcher::has_device() const {
  for (const Device* d : devices_) if (!d->dead) return true;
  return false;
}

void EvdevClickWatcher::rescan() {
  for (auto it = devices_.begin(); it != devices_.end();) {
    Device* d = *it;
    if (!d->dead) { ++it; continue; }
    delete_device(d);
    it = devices_.erase(it);
  }
  GDir* dir = g_dir_open("/dev/input", 0, nullptr);
  if (!dir) return;
  while (const gchar* name = g_dir_read_name(dir)) {
    if (!g_str_has_prefix(name, "event")) continue;
    gchar* path = g_build_filename("/dev/input", name, nullptr);
    add_device(path);
    g_free(path);
  }
  g_dir_close(dir);
}

void EvdevClickWatcher::add_device(const std::string& path) {
  for (const Device* d : devices_)
    if (!d->dead && d->path == path) return;
  int fd = open_pointer_device(path);
  if (fd < 0) return;
  auto* d = new Device();
  d->self = this;
  d->path = path;
  d->fd = fd;
  GIOChannel* ch = g_io_channel_unix_new(fd);
  g_io_channel_set_encoding(ch, nullptr, nullptr);
  g_io_channel_set_buffered(ch, FALSE);
  d->watch = g_io_add_watch(ch, GIOCondition(G_IO_IN | G_IO_HUP | G_IO_ERR | G_IO_NVAL),
                            io_cb, d);
  g_io_channel_unref(ch);
  devices_.push_back(d);
}

void EvdevClickWatcher::mark_dead(Device* d) {
  if (d->fd >= 0) {
    close(d->fd);
    d->fd = -1;
  }
  d->dead = true;
}

void EvdevClickWatcher::delete_device(Device* d) {
  if (d->watch) {
    g_source_remove(d->watch);
    d->watch = 0;
  }
  if (d->fd >= 0) {
    close(d->fd);
    d->fd = -1;
  }
  delete d;
}

gboolean EvdevClickWatcher::io_cb(GIOChannel* ch, GIOCondition cond, gpointer data) {
  auto* d = static_cast<Device*>(data);
  if (d->dead) return G_SOURCE_REMOVE;
  if (cond & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)) {
    d->self->mark_dead(d);
    d->watch = 0;
    return G_SOURCE_REMOVE;
  }
  d->self->drain_device(d);
  if (d->dead) {
    d->watch = 0;
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

void EvdevClickWatcher::drain_device(Device* d) {
  unsigned char tmp[4096];
  while (true) {
    ssize_t n = read(d->fd, tmp, sizeof(tmp));
    if (n > 0) {
      d->pending.insert(d->pending.end(), tmp, tmp + n);
      continue;
    }
    if (n == 0) {
      mark_dead(d);
      return;
    }
    if (errno == EINTR) continue;
    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
    mark_dead(d);
    return;
  }

  size_t off = 0;
  while (d->pending.size() - off >= sizeof(struct input_event)) {
    struct input_event ev;
    std::memcpy(&ev, d->pending.data() + off, sizeof(ev));
    off += sizeof(ev);
    if (ev.type == EV_KEY && is_click_button(ev.code)) {
      if (ev.value == 1) emit_button(ev.code, true);
      else if (ev.value == 0) emit_button(ev.code, false);
    }
  }
  if (off > 0) d->pending.erase(d->pending.begin(), d->pending.begin() + off);
}

void EvdevClickWatcher::emit_button(int code, bool pressed) {
  // Several event nodes can belong to one physical mouse; ignore duplicate
  // reports from a second node in the same instant.
  gint64 now = g_get_monotonic_time();
  if (code == last_button_code_ && pressed == last_button_pressed_ &&
      now - last_button_us_ < 15000)
    return;
  last_button_code_ = code;
  last_button_pressed_ = pressed;
  last_button_us_ = now;
  if (code == BTN_LEFT && on_left_button) on_left_button(pressed);
  if (pressed) emit_click(code);
}

void EvdevClickWatcher::emit_click(int code) {
  // Several event nodes can belong to one physical mouse; ignore duplicate
  // presses reported by a second node in the same instant.
  gint64 now = g_get_monotonic_time();
  if (code == last_click_code_ && now - last_click_us_ < 15000) return;
  last_click_code_ = code;
  last_click_us_ = now;
  if (on_click) on_click();
}

gboolean EvdevClickWatcher::rescan_cb(gpointer self) {
  static_cast<EvdevClickWatcher*>(self)->rescan();
  return G_SOURCE_CONTINUE;
}

}  // namespace wr
