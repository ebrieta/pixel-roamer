#pragma once
#include <lgfx/v1/misc/colortype.hpp>

namespace display {
using Pixel=lgfx::rgb565_t;
static_assert(!Pixel::swapped,"Framebuffer pixels are native RGB565");
inline Pixel fromRgb(uint32_t rgb){return Pixel(rgb>>16,(rgb>>8)&255,rgb&255);}
}
