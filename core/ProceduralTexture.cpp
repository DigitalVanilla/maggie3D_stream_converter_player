#include "ProceduralTexture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace maggie_stream
{
namespace
{
using Rgb = std::array<unsigned char, 3>;

constexpr std::array<Rgb, 8> kUvColors = {{
    {{235, 62, 55}}, {{245, 196, 48}}, {{45, 122, 220}}, {{52, 190, 112}},
    {{235, 116, 35}}, {{170, 80, 205}}, {{35, 185, 190}}, {{225, 225, 225}},
}};

constexpr std::array<std::uint16_t, 10> kDigitGlyphs = {
    0x7b6f, 0x2497, 0x73e7, 0x73cf, 0x5bc9,
    0x79cf, 0x79ef, 0x7249, 0x7bef, 0x7bcf,
};

bool GlyphPixel(std::uint16_t glyph, std::uint32_t x, std::uint32_t y)
{
    return x < 3U && y < 5U && ((glyph >> (14U - y * 3U - x)) & 1U) != 0U;
}

// Integer hashing keeps the natural patterns deterministic across frames and mip sizes.
std::uint32_t PatternHash(std::uint32_t x, std::uint32_t y)
{
    std::uint32_t value = x * 0x9e3779b9U + y * 0x85ebca6bU;
    value ^= value >> 16;
    value *= 0x7feb352dU;
    value ^= value >> 15;
    return value;
}

double PeriodicNoise(double u, double v, std::uint32_t period)
{
    const double x = u * period;
    const double y = v * period;
    const auto ix = static_cast<std::uint32_t>(x);
    const auto iy = static_cast<std::uint32_t>(y);
    const double fx = x - ix;
    const double fy = y - iy;
    const double sx = fx * fx * (3.0 - 2.0 * fx);
    const double sy = fy * fy * (3.0 - 2.0 * fy);
    const auto noise = [period](std::uint32_t a, std::uint32_t b) {
        return (PatternHash(a % period, b % period) & 0xffffU) / 65535.0;
    };
    const double top = noise(ix, iy) * (1.0 - sx) + noise(ix + 1U, iy) * sx;
    const double bottom = noise(ix, iy + 1U) * (1.0 - sx) + noise(ix + 1U, iy + 1U) * sx;
    return top * (1.0 - sy) + bottom * sy;
}

Rgb LabeledCheckerColor(std::uint32_t x, std::uint32_t y, std::uint32_t width)
{
    // Four tiles per axis keep both characters legible even at 32x32.
    const std::uint32_t cell = std::max(1U, width / 4U);
    const std::uint32_t cx = std::min(3U, x / cell);
    const std::uint32_t cy = std::min(3U, y / cell);
    const std::uint32_t lx = x % cell;
    const std::uint32_t ly = y % cell;
    const bool light = ((cx + cy) & 1U) == 0U;
    const std::uint32_t scale = std::max(1U, cell / 10U);
    const std::uint32_t left = cell >= 7U * scale ? (cell - 7U * scale) / 2U : 0U;
    const std::uint32_t top = cell >= 5U * scale ? (cell - 5U * scale) / 2U : 0U;
    const std::uint32_t gx = lx >= left ? (lx - left) / scale : 99U;
    const std::uint32_t gy = ly >= top ? (ly - top) / scale : 99U;
    constexpr std::array<std::uint16_t, 4> letters = {
        0b010101111101101, 0b110101110101110, 0b111100100100111, 0b110101101101110,
    };
    if (GlyphPixel(letters[cy], gx, gy) ||
        (gx >= 4U && GlyphPixel(kDigitGlyphs[cx + 1U], gx - 4U, gy))) {
        return light ? Rgb{{24, 38, 48}} : Rgb{{250, 250, 240}};
    }
    const std::uint32_t line = std::max(1U, width / 256U);
    if (cell >= 16U && (lx < line || ly < line)) return {{32, 42, 52}};
    return light ? Rgb{{232, 214, 166}} : Rgb{{38, 105, 130}};
}

std::uint16_t Pack565(const Rgb &color)
{
    return static_cast<std::uint16_t>(
        ((color[0] * 31U / 255U) << 11) |
        ((color[1] * 63U / 255U) << 5) |
        (color[2] * 31U / 255U));
}

Rgb Unpack565(std::uint16_t value)
{
    return {{
        static_cast<unsigned char>(((value >> 11) & 31U) * 255U / 31U),
        static_cast<unsigned char>(((value >> 5) & 63U) * 255U / 63U),
        static_cast<unsigned char>((value & 31U) * 255U / 31U),
    }};
}

unsigned int ColorDistance(const Rgb &a, const Rgb &b)
{
    const int dr = static_cast<int>(a[0]) - b[0];
    const int dg = static_cast<int>(a[1]) - b[1];
    const int db = static_cast<int>(a[2]) - b[2];
    return static_cast<unsigned int>(dr * dr + dg * dg + db * db);
}

Rgb UvGridColor(std::uint32_t x, std::uint32_t y, std::uint32_t width)
{
    const std::uint32_t cell = std::max(1U, width / 8U);
    const std::uint32_t cx = std::min(7U, x / cell);
    const std::uint32_t cy = std::min(7U, y / cell);
    const std::uint32_t local_x = x % cell;
    const std::uint32_t local_y = y % cell;
    const std::uint32_t line = std::max(1U, width / 256U);
    const bool major_line = (cx % 2U == 0U && local_x < line * 2U) ||
                            (cy % 2U == 0U && local_y < line * 2U);
    const bool minor_line = local_x < line || local_y < line;
    const std::size_t tile = static_cast<std::size_t>((cy / 2U) * 4U + cx / 2U);
    Rgb color = kUvColors[tile % kUvColors.size()];

    if (major_line) {
        return {{24, 28, 36}};
    }
    if (minor_line) {
        return {{205, 215, 225}};
    }

    const std::uint32_t label_scale = std::max(1U, cell / 18U);
    const std::uint32_t label_width = 3U * label_scale;
    const std::uint32_t label_height = 5U * label_scale;
    const std::uint32_t label_x = cell > label_width ? (cell - label_width) / 2U : 0U;
    const std::uint32_t label_y = cell > label_height ? (cell - label_height) / 2U : 0U;
    const std::uint32_t gx = local_x >= label_x ? (local_x - label_x) / label_scale : 99U;
    const std::uint32_t gy = local_y >= label_y ? (local_y - label_y) / label_scale : 99U;
    const std::uint32_t digit = (cy * 8U + cx) % 10U;
    if (GlyphPixel(kDigitGlyphs[digit], gx, gy)) {
        return {{250, 250, 250}};
    }

    return color;
}

Rgb PixelColor(MaggieProceduralTexturePattern pattern, std::uint32_t x, std::uint32_t y, std::uint32_t width)
{
    const std::uint32_t cell = std::max(1U, width / 8U);
    switch (pattern) {
    case MaggieProceduralTexturePattern::Checkerboard: {
        const bool light = (((x / std::max(1U, width / 16U)) + (y / std::max(1U, width / 16U))) & 1U) == 0U;
        const unsigned char value = light ? 230 : 28;
        return {{value, value, value}};
    }
    case MaggieProceduralTexturePattern::UvTestGrid:
        return UvGridColor(x, y, width);
    case MaggieProceduralTexturePattern::Grid: {
        const std::uint32_t line = std::max(1U, width / 128U);
        const bool major = (x % cell < line * 2U) || (y % cell < line * 2U);
        const bool minor = (x % std::max(1U, cell / 4U) < line) || (y % std::max(1U, cell / 4U) < line);
        return major ? Rgb{{35, 42, 52}} : (minor ? Rgb{{130, 145, 160}} : Rgb{{220, 226, 232}});
    }
    case MaggieProceduralTexturePattern::Stripes: {
        const bool band = ((static_cast<std::uint64_t>(x) * 12U / width) & 1U) == 0U;
        return band ? Rgb{{38, 150, 210}} : Rgb{{242, 188, 58}};
    }
    case MaggieProceduralTexturePattern::Dots: {
        const std::uint32_t period = std::max(2U, width / 8U);
        const std::uint32_t radius = std::max(1U, period / 5U);
        const std::uint32_t dx = x % period;
        const std::uint32_t dy = y % period;
        const std::int32_t sx = static_cast<std::int32_t>(dx) - static_cast<std::int32_t>(period / 2U);
        const std::int32_t sy = static_cast<std::int32_t>(dy) - static_cast<std::int32_t>(period / 2U);
        const bool dot = static_cast<std::uint32_t>(sx * sx + sy * sy) <= radius * radius;
        return dot ? Rgb{{220, 72, 72}} : Rgb{{238, 238, 232}};
    }
    case MaggieProceduralTexturePattern::ColorBars: {
        constexpr std::array<Rgb, 8> bars = {{
            {{235, 235, 235}}, {{235, 220, 48}}, {{48, 220, 220}}, {{48, 220, 48}},
            {{220, 48, 220}}, {{220, 48, 48}}, {{48, 48, 220}}, {{24, 24, 24}},
        }};
        return bars[std::min<std::size_t>(7U, static_cast<std::size_t>(x) * bars.size() / width)];
    }
    case MaggieProceduralTexturePattern::UvCoordinates: {
        const auto denominator = std::max(1U, width - 1U);
        // Image rows run downward; OBJ V increases upward (the renderer flips V).
        return {{static_cast<unsigned char>(x * 255U / denominator),
                 static_cast<unsigned char>(255U - y * 255U / denominator), 0}};
    }
    case MaggieProceduralTexturePattern::LabeledChecker:
        return LabeledCheckerColor(x, y, width);
    case MaggieProceduralTexturePattern::ConcentricRings: {
        const double dx = (2.0 * x + 1.0) / width - 1.0;
        const double dy = (2.0 * y + 1.0) / width - 1.0;
        const auto ring = static_cast<unsigned int>(std::sqrt(dx * dx + dy * dy) * 8.0);
        return (ring & 1U) == 0U ? Rgb{{238, 224, 177}} : Rgb{{42, 72, 112}};
    }
    case MaggieProceduralTexturePattern::DiagonalChecker: {
        const auto a = (static_cast<std::uint64_t>(x) + y + 1U) * 8U / width;
        const auto b = (static_cast<std::uint64_t>(x) + width - y) * 8U / width;
        return ((a + b) & 1U) == 0U ? Rgb{{225, 228, 235}} : Rgb{{72, 52, 105}};
    }
    case MaggieProceduralTexturePattern::BrickTiles: {
        const std::uint32_t brick_width = std::max(2U, width / 4U);
        const std::uint32_t brick_height = std::max(1U, width / 8U);
        const std::uint32_t row = y / brick_height;
        const std::uint32_t shifted_x = x + (row & 1U) * (brick_width / 2U);
        const std::uint32_t mortar = std::max(1U, width / 128U);
        if (shifted_x % brick_width < mortar || y % brick_height < mortar) return {{210, 204, 187}};
        const auto shade = static_cast<unsigned char>(PatternHash((shifted_x / brick_width) % 4U, row % 8U) % 30U);
        return {{static_cast<unsigned char>(155U + shade), static_cast<unsigned char>(65U + shade),
                 static_cast<unsigned char>(45U + shade)}};
    }
    case MaggieProceduralTexturePattern::Marble: {
        const double u = (x + 0.5) / width;
        const double v = (y + 0.5) / width;
        const double noise = PeriodicNoise(u, v, 4) + 0.5 * PeriodicNoise(u, v, 8);
        // Integer frequencies and periodic noise make the marble repeat across both edges.
        const double wave = 0.5 + 0.5 * std::sin(6.283185307179586 * (4.0 * u + 2.0 * v) + 5.0 * noise);
        const double squared = wave * wave;
        const double fourth = squared * squared;
        const double vein = fourth * fourth * fourth;
        return {{static_cast<unsigned char>(235.0 - 175.0 * vein),
                 static_cast<unsigned char>(232.0 - 157.0 * vein),
                 static_cast<unsigned char>(224.0 - 134.0 * vein)}};
    }
    case MaggieProceduralTexturePattern::Count:
        break;
    }
    return {{230, 230, 230}};
}
}

std::vector<unsigned char> MakeProceduralRgbLevel(MaggieProceduralTexturePattern pattern, std::uint32_t width)
{
    std::vector<unsigned char> rgb(static_cast<std::size_t>(width) * width * 3U);
    for (std::uint32_t y = 0; y < width; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const Rgb color = PixelColor(pattern, x, y, width);
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 3U;
            rgb[offset + 0] = color[0];
            rgb[offset + 1] = color[1];
            rgb[offset + 2] = color[2];
        }
    }
    return rgb;
}

void AppendDxt1RgbLevel(std::vector<std::uint8_t> &data, const std::vector<unsigned char> &rgb, std::uint32_t width)
{
    for (std::uint32_t by = 0; by < width; by += 4U) {
        for (std::uint32_t bx = 0; bx < width; bx += 4U) {
            std::array<Rgb, 16> pixels{};
            Rgb low{{255, 255, 255}};
            Rgb high{{0, 0, 0}};
            for (std::uint32_t py = 0; py < 4U; ++py) {
                for (std::uint32_t px = 0; px < 4U; ++px) {
                    const std::size_t index = static_cast<std::size_t>(py * 4U + px);
                    const std::size_t source = (static_cast<std::size_t>(by + py) * width + bx + px) * 3U;
                    pixels[index] = {{rgb[source], rgb[source + 1], rgb[source + 2]}};
                    const unsigned int lum = 299U * pixels[index][0] + 587U * pixels[index][1] + 114U * pixels[index][2];
                    const unsigned int low_lum = 299U * low[0] + 587U * low[1] + 114U * low[2];
                    const unsigned int high_lum = 299U * high[0] + 587U * high[1] + 114U * high[2];
                    if (lum < low_lum) low = pixels[index];
                    if (lum > high_lum) high = pixels[index];
                }
            }

            std::uint16_t c0 = Pack565(high);
            std::uint16_t c1 = Pack565(low);
            if (c0 < c1) {
                std::swap(c0, c1);
            }
            if (c0 == c1) {
                if (c0 == 0xffffU) {
                    --c1;
                } else {
                    ++c0;
                }
            }
            const Rgb a = Unpack565(c0);
            const Rgb b = Unpack565(c1);
            const std::array<Rgb, 4> palette = {{
                a, b,
                {{static_cast<unsigned char>((2U * a[0] + b[0]) / 3U), static_cast<unsigned char>((2U * a[1] + b[1]) / 3U), static_cast<unsigned char>((2U * a[2] + b[2]) / 3U)}},
                {{static_cast<unsigned char>((a[0] + 2U * b[0]) / 3U), static_cast<unsigned char>((a[1] + 2U * b[1]) / 3U), static_cast<unsigned char>((a[2] + 2U * b[2]) / 3U)}},
            }};
            data.push_back(static_cast<std::uint8_t>(c0 & 255U));
            data.push_back(static_cast<std::uint8_t>(c0 >> 8));
            data.push_back(static_cast<std::uint8_t>(c1 & 255U));
            data.push_back(static_cast<std::uint8_t>(c1 >> 8));
            std::uint32_t indices = 0;
            for (std::size_t i = 0; i < pixels.size(); ++i) {
                unsigned int best = 0;
                unsigned int best_distance = ColorDistance(pixels[i], palette[0]);
                for (unsigned int p = 1; p < palette.size(); ++p) {
                    const unsigned int distance = ColorDistance(pixels[i], palette[p]);
                    if (distance < best_distance) {
                        best = p;
                        best_distance = distance;
                    }
                }
                indices |= best << (2U * i);
            }
            for (unsigned int byte = 0; byte < 4U; ++byte) {
                data.push_back(static_cast<std::uint8_t>((indices >> (8U * byte)) & 255U));
            }
        }
    }
}
}
