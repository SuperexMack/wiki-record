#include "privacy_blur.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace wr {
namespace {

inline int clamp_index(int i, int n) {
  if (i < 0) return 0;
  if (i >= n) return n - 1;
  return i;
}

// Box blur of an RGBx small image (4 bytes per pixel). Alpha/padding byte is
// left untouched. Runs two passes for a smoother, privacy-safe result.
void box_blur_rgb(std::vector<uint8_t>& img, int w, int h, int r) {
  if (r < 1 || w < 2 || h < 2) return;
  r = std::min(r, std::max(1, std::min(w, h) / 2));
  const int win = 2 * r + 1;
  std::vector<uint8_t> tmp(img.size());

  // Horizontal pass: img -> tmp.
  for (int y = 0; y < h; ++y) {
    const uint8_t* src = &img[static_cast<size_t>(y) * w * 4];
    uint8_t* dst = &tmp[static_cast<size_t>(y) * w * 4];
    int sum[3] = {0, 0, 0};
    for (int k = -r; k <= r; ++k) {
      const int x = clamp_index(k, w);
      for (int c = 0; c < 3; ++c) sum[c] += src[x * 4 + c];
    }
    for (int x = 0; x < w; ++x) {
      for (int c = 0; c < 3; ++c) dst[x * 4 + c] = uint8_t(sum[c] / win);
      const int out_x = clamp_index(x - r, w);
      const int in_x = clamp_index(x + r + 1, w);
      for (int c = 0; c < 3; ++c) sum[c] += src[in_x * 4 + c] - src[out_x * 4 + c];
    }
  }

  // Vertical pass: tmp -> img.
  for (int x = 0; x < w; ++x) {
    int sum[3] = {0, 0, 0};
    for (int k = -r; k <= r; ++k) {
      const int y = clamp_index(k, h);
      for (int c = 0; c < 3; ++c) sum[c] += tmp[(static_cast<size_t>(y) * w + x) * 4 + c];
    }
    for (int y = 0; y < h; ++y) {
      uint8_t* dst = &img[(static_cast<size_t>(y) * w + x) * 4];
      for (int c = 0; c < 3; ++c) dst[c] = uint8_t(sum[c] / win);
      const int out_y = clamp_index(y - r, h);
      const int in_y = clamp_index(y + r + 1, h);
      for (int c = 0; c < 3; ++c)
        sum[c] += tmp[(static_cast<size_t>(in_y) * w + x) * 4 + c] -
                  tmp[(static_cast<size_t>(out_y) * w + x) * 4 + c];
    }
  }
}

}  // namespace

bool blur_surface_region(cairo_surface_t* surface, int x, int y, int w, int h, int radius) {
  if (!surface) return false;
  if (cairo_surface_get_type(surface) != CAIRO_SURFACE_TYPE_IMAGE) return false;
  const cairo_format_t fmt = cairo_image_surface_get_format(surface);
  if (fmt != CAIRO_FORMAT_ARGB32 && fmt != CAIRO_FORMAT_RGB24) return false;

  const int W = cairo_image_surface_get_width(surface);
  const int H = cairo_image_surface_get_height(surface);
  const int stride = cairo_image_surface_get_stride(surface);
  if (W <= 0 || H <= 0 || stride < W * 4) return false;

  // Clip to the surface.
  int x0 = std::max(0, x), y0 = std::max(0, y);
  int x1 = std::min(W, x + w), y1 = std::min(H, y + h);
  const int rw = x1 - x0, rh = y1 - y0;
  if (rw < 2 || rh < 2) return false;

  if (radius <= 0) radius = std::clamp(std::min(W, H) / 40, 8, 28);
  radius = std::clamp(radius, 1, std::max(1, std::min(rw, rh)));

  // Downsample by block averaging, blur the small image, then bilinear
  // upsample. This gives a strong, smooth privacy blur at low CPU cost.
  int d = std::clamp(radius / 2, 2, 24);
  d = std::min(d, std::max(2, std::min(rw, rh) / 2));
  if (d < 2) d = 2;
  const int dw = (rw + d - 1) / d;
  const int dh = (rh + d - 1) / d;
  if (dw <= 0 || dh <= 0) return false;

  cairo_surface_flush(surface);
  uint8_t* data = cairo_image_surface_get_data(surface);
  if (!data) return false;

  std::vector<uint8_t> small(static_cast<size_t>(dw) * dh * 4, 0);
  for (int sy = 0; sy < dh; ++sy) {
    const int by0 = sy * d;
    const int by1 = std::min(rh, by0 + d);
    for (int sx = 0; sx < dw; ++sx) {
      const int bx0 = sx * d;
      const int bx1 = std::min(rw, bx0 + d);
      int64_t sum[3] = {0, 0, 0};
      int64_t count = 0;
      for (int yy = by0; yy < by1; ++yy) {
        const uint8_t* row = data + static_cast<size_t>(y0 + yy) * stride +
                             static_cast<size_t>(x0 + bx0) * 4;
        for (int xx = bx0; xx < bx1; ++xx, row += 4) {
          sum[0] += row[0];
          sum[1] += row[1];
          sum[2] += row[2];
          ++count;
        }
      }
      if (count <= 0) count = 1;
      uint8_t* dst = &small[(static_cast<size_t>(sy) * dw + sx) * 4];
      for (int c = 0; c < 3; ++c) dst[c] = uint8_t(sum[c] / count);
      dst[3] = 255;
    }
  }

  const int r2 = std::clamp(radius / d, 1, 6);
  box_blur_rgb(small, dw, dh, r2);
  box_blur_rgb(small, dw, dh, r2);

  // Bilinear upsample back into the selected region.
  for (int oy = 0; oy < rh; ++oy) {
    const double gy = std::clamp((oy + 0.5) / d - 0.5, 0.0, double(dh - 1));
    const int y_a = int(std::floor(gy));
    const int y_b = std::min(y_a + 1, dh - 1);
    const double fy = gy - y_a;
    for (int ox = 0; ox < rw; ++ox) {
      const double gx = std::clamp((ox + 0.5) / d - 0.5, 0.0, double(dw - 1));
      const int x_a = int(std::floor(gx));
      const int x_b = std::min(x_a + 1, dw - 1);
      const double fx = gx - x_a;

      const uint8_t* p00 = &small[(static_cast<size_t>(y_a) * dw + x_a) * 4];
      const uint8_t* p10 = &small[(static_cast<size_t>(y_a) * dw + x_b) * 4];
      const uint8_t* p01 = &small[(static_cast<size_t>(y_b) * dw + x_a) * 4];
      const uint8_t* p11 = &small[(static_cast<size_t>(y_b) * dw + x_b) * 4];
      uint8_t* dst = data + static_cast<size_t>(y0 + oy) * stride +
                     static_cast<size_t>(x0 + ox) * 4;
      for (int c = 0; c < 3; ++c) {
        const double top = p00[c] * (1.0 - fx) + p10[c] * fx;
        const double bottom = p01[c] * (1.0 - fx) + p11[c] * fx;
        const double v = top * (1.0 - fy) + bottom * fy;
        dst[c] = uint8_t(std::clamp(int(std::lround(v)), 0, 255));
      }
      // dst[3] (alpha/padding) is intentionally preserved.
    }
  }
  cairo_surface_mark_dirty_rectangle(surface, x0, y0, rw, rh);
  return true;
}

}  // namespace wr
