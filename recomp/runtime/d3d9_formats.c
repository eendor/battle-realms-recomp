#include "d3d9_internal.h"

// CPU-side layouts are the original D3DFORMAT layouts; GLES color textures
// use RGBA8. Decoding the DXT blocks also works on GPUs without S3TC support.
static const D3dFormat formats[] = {
    {20, 3, 1, 0, 0, GL_RGBA8}, {21, 4, 1, 0, 0, GL_RGBA8},
    {22, 4, 1, 0, 0, GL_RGBA8}, {23, 2, 1, 0, 0, GL_RGBA8},
    {24, 2, 1, 0, 0, GL_RGBA8}, {25, 2, 1, 0, 0, GL_RGBA8},
    {26, 2, 1, 0, 0, GL_RGBA8}, {28, 1, 1, 0, 0, GL_RGBA8},
    {29, 2, 1, 0, 0, GL_RGBA8}, {30, 2, 1, 0, 0, GL_RGBA8},
    {32, 4, 1, 0, 0, GL_RGBA8}, {33, 4, 1, 0, 0, GL_RGBA8},
    {50, 1, 1, 0, 0, GL_RGBA8}, {51, 2, 1, 0, 0, GL_RGBA8},
    {52, 1, 1, 0, 0, GL_RGBA8},
    {71, 4, 1, 1, 0, GL_DEPTH_COMPONENT32F},
    {73, 2, 1, 1, 0, GL_DEPTH_COMPONENT16},
    {75, 4, 1, 1, 1, GL_DEPTH24_STENCIL8},
    {77, 4, 1, 1, 0, GL_DEPTH_COMPONENT24},
    {79, 4, 1, 1, 1, GL_DEPTH24_STENCIL8},
    {80, 2, 1, 1, 0, GL_DEPTH_COMPONENT16},
    {0x31545844, 8, 4, 0, 0, GL_RGBA8},
    {0x32545844, 16, 4, 0, 0, GL_RGBA8},
    {0x33545844, 16, 4, 0, 0, GL_RGBA8},
    {0x34545844, 16, 4, 0, 0, GL_RGBA8},
    {0x35545844, 16, 4, 0, 0, GL_RGBA8},
};

const D3dFormat *d3d_format(uint32_t id) {
    for (unsigned i = 0; i < ARRAY_COUNT(formats); ++i)
        if (formats[i].id == id) return &formats[i];
    return NULL;
}

bool d3d_texture_format(const D3dFormat *format) {
    return format && !format->depth;
}

void d3d_argb(uint32_t c, float rgba[4]) {
    rgba[0] = ((c >> 16) & 255) / 255.0f;
    rgba[1] = ((c >> 8) & 255) / 255.0f;
    rgba[2] = (c & 255) / 255.0f;
    rgba[3] = (c >> 24) / 255.0f;
}

static uint8_t expand(unsigned x, unsigned bits) {
    return (x * 255 + ((1u << bits) - 1) / 2) / ((1u << bits) - 1);
}

static uint32_t u16(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8); }

static void rgb565(unsigned p, uint8_t *out) {
    out[0] = expand(p >> 11, 5);
    out[1] = expand((p >> 5) & 63, 6);
    out[2] = expand(p & 31, 5);
    out[3] = 255;
}

static void decode_dxt(const D3dFormat *format, const uint8_t *src,
                       unsigned width, unsigned height, uint8_t *dst) {
    // FOURCC('D','X','T',digit) stores the variant in the high byte.
    unsigned kind = (format->id >> 24) - '0';
    for (unsigned y = 0; y < height; y += 4) {
        for (unsigned x = 0; x < width; x += 4, src += format->bytes) {
            const uint8_t *color = src + (kind == 1 ? 0 : 8);
            unsigned c0 = u16(color), c1 = u16(color + 2);
            uint8_t palette[4][4] = {{0}, {0}, {0, 0, 0, 255}, {0, 0, 0, 255}};
            rgb565(c0, palette[0]);
            rgb565(c1, palette[1]);
            bool transparent = kind == 1 && c0 <= c1;
            if (transparent) palette[3][3] = 0;
            for (unsigned c = 0; c < 3; ++c) {
                unsigned a = palette[0][c], b = palette[1][c];
                palette[2][c] = transparent ? (a + b) / 2 : (2 * a + b) / 3;
                if (!transparent) palette[3][c] = (a + 2 * b) / 3;
            }
            uint8_t alpha[8] = {src[0], src[1], 0, 0, 0, 0, 0, 255};
            uint64_t alpha_indices = 0;
            if (kind >= 4) {
                unsigned steps = src[0] > src[1] ? 7 : 5;
                for (unsigned i = 1; i < steps; ++i)
                    alpha[i + 1] = ((steps - i) * src[0] + i * src[1]) / steps;
                for (unsigned i = 0; i < 6; ++i)
                    alpha_indices |= (uint64_t)src[i + 2] << (8 * i);
            }
            for (unsigned by = 0; by < 4 && y + by < height; ++by) {
                for (unsigned bx = 0; bx < 4 && x + bx < width; ++bx) {
                    unsigned i = by * 4 + bx;
                    uint8_t *pixel = dst + ((size_t)(y + by) * width + x + bx) * 4;
                    memcpy(pixel, palette[(color[4 + by] >> (2 * bx)) & 3], 4);
                    if (kind == 2 || kind == 3)
                        pixel[3] = expand((src[i / 2] >> (i % 2 * 4)) & 15, 4);
                    if (kind >= 4) pixel[3] = alpha[(alpha_indices >> (3 * i)) & 7];
                }
            }
        }
    }
}

void d3d_decode(const D3dFormat *format, const uint8_t *src,
                unsigned width, unsigned height, uint8_t *rgba) {
    if (format->block == 4) {
        decode_dxt(format, src, width, height, rgba);
        return;
    }
    size_t pixels = (size_t)width * height;
    for (size_t i = 0; i < pixels; ++i, src += format->bytes, rgba += 4) {
        unsigned p = format->bytes >= 2 ? u16(src) : src[0];
        rgba[3] = 255;
        switch (format->id) {
        case 20: case 21: case 22:
            rgba[0] = src[2]; rgba[1] = src[1]; rgba[2] = src[0];
            if (format->id == 21) rgba[3] = src[3];
            break;
        case 32: case 33:
            memcpy(rgba, src, 3);
            if (format->id == 32) rgba[3] = src[3];
            break;
        case 23: rgb565(p, rgba); break;
        case 24: case 25:
            rgba[0] = expand((p >> 10) & 31, 5);
            rgba[1] = expand((p >> 5) & 31, 5);
            rgba[2] = expand(p & 31, 5);
            if (format->id == 25) rgba[3] = p & 0x8000 ? 255 : 0;
            break;
        case 26: case 30:
            rgba[0] = expand((p >> 8) & 15, 4);
            rgba[1] = expand((p >> 4) & 15, 4);
            rgba[2] = expand(p & 15, 4);
            if (format->id == 26) rgba[3] = expand(p >> 12, 4);
            break;
        case 28: rgba[0] = rgba[1] = rgba[2] = 255; rgba[3] = p; break;
        case 29:
            rgba[0] = expand((p >> 5) & 7, 3);
            rgba[1] = expand((p >> 2) & 7, 3);
            rgba[2] = expand(p & 3, 2);
            rgba[3] = p >> 8;
            break;
        case 50: case 51:
            rgba[0] = rgba[1] = rgba[2] = src[0];
            if (format->id == 51) rgba[3] = src[1];
            break;
        case 52:
            rgba[0] = rgba[1] = rgba[2] = expand(p & 15, 4);
            rgba[3] = expand(p >> 4, 4);
            break;
        default: memset(rgba, 0, 4); break;
        }
    }
}

void d3d_encode(const D3dFormat *format, const uint8_t *rgba,
                unsigned width, unsigned height, uint8_t *dst) {
    size_t pixels = (size_t)width * height;
    for (size_t i = 0; i < pixels; ++i, rgba += 4, dst += format->bytes) {
        unsigned r = rgba[0], g = rgba[1], b = rgba[2], a = rgba[3], p;
        switch (format->id) {
        case 20: case 21: case 22:
            dst[0] = b; dst[1] = g; dst[2] = r;
            if (format->id != 20) dst[3] = format->id == 21 ? a : 255;
            break;
        case 32: case 33:
            dst[0] = r; dst[1] = g; dst[2] = b; dst[3] = format->id == 32 ? a : 255;
            break;
        case 23: p = (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3); goto word;
        case 24: case 25:
            p = (a >> 7) << 15 | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3);
            goto word;
        case 26: case 30:
            p = (a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | (b >> 4);
            goto word;
        case 28: dst[0] = a; break;
        case 29: p = (a << 8) | (r >> 5) << 5 | (g >> 5) << 2 | (b >> 6); goto word;
        case 50: dst[0] = r; break;
        case 51: dst[0] = r; dst[1] = a; break;
        case 52: dst[0] = (a & 0xf0) | (r >> 4); break;
        default: break;
        }
        continue;
word:
        dst[0] = p;
        dst[1] = p >> 8;
    }
}
