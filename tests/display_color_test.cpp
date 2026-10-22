#include "display_color.h"
#include "roamer.h"
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>

int main(){
    assert(display::fromRgb(0xff0000).raw==0xf800);
    assert(display::fromRgb(0x00ff00).raw==0x07e0);
    assert(display::fromRgb(0x0000ff).raw==0x001f);
    assert(lgfx::get_depth<display::Pixel>::value==lgfx::rgb565_nonswapped);
    lgfx::color_conv_t colors(lgfx::rgb565_2Byte);
    // M5GFX treats signed int literals as RGB565, unsigned 32-bit as RGB888.
    // Diagnostic and Wi-Fi screens must use the latter for their 24-bit colors.
    assert(colors.convert(0x080f1bu)==colors.convert(display::fromRgb(0x080f1bu)));
    assert(colors.convert(0x080f1b)!=colors.convert(0x080f1bu));
    for(int i=0;i<16;i++){
        const auto rgb=roamer_palette()[i];
        const auto pixel=display::fromRgb(rgb);
        assert(colors.convert(rgb)==colors.convert(pixel));
        lgfx::swap565_t wire;wire=pixel;
        const auto* bytes=reinterpret_cast<const unsigned char*>(&wire);
        assert(bytes[0]==pixel.raw>>8&&bytes[1]==(pixel.raw&255));
        assert(abs(int(wire.R8())-int(rgb>>16))<=7);
        assert(abs(int(wire.G8())-int((rgb>>8)&255))<=3);
        assert(abs(int(wire.B8())-int(rgb&255))<=7);
    }
    puts("PASS: actual M5GFX native pixel type, LCD byte order, all 16 palette colors");
}
