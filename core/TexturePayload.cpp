#include "TexturePayload.h"
#include "ProceduralTexture.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace maggie_stream
{
namespace
{
int TextureSizeFromWidth(std::uint32_t width)
{
    int texture_size = 0;

    if (width == 0) {
        return -1;
    }

    while (width > 1) {
        if ((width & 1U) != 0) {
            return -1;
        }
        width >>= 1;
        texture_size++;
    }

    return texture_size;
}

int ValidatedTextureSizeFromWidth(std::uint32_t width)
{
    const int texture_size = TextureSizeFromWidth(width);

    if (texture_size < kStreamMinMipTextureSize || texture_size > kStreamMaxMipTextureSize) {
        std::ostringstream message;
        message << "texture width must be a square power-of-two from 32 to 1024, got " << width;
        throw std::runtime_error(message.str());
    }

    return texture_size;
}

std::size_t Dxt1LevelSize(std::uint32_t width)
{
    return static_cast<std::size_t>((width * width) / 2U);
}

void AppendProceduralDxt1Level(
    std::vector<std::uint8_t> &data,
    MaggieProceduralTexturePattern pattern,
    std::uint32_t width)
{
    AppendDxt1RgbLevel(data, MakeProceduralRgbLevel(pattern, width), width);
}

TexturePayload MakeProceduralTexturePayload(std::uint32_t width, MaggieProceduralTexturePattern pattern)
{
    TexturePayload payload;

    payload.width = width;
    payload.texture_size = ValidatedTextureSizeFromWidth(width);
    payload.used_procedural_texture = true;
    for (int texture_size = payload.texture_size; texture_size >= kStreamMinMipTextureSize; --texture_size) {
        AppendProceduralDxt1Level(payload.data, pattern, 1U << texture_size);
    }

    return payload;
}
}

TexturePayload LoadDdsTexturePayload(
    const std::filesystem::path &texture_path,
    std::uint32_t requested_width,
    MaggieProceduralTexturePattern fallback_pattern)
{
    TexturePayload payload;
    std::ifstream file(texture_path, std::ios::binary);
    std::array<std::uint8_t, kDdsHeaderSize> header{};

    if (!file) {
        throw std::runtime_error("can't open texture DDS: " + texture_path.string());
    }

    file.read(reinterpret_cast<char *>(header.data()), static_cast<std::streamsize>(header.size()));
    if (file.gcount() != static_cast<std::streamsize>(header.size())) {
        throw std::runtime_error("can't read DDS header: " + texture_path.string());
    }

    if (
        header[0] != 'D' || header[1] != 'D' || header[2] != 'S' || header[3] != ' ' ||
        header[84] != 'D' || header[85] != 'X' || header[86] != 'T' || header[87] != '1') {
        throw std::runtime_error("texture is not a DDS DXT1 file: " + texture_path.string());
    }

    const std::uint32_t height = ReadU32LE(header.data() + 12);
    const std::uint32_t width = ReadU32LE(header.data() + 16);
    if (width != height) {
        std::ostringstream message;
        message
            << "texture must be square DXT1, got " << width << "x" << height;
        throw std::runtime_error(message.str());
    }
    if (requested_width != 0 && width != requested_width) {
        std::ostringstream message;
        message
            << "texture size override requested " << requested_width << "x" << requested_width
            << ", but DDS is " << width << "x" << height;
        throw std::runtime_error(message.str());
    }

    const std::vector<std::uint8_t> source_data{
        std::istreambuf_iterator<char>(file),
        std::istreambuf_iterator<char>()};

    std::size_t source_offset = 0;
    payload.width = width;
    payload.texture_size = ValidatedTextureSizeFromWidth(width);
    payload.used_dds_texture = true;

    for (int texture_size = payload.texture_size; texture_size >= kStreamMinMipTextureSize; --texture_size) {
        const std::uint32_t mip_width = 1U << texture_size;
        const std::size_t level_size = Dxt1LevelSize(mip_width);

        if (!payload.added_procedural_mip_fallback &&
            source_offset <= source_data.size() && source_data.size() - source_offset >= level_size) {
            payload.data.insert(
                payload.data.end(),
                source_data.begin() + static_cast<std::ptrdiff_t>(source_offset),
                source_data.begin() + static_cast<std::ptrdiff_t>(source_offset + level_size));
            source_offset += level_size;
            continue;
        }

        if (texture_size == payload.texture_size) {
            throw std::runtime_error("DDS is missing top-level DXT1 data: " + texture_path.string());
        }

        // After an incomplete mip, remaining bytes belong to that mip, not a smaller one.
        AppendProceduralDxt1Level(payload.data, fallback_pattern, mip_width);
        payload.added_procedural_mip_fallback = true;
    }

    return payload;
}

TexturePayload BuildTexturePayload(
    const MaggieStreamConvertOptions &options,
    const KeyFrameModel &model)
{
    std::filesystem::path texture_path = options.texture_path;

    (void)model;

    if (texture_path.empty()) {
        const std::uint32_t texture_width =
            options.texture_width != 0 ? options.texture_width : kDefaultStreamTextureWidth;
        return MakeProceduralTexturePayload(texture_width, options.fallback_pattern);
    }

    return LoadDdsTexturePayload(texture_path, options.texture_width, options.fallback_pattern);
}

void AppendTexturePayload(std::vector<std::uint8_t> &data, const TexturePayload &payload)
{
    WriteU32BE(data, payload.width);
    WriteU32BE(data, payload.width);
    WriteU32BE(data, kStreamTextureFormatDxt1);
    data.insert(data.end(), payload.data.begin(), payload.data.end());
}
}
