#pragma once
#include <cairo.h>

namespace wr {

// Blurs one rectangle (in surface pixel coordinates) of an image surface in
// place. radius <= 0 picks a size-based default. Only 32-bit cairo image
// surfaces (ARGB32 / RGB24) are modified. Returns true when pixels were blurred.
bool blur_surface_region(cairo_surface_t* surface, int x, int y, int w, int h, int radius = 0);

}  // namespace wr
