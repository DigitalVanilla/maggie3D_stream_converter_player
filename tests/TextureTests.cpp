#include "core/ProceduralTexture.h"
#include "core/TexturePayload.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
void Require(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

void CheckPatterns()
{
    std::vector<std::vector<unsigned char>> seen_patterns;
    for (unsigned int pattern = 0; pattern < static_cast<unsigned int>(MaggieProceduralTexturePattern::Count); ++pattern) {
        for (std::uint32_t width = 32; width <= 1024; width *= 2) {
            const auto rgb = maggie_stream::MakeProceduralRgbLevel(
                static_cast<MaggieProceduralTexturePattern>(pattern), width);
            std::vector<std::uint8_t> dxt;
            maggie_stream::AppendDxt1RgbLevel(dxt, rgb, width);
            Require(rgb.size() == width * width * 3U, "Incorrect RGB buffer size");
            Require(dxt.size() == width * width / 2U, "Incorrect DXT1 buffer size");
            if (width == 256) {
                for (const auto &previous : seen_patterns) Require(rgb != previous, "Two patterns produce identical images");
                seen_patterns.push_back(rgb);
            }
            for (std::size_t offset = 0; offset < dxt.size(); offset += 8) {
                const auto c0 = dxt[offset] | (dxt[offset + 1] << 8);
                const auto c1 = dxt[offset + 2] | (dxt[offset + 3] << 8);
                Require(c0 > c1, "Procedural DXT1 block uses transparent mode");
            }
            if (pattern == static_cast<unsigned int>(MaggieProceduralTexturePattern::Stripes)) {
                std::vector<unsigned int> bands(1, 1);
                for (std::uint32_t x = 1; x < width; ++x) {
                    if (rgb[x * 3] != rgb[(x - 1) * 3]) bands.push_back(1);
                    else ++bands.back();
                }
                Require(bands.size() == 12, "Stripe count changes with resolution");
                const auto bounds = std::minmax_element(bands.begin(), bands.end());
                Require(*bounds.second - *bounds.first <= 1, "Stripe widths are uneven");
            }
        }
    }
    const auto grid = maggie_stream::MakeProceduralRgbLevel(MaggieProceduralTexturePattern::UvTestGrid, 256);
    const std::size_t lower_tile = (132U * 256U + 4U) * 3U;
    Require(grid[lower_tile] == 235 && grid[lower_tile + 1] == 62 && grid[lower_tile + 2] == 55,
            "UV grid does not wrap its palette in the lower half");
}

void CheckNewPatterns()
{
    using Pattern = MaggieProceduralTexturePattern;
    constexpr std::uint32_t width = 256;
    const auto pixel = [](const std::vector<unsigned char> &rgb, std::uint32_t x, std::uint32_t y) {
        const auto offset = (y * width + x) * 3U;
        return std::array<unsigned char, 3>{{rgb[offset], rgb[offset + 1], rgb[offset + 2]}};
    };
    const auto uv = maggie_stream::MakeProceduralRgbLevel(Pattern::UvCoordinates, width);
    Require(pixel(uv, 0, 0) == std::array<unsigned char, 3>{{0, 255, 0}}, "UV V orientation is reversed");
    Require(pixel(uv, 255, 255) == std::array<unsigned char, 3>{{255, 0, 0}}, "UV gradient endpoints are incorrect");
    for (std::uint32_t i = 1; i < width; ++i) {
        Require(pixel(uv, i, 90)[0] > pixel(uv, i - 1, 90)[0], "U gradient is not increasing");
        Require(pixel(uv, 90, i)[1] < pixel(uv, 90, i - 1)[1], "V gradient is not decreasing down the image");
    }
    const auto rings = maggie_stream::MakeProceduralRgbLevel(Pattern::ConcentricRings, width);
    for (std::uint32_t y = 0; y < width; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            Require(pixel(rings, x, y) == pixel(rings, width - 1 - x, y), "Rings are not horizontally centered");
            Require(pixel(rings, x, y) == pixel(rings, x, width - 1 - y), "Rings are not vertically centered");
        }
    }
    const auto bricks = maggie_stream::MakeProceduralRgbLevel(Pattern::BrickTiles, width);
    Require(pixel(bricks, 0, 8) == pixel(bricks, 32, 40), "Brick mortar does not stagger by half a brick");
    Require(pixel(bricks, 0, 8) != pixel(bricks, 0, 40), "Adjacent brick rows are not staggered");
    const auto marble = maggie_stream::MakeProceduralRgbLevel(Pattern::Marble, width);
    Require(marble == maggie_stream::MakeProceduralRgbLevel(Pattern::Marble, width), "Marble changes across generations");
    for (unsigned int pattern = static_cast<unsigned int>(Pattern::UvCoordinates);
         pattern < static_cast<unsigned int>(Pattern::Count); ++pattern) {
        MaggieStreamConvertOptions options;
        options.texture_width = 64;
        options.fallback_pattern = static_cast<Pattern>(pattern);
        const auto payload = maggie_stream::BuildTexturePayload(options, {});
        std::vector<std::uint8_t> expected;
        for (const auto mip_width : {64U, 32U}) {
            maggie_stream::AppendDxt1RgbLevel(expected,
                maggie_stream::MakeProceduralRgbLevel(options.fallback_pattern, mip_width), mip_width);
        }
        Require(payload.used_procedural_texture && payload.data == expected, "Export did not use the selected new pattern");
    }
}

class DdsFixture
{
public:
    const std::filesystem::path path = "build/texture-tests-fixture.dds";

    DdsFixture()
    {
        Require(!std::filesystem::exists(path), "DDS fixture path already exists; refusing to overwrite");
    }

    ~DdsFixture()
    {
        std::error_code error;
        std::filesystem::remove(path, error);
    }

    void Write(const std::vector<std::uint8_t> &data) const
    {
        std::array<unsigned char, 128> header{};
        const auto write_u32 = [&](unsigned int offset, unsigned int value) {
            for (unsigned int i = 0; i < 4; ++i) header[offset + i] = (value >> (8 * i)) & 255;
        };
        header[0] = 'D'; header[1] = 'D'; header[2] = 'S'; header[3] = ' ';
        write_u32(4, 124); write_u32(8, 0xA1007); write_u32(12, 128); write_u32(16, 128);
        write_u32(20, 8192); write_u32(28, 3); write_u32(76, 32); write_u32(80, 4);
        header[84] = 'D'; header[85] = 'X'; header[86] = 'T'; header[87] = '1';
        write_u32(108, 0x401008);
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char *>(header.data()), header.size());
        out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        out.close();
        Require(static_cast<bool>(out), "Could not write DDS fixture");
    }
};

void CheckDdsMips()
{
    DdsFixture fixture;
    const auto pattern = MaggieProceduralTexturePattern::ColorBars;
    std::vector<std::uint8_t> fallback64, fallback32;
    maggie_stream::AppendDxt1RgbLevel(fallback64, maggie_stream::MakeProceduralRgbLevel(pattern, 64), 64);
    maggie_stream::AppendDxt1RgbLevel(fallback32, maggie_stream::MakeProceduralRgbLevel(pattern, 32), 32);
    std::vector<std::uint8_t> complete(8192, 0x11);
    complete.insert(complete.end(), 2048, 0x22);
    complete.insert(complete.end(), 512, 0x33);
    fixture.Write(complete);
    auto payload = maggie_stream::LoadDdsTexturePayload(fixture.path, 0, pattern);
    Require(payload.data == complete && !payload.added_procedural_mip_fallback,
            "Complete DDS mip chain was modified");

    for (const std::size_t partial : {0U, 1U, 511U, 512U, 1024U, 2047U}) {
        std::vector<std::uint8_t> source(8192, 0x11);
        source.insert(source.end(), partial, 0xAA);
        fixture.Write(source);
        payload = maggie_stream::LoadDdsTexturePayload(fixture.path, 0, pattern);
        std::vector<std::uint8_t> expected(8192, 0x11);
        expected.insert(expected.end(), fallback64.begin(), fallback64.end());
        expected.insert(expected.end(), fallback32.begin(), fallback32.end());
        Require(payload.data == expected && payload.added_procedural_mip_fallback,
                "Incomplete DDS mip data was reused instead of the selected fallback");
    }

    for (const std::size_t partial : {0U, 511U}) {
        fixture.Write(std::vector<std::uint8_t>(complete.begin(), complete.begin() + 8192 + 2048 + partial));
        payload = maggie_stream::LoadDdsTexturePayload(fixture.path, 0, pattern);
        std::vector<std::uint8_t> expected(complete.begin(), complete.begin() + 8192 + 2048);
        expected.insert(expected.end(), fallback32.begin(), fallback32.end());
        Require(payload.data == expected && payload.added_procedural_mip_fallback,
                "Valid upper mips were not preserved");
    }

    fixture.Write(std::vector<std::uint8_t>(8191, 0));
    bool rejected = false;
    try { maggie_stream::LoadDdsTexturePayload(fixture.path, 0, pattern); }
    catch (const std::runtime_error &) { rejected = true; }
    Require(rejected, "Truncated top-level DDS data was accepted");
}
}

int main()
{
    try {
        CheckPatterns();
        CheckNewPatterns();
        CheckDdsMips();
        std::cout << "Passed: " << static_cast<unsigned int>(MaggieProceduralTexturePattern::Count) * 6U
                  << " pattern/size combinations, new pattern properties and export, stripe spacing, UV palette, and DDS mip regressions.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "Texture tests failed: " << error.what() << '\n';
        return 1;
    }
}
