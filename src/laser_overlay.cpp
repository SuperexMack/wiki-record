#include "laser_overlay.h"
#include <algorithm>
#include <cmath>

namespace wr {

void LaserOverlay::configure(double duration_sec, int width_px) {
  std::lock_guard<std::mutex> lk(mu_);
  strokes_.clear();
  active_ = -1;
  duration_sec_ = std::max(0.0, duration_sec);
  width_px_ = std::clamp(width_px, 1, 64);
}

void LaserOverlay::reset() {
  std::lock_guard<std::mutex> lk(mu_);
  strokes_.clear();
  active_ = -1;
}

void LaserOverlay::prune_locked(double now_sec) {
  // Keep at most max_pts points (first/last preserved). Hand-drawn strokes are
  // sampled at up to 100 Hz, so long finished strokes would otherwise make
  // every later frame re-rasterize thousands of segments (4 glow passes
  // each) and the recording progressively lags the longer it runs.
  auto decimate_stroke = [](Stroke& s, size_t max_pts) {
    if (s.pts.size() <= max_pts || max_pts < 2) return;
    std::vector<Point> kept;
    kept.reserve(max_pts);
    const double stride = double(s.pts.size() - 1) / double(max_pts - 1);
    for (size_t i = 0; i < max_pts; ++i) kept.push_back(s.pts[size_t(std::lround(i * stride))]);
    s.pts.swap(kept);
  };
  constexpr size_t kMaxPointsPerStroke = 120;
  constexpr size_t kMaxTotalPoints = 1500;
  if (duration_sec_ > 0.0) {
    size_t write = 0;
    int new_active = -1;
    for (size_t i = 0; i < strokes_.size(); ++i) {
      Stroke& s = strokes_[i];
      const bool keep = s.active || (now_sec - s.ended_at <= duration_sec_);
      if (!keep) continue;
      if (int(i) == active_) new_active = int(write);
      if (write != i) strokes_[write] = std::move(s);
      ++write;
    }
    strokes_.resize(write);
    active_ = new_active;
  }
  // Bound the draw cost of permanent/old strokes: decimate finished strokes
  // and progressively halve the oldest ones if the total still exceeds the cap.
  size_t total = 0;
  for (Stroke& s : strokes_) {
    if (!s.active) decimate_stroke(s, kMaxPointsPerStroke);
    total += s.pts.size();
  }
  for (Stroke& s : strokes_) {
    if (total <= kMaxTotalPoints) break;
    if (s.active || s.pts.size() <= 20) continue;
    size_t before = s.pts.size();
    decimate_stroke(s, before / 2);
    total -= before - s.pts.size();
  }
}

void LaserOverlay::finish_active(double now_sec) {
  std::lock_guard<std::mutex> lk(mu_);
  if (active_ >= 0 && active_ < int(strokes_.size())) {
    strokes_[active_].active = false;
    strokes_[active_].ended_at = now_sec;
  }
  active_ = -1;
  prune_locked(now_sec);
}

void LaserOverlay::sample(double now_sec, bool down, bool have_pos, double nx, double ny) {
  std::lock_guard<std::mutex> lk(mu_);
  if (!down) {
    if (active_ >= 0 && active_ < int(strokes_.size())) {
      strokes_[active_].active = false;
      strokes_[active_].ended_at = now_sec;
    }
    active_ = -1;
    prune_locked(now_sec);
    return;
  }

  const bool inside = have_pos && nx >= 0.0 && nx <= 1.0 && ny >= 0.0 && ny <= 1.0;
  if (!inside) {
    // Do not connect strokes across the edge of the recorded region.
    if (active_ >= 0 && active_ < int(strokes_.size())) {
      strokes_[active_].active = false;
      strokes_[active_].ended_at = now_sec;
    }
    active_ = -1;
    prune_locked(now_sec);
    return;
  }

  if (active_ < 0 || active_ >= int(strokes_.size())) {
    Stroke s;
    s.pts.push_back({now_sec, nx, ny});
    s.active = true;
    strokes_.push_back(std::move(s));
    active_ = int(strokes_.size()) - 1;
  } else {
    Stroke& s = strokes_[active_];
    const Point& p = s.pts.back();
    const double dx = nx - p.x, dy = ny - p.y;
    const double d2 = dx * dx + dy * dy;
    if (d2 > 1e-12 && (d2 >= 0.000004 || now_sec - p.t >= 0.04)) {
      s.pts.push_back({now_sec, nx, ny});
      // A single long scribble must not grow draw cost without bound either.
      if (s.pts.size() > 250) {
        std::vector<Point> kept;
        kept.reserve(140);
        const double stride = double(s.pts.size() - 1) / 139.0;
        for (size_t i = 0; i < 140; ++i) kept.push_back(s.pts[size_t(std::lround(i * stride))]);
        s.pts.swap(kept);
      }
    }
  }
  prune_locked(now_sec);
}

void LaserOverlay::draw(cairo_t* cr, double now_sec) const {
  if (!cr) return;
  cairo_surface_t* surface = cairo_get_target(cr);
  if (!surface || cairo_surface_get_type(surface) != CAIRO_SURFACE_TYPE_IMAGE) return;
  draw(cr, now_sec, cairo_image_surface_get_width(surface),
       cairo_image_surface_get_height(surface));
}

void LaserOverlay::draw(cairo_t* cr, double now_sec, int W, int H) const {
  if (!cr || W <= 0 || H <= 0) return;

  std::lock_guard<std::mutex> lk(mu_);
  const double base = double(width_px_);
  cairo_save(cr);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

  for (const Stroke& s : strokes_) {
    if (s.pts.empty()) continue;
    if (!s.active && duration_sec_ > 0.0 && now_sec - s.ended_at > duration_sec_) continue;

    if (s.pts.size() == 1) {
      const Point& p = s.pts.front();
      const double cx = p.x * W, cy = p.y * H;
      const struct {
        double scale;
        double r, g, b, a;
      } passes[] = {
          {3.4, 1.0, 0.05, 0.04, 0.18},
          {2.1, 1.0, 0.10, 0.06, 0.35},
          {1.25, 1.0, 0.16, 0.08, 0.95},
          {0.45, 1.0, 0.92, 0.72, 0.95},
      };
      for (const auto& q : passes) {
        cairo_arc(cr, cx, cy, std::max(0.5, base * q.scale * 0.5), 0.0,
                  2.0 * 3.14159265358979323846);
        cairo_set_source_rgba(cr, q.r, q.g, q.b, q.a);
        cairo_fill(cr);
      }
      continue;
    }

    auto stroke_path = [&](double lw, double r, double g, double b, double a) {
      cairo_new_path(cr);
      cairo_move_to(cr, s.pts[0].x * W, s.pts[0].y * H);
      for (size_t i = 1; i < s.pts.size(); ++i)
        cairo_line_to(cr, s.pts[i].x * W, s.pts[i].y * H);
      cairo_set_line_width(cr, std::max(1.0, lw));
      cairo_set_source_rgba(cr, r, g, b, a);
      cairo_stroke(cr);
    };
    if (s.active) {
      stroke_path(base * 3.4, 1.0, 0.05, 0.04, 0.18);
      stroke_path(base * 2.1, 1.0, 0.10, 0.06, 0.35);
    }
    // Finished strokes use two passes instead of four: they accumulate over
    // a long recording, and re-rasterizing every glow pass of every old
    // stroke on every frame is what made long recordings lag progressively.
    stroke_path(base * 1.25, 1.0, 0.16, 0.08, 0.95);
    stroke_path(std::max(1.0, base * 0.45), 1.0, 0.92, 0.72, 0.95);
  }
  cairo_restore(cr);
}

}  // namespace wr
