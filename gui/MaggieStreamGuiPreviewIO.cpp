#include "MaggieStreamGuiPreviewIO.h"

#include "core/MaggieStreamConverter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace maggie_gui
{
namespace
{
std::uint32_t ReadU32LE(const std::array<unsigned char, 128> &data, std::size_t offset)
{
    return
        static_cast<std::uint32_t>(data[offset + 0]) |
        (static_cast<std::uint32_t>(data[offset + 1]) << 8) |
        (static_cast<std::uint32_t>(data[offset + 2]) << 16) |
        (static_cast<std::uint32_t>(data[offset + 3]) << 24);
}

std::uint64_t Dxt1MipByteSize(std::uint32_t width, std::uint32_t height)
{
    const std::uint64_t blocks_w = std::max<std::uint32_t>(1, (width + 3U) / 4U);
    const std::uint64_t blocks_h = std::max<std::uint32_t>(1, (height + 3U) / 4U);
    return blocks_w * blocks_h * 8ULL;
}

std::uint32_t CountAvailableDxt1MipLevels(
    std::uint32_t width,
    std::uint32_t height,
    std::uint64_t payload_bytes)
{
    std::uint32_t levels = 0;

    while (width > 0 && height > 0) {
        const std::uint64_t level_size = Dxt1MipByteSize(width, height);
        if (payload_bytes < level_size) {
            break;
        }

        payload_bytes -= level_size;
        levels++;

        if (width == 1 && height == 1) {
            break;
        }
        width = std::max<std::uint32_t>(1, width / 2U);
        height = std::max<std::uint32_t>(1, height / 2U);
    }

    return levels;
}

int TextureChoiceIndexFromExponentForIo(int exponent)
{
    for (std::size_t i = 0; i < kTextureSizeChoices.size(); ++i) {
        if (kTextureSizeChoices[i].exponent == exponent) {
            return static_cast<int>(i);
        }
    }
    return 4;
}

std::string TextureSizeLabelFromExponent(int exponent)
{
    const int index = TextureChoiceIndexFromExponentForIo(exponent);
    return kTextureSizeChoices[static_cast<std::size_t>(index)].label;
}

void DecodeRgb565(std::uint16_t value, unsigned char out[4])
{
    const unsigned char r = static_cast<unsigned char>(((value >> 11) & 0x1f) * 255 / 31);
    const unsigned char g = static_cast<unsigned char>(((value >> 5) & 0x3f) * 255 / 63);
    const unsigned char b = static_cast<unsigned char>((value & 0x1f) * 255 / 31);

    out[0] = r;
    out[1] = g;
    out[2] = b;
    out[3] = 255;
}

void DecodeDxt1TopLevelBlocks(
    std::uint32_t width,
    std::uint32_t height,
    const unsigned char *blocks,
    std::size_t block_bytes,
    std::vector<unsigned char> &rgba)
{
    const std::uint32_t blocks_w = std::max<std::uint32_t>(1, (width + 3U) / 4U);
    const std::uint32_t blocks_h = std::max<std::uint32_t>(1, (height + 3U) / 4U);
    const std::size_t expected_bytes = static_cast<std::size_t>(blocks_w) * blocks_h * 8U;

    if (block_bytes < expected_bytes) {
        throw std::runtime_error("DXT1 payload is missing top-level texture data");
    }

    rgba.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U, 255);

    for (std::uint32_t block_y = 0; block_y < blocks_h; ++block_y) {
        for (std::uint32_t block_x = 0; block_x < blocks_w; ++block_x) {
            const std::size_t offset = (static_cast<std::size_t>(block_y) * blocks_w + block_x) * 8U;
            const unsigned char *block = blocks + offset;
            const auto colour0 = static_cast<std::uint16_t>(block[0] | (block[1] << 8));
            const auto colour1 = static_cast<std::uint16_t>(block[2] | (block[3] << 8));
            unsigned char colours[4][4] = {};

            DecodeRgb565(colour0, colours[0]);
            DecodeRgb565(colour1, colours[1]);
            if (colour0 > colour1) {
                for (int c = 0; c < 3; ++c) {
                    colours[2][c] = static_cast<unsigned char>((2 * colours[0][c] + colours[1][c]) / 3);
                    colours[3][c] = static_cast<unsigned char>((colours[0][c] + 2 * colours[1][c]) / 3);
                }
                colours[2][3] = 255;
                colours[3][3] = 255;
            } else {
                for (int c = 0; c < 3; ++c) {
                    colours[2][c] = static_cast<unsigned char>((colours[0][c] + colours[1][c]) / 2);
                    colours[3][c] = 0;
                }
                colours[2][3] = 255;
                colours[3][3] = 0;
            }

            const std::uint32_t indices =
                static_cast<std::uint32_t>(block[4]) |
                (static_cast<std::uint32_t>(block[5]) << 8) |
                (static_cast<std::uint32_t>(block[6]) << 16) |
                (static_cast<std::uint32_t>(block[7]) << 24);

            for (std::uint32_t y = 0; y < 4; ++y) {
                for (std::uint32_t x = 0; x < 4; ++x) {
                    const std::uint32_t dst_x = block_x * 4U + x;
                    const std::uint32_t dst_y = block_y * 4U + y;
                    if (dst_x >= width || dst_y >= height) {
                        continue;
                    }

                    const std::uint32_t colour_index = (indices >> (2U * (y * 4U + x))) & 0x3U;
                    const std::size_t dst = (static_cast<std::size_t>(dst_y) * width + dst_x) * 4U;
                    rgba[dst + 0] = colours[colour_index][0];
                    rgba[dst + 1] = colours[colour_index][1];
                    rgba[dst + 2] = colours[colour_index][2];
                    rgba[dst + 3] = colours[colour_index][3];
                }
            }
        }
    }
}

void RequireMptBytes(
    const std::vector<unsigned char> &data,
    std::size_t offset,
    std::size_t count,
    const char *label)
{
    if (offset > data.size() || data.size() - offset < count) {
        throw std::runtime_error(std::string("MPT is truncated while reading ") + label);
    }
}

std::uint16_t ReadU16BE(const std::vector<unsigned char> &data, std::size_t &offset, const char *label)
{
    RequireMptBytes(data, offset, 2, label);
    const std::uint16_t value =
        static_cast<std::uint16_t>((static_cast<std::uint16_t>(data[offset]) << 8) |
                                   static_cast<std::uint16_t>(data[offset + 1]));
    offset += 2;
    return value;
}

std::uint32_t ReadU32BE(const std::vector<unsigned char> &data, std::size_t &offset, const char *label)
{
    RequireMptBytes(data, offset, 4, label);
    const std::uint32_t value =
        (static_cast<std::uint32_t>(data[offset + 0]) << 24) |
        (static_cast<std::uint32_t>(data[offset + 1]) << 16) |
        (static_cast<std::uint32_t>(data[offset + 2]) << 8) |
        static_cast<std::uint32_t>(data[offset + 3]);
    offset += 4;
    return value;
}

std::uint32_t ReadU32BEUnchecked(const unsigned char *data)
{
    return
        (static_cast<std::uint32_t>(data[0]) << 24) |
        (static_cast<std::uint32_t>(data[1]) << 16) |
        (static_cast<std::uint32_t>(data[2]) << 8) |
        static_cast<std::uint32_t>(data[3]);
}

bool LooksLikeMptPreviewTextureHeader(const std::vector<unsigned char> &data, std::size_t offset)
{
    if (offset > data.size() || data.size() - offset < 12U) {
        return false;
    }

    const std::uint32_t width = ReadU32BEUnchecked(data.data() + offset);
    const std::uint32_t height = ReadU32BEUnchecked(data.data() + offset + 4);
    const std::uint32_t format = ReadU32BEUnchecked(data.data() + offset + 8);
    if (format != 4 || width == 0 || height == 0 || width != height) {
        return false;
    }

    const int exponent = TextureExponentFromWidth(width);
    if (exponent < 5 || exponent > 10) {
        return false;
    }

    const std::uint64_t top_level_bytes = Dxt1MipByteSize(width, height);
    return top_level_bytes <= static_cast<std::uint64_t>(data.size() - offset - 12U);
}

float ReadFloatBE(const std::vector<unsigned char> &data, std::size_t &offset, const char *label)
{
    const std::uint32_t bits = ReadU32BE(data, offset, label);
    float value = 0.0f;
    static_assert(sizeof(value) == sizeof(bits), "float must be 32-bit");
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

Vec3 ReadVec3fBE(const std::vector<unsigned char> &data, std::size_t &offset, const char *label)
{
    return {
        ReadFloatBE(data, offset, label),
        ReadFloatBE(data, offset, label),
        ReadFloatBE(data, offset, label),
    };
}

Vec2 ReadVec2fBE(const std::vector<unsigned char> &data, std::size_t &offset, const char *label)
{
    return {
        ReadFloatBE(data, offset, label),
        ReadFloatBE(data, offset, label),
    };
}

Vec3 ReadVec3bNormal(const std::vector<unsigned char> &data, std::size_t &offset)
{
    RequireMptBytes(data, offset, 3, "packed normal");
    const auto x = static_cast<std::int8_t>(data[offset++]);
    const auto y = static_cast<std::int8_t>(data[offset++]);
    const auto z = static_cast<std::int8_t>(data[offset++]);
    return NormalizeOrFallback({
        static_cast<float>(x) / 127.0f,
        static_cast<float>(y) / 127.0f,
        static_cast<float>(z) / 127.0f,
    });
}

bool ParseMptPreviewTexture(
    const std::vector<unsigned char> &data,
    std::size_t &offset,
    MptPreviewModel &model)
{
    model.texture_width = 0;
    model.texture_height = 0;
    model.texture_format = 0;
    model.texture_mips.clear();

    if (offset > data.size() || data.size() - offset < 12U) {
        return false;
    }

    model.texture_width = ReadU32BE(data, offset, "texture width");
    model.texture_height = ReadU32BE(data, offset, "texture height");
    model.texture_format = ReadU32BE(data, offset, "texture format");

    if (model.texture_format != 4 || model.texture_width == 0 || model.texture_height == 0) {
        return true;
    }

    std::uint32_t mip_width = model.texture_width;
    std::uint32_t mip_height = model.texture_height;
    bool first_level = true;
    while (mip_width > 0 && mip_height > 0) {
        const std::uint64_t level_size_u64 = Dxt1MipByteSize(mip_width, mip_height);
        if (level_size_u64 > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
            throw std::runtime_error("MPT embedded texture is too large for preview");
        }
        const std::size_t level_size = static_cast<std::size_t>(level_size_u64);
        if (offset > data.size() || data.size() - offset < level_size) {
            if (first_level) {
                throw std::runtime_error("MPT embedded texture is missing top-level DXT1 data");
            }
            break;
        }

        PreviewTextureMip mip;
        mip.width = mip_width;
        mip.height = mip_height;
        DecodeDxt1TopLevelBlocks(
            mip_width,
            mip_height,
            data.data() + offset,
            level_size,
            mip.rgba);
        model.texture_mips.push_back(std::move(mip));
        offset += level_size;
        first_level = false;

        if (mip_width == 32U && mip_height == 32U) {
            break;
        }
        if (mip_width == 1U && mip_height == 1U) {
            break;
        }
        mip_width = std::max<std::uint32_t>(1U, mip_width / 2U);
        mip_height = std::max<std::uint32_t>(1U, mip_height / 2U);
    }

    return true;
}
}

int TextureExponentFromWidth(std::uint32_t width)
{
    int exponent = 0;

    if (width == 0) {
        return -1;
    }
    while (width > 1) {
        if ((width & 1U) != 0) {
            return -1;
        }
        width >>= 1;
        exponent++;
    }

    return exponent;
}

std::string BuildTextureInfoLabel(
    const std::filesystem::path &texture_path,
    int texture_size,
    MaggieProceduralTexturePattern fallback_pattern)
{
    if (texture_path.empty()) {
        return
            "No external .DDS selected.\n"
            "Preview texture: " + std::string(ProceduralPatternName(fallback_pattern)) +
            ", " + TextureSizeLabelFromExponent(texture_size);
    }

    std::ifstream file(texture_path, std::ios::binary);
    std::array<unsigned char, 128> header{};
    std::error_code error;
    const std::uint64_t file_size = std::filesystem::file_size(texture_path, error);

    if (!file) {
        return ".DDS info: can't open texture file.";
    }

    file.read(reinterpret_cast<char *>(header.data()), static_cast<std::streamsize>(header.size()));
    if (file.gcount() != static_cast<std::streamsize>(header.size())) {
        return ".DDS info: file is too small for a DDS header.";
    }
    if (header[0] != 'D' || header[1] != 'D' || header[2] != 'S' || header[3] != ' ') {
        return ".DDS info: not a DDS file.";
    }

    const std::uint32_t height = ReadU32LE(header, 12);
    const std::uint32_t width = ReadU32LE(header, 16);
    const std::uint32_t declared_mips = std::max<std::uint32_t>(1, ReadU32LE(header, 28));
    const std::string fourcc{
        static_cast<char>(header[84]),
        static_cast<char>(header[85]),
        static_cast<char>(header[86]),
        static_cast<char>(header[87]),
    };
    const std::uint64_t payload_bytes = (!error && file_size > 128) ? file_size - 128 : 0;
    const bool is_dxt1 = fourcc == "DXT1";
    const std::uint32_t available_mips = is_dxt1
        ? CountAvailableDxt1MipLevels(width, height, payload_bytes)
        : 0;
    const int exponent = width == height ? TextureExponentFromWidth(width) : -1;
    const std::uint32_t stream_mips_needed = exponent >= 5 ? static_cast<std::uint32_t>(exponent - 5 + 1) : 0;

    std::ostringstream info;
    info << "Selected .DDS: " << texture_path.filename().string() << "\n";
    info << "Size: " << width << "x" << height << ", " << fourcc << "\n";
    info << "Mips: " << available_mips << " in file, " << declared_mips << " declared";

    if (exponent >= 5 && exponent <= 10 && is_dxt1) {
        info << "\nMaggie size: " << exponent << " - " << width << "x" << height;
        if (available_mips >= stream_mips_needed) {
            info << "\nStream mips: complete to 32x32";
        } else {
            info << "\nStream mips: missing lower levels; procedural fallback will fill them";
        }
    } else {
        info << "\nExpected: square power-of-two DXT1 from 32x32 to 1024x1024";
    }

    return info.str();
}

bool LoadDdsDxt1MipLevels(
    const std::filesystem::path &texture_path,
    std::vector<PreviewTextureMip> &mips,
    std::string &error_message)
{
    std::ifstream file(texture_path, std::ios::binary);
    std::array<unsigned char, 128> header{};
    mips.clear();

    if (!file) {
        error_message = "can't open DDS preview texture";
        return false;
    }

    file.read(reinterpret_cast<char *>(header.data()), static_cast<std::streamsize>(header.size()));
    if (file.gcount() != static_cast<std::streamsize>(header.size())) {
        error_message = "DDS preview texture is missing its header";
        return false;
    }
    if (header[0] != 'D' || header[1] != 'D' || header[2] != 'S' || header[3] != ' ') {
        error_message = "preview texture is not a .DDS file";
        return false;
    }
    if (header[84] != 'D' || header[85] != 'X' || header[86] != 'T' || header[87] != '1') {
        error_message = "preview supports DXT1 .DDS textures";
        return false;
    }

    std::uint32_t height = ReadU32LE(header, 12);
    std::uint32_t width = ReadU32LE(header, 16);
    if (width == 0 || height == 0 || width > 8192 || height > 8192) {
        error_message = "DDS preview texture has invalid dimensions";
        return false;
    }

    const std::vector<unsigned char> source_data{
        std::istreambuf_iterator<char>(file),
        std::istreambuf_iterator<char>()};

    std::size_t source_offset = 0;
    bool first_level = true;
    while (width > 0 && height > 0) {
        const std::uint64_t level_size_u64 = Dxt1MipByteSize(width, height);
        if (level_size_u64 > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error_message = "DDS preview texture is too large";
            return false;
        }
        const std::size_t level_size = static_cast<std::size_t>(level_size_u64);
        if (source_offset > source_data.size() || source_data.size() - source_offset < level_size) {
            if (first_level) {
                error_message = "DDS preview texture is missing top-level DXT1 data";
                return false;
            }
            break;
        }

        PreviewTextureMip mip;
        mip.width = width;
        mip.height = height;
        DecodeDxt1TopLevelBlocks(
            width,
            height,
            source_data.data() + source_offset,
            level_size,
            mip.rgba);
        mips.push_back(std::move(mip));
        source_offset += level_size;
        first_level = false;

        if (width == 32U && height == 32U) {
            break;
        }
        if (width == 1U && height == 1U) {
            break;
        }
        width = std::max<std::uint32_t>(1U, width / 2U);
        height = std::max<std::uint32_t>(1U, height / 2U);
    }

    if (mips.empty()) {
        error_message = "DDS preview texture has no usable mip levels";
        return false;
    }

    error_message.clear();
    return true;
}

bool PatchMptTimePerFrameField(
    const std::filesystem::path &filename,
    std::uint32_t time_per_frame,
    std::string &error_message)
{
    if (time_per_frame == 0) {
        error_message = "Ticks/frame must be greater than zero.";
        return false;
    }

    std::fstream file(filename, std::ios::in | std::ios::out | std::ios::binary);
    if (!file) {
        error_message = "Can't open MPT file for patching: " + filename.string();
        return false;
    }

    std::array<unsigned char, 16> header{};
    file.read(reinterpret_cast<char *>(header.data()), static_cast<std::streamsize>(header.size()));
    const std::streamsize header_bytes = file.gcount();
    if (header_bytes < 8) {
        error_message = "MPT file is too small to patch: " + filename.string();
        return false;
    }
    if (header[0] != 'M' || header[1] != 'R' || header[2] != 'P' || header[3] != 'H') {
        error_message = "Loaded file is not an MRPH MPT: " + filename.string();
        return false;
    }

    const std::uint32_t version_or_time_per_frame = ReadU32BEUnchecked(header.data() + 4);
    std::streamoff time_per_frame_offset = 4;
    if (MaggieStreamMptVersionLooksValid(version_or_time_per_frame)) {
        if (header_bytes < 12) {
            error_message = "MPT file is too small to patch: " + filename.string();
            return false;
        }
        const std::uint32_t min_player_or_time_per_frame = ReadU32BEUnchecked(header.data() + 8);
        if (MaggieStreamMptVersionLooksValid(min_player_or_time_per_frame)) {
            if (header_bytes < 16) {
                error_message = "MPT file is too small to patch: " + filename.string();
                return false;
            }
            if (!MaggieStreamMptPlayerSupports(min_player_or_time_per_frame)) {
                error_message =
                    ".MPT requires player version " +
                    MaggieStreamMptVersionString(min_player_or_time_per_frame) +
                    ", current player is " +
                    MaggieStreamMptVersionString(MaggieStreamMptPlayerVersion());
                return false;
            }
            time_per_frame_offset = 12;
        } else {
            if (!MaggieStreamMptPlayerSupports(version_or_time_per_frame)) {
                error_message =
                    ".MPT requires player version " +
                    MaggieStreamMptVersionString(version_or_time_per_frame) +
                    ", current player is " +
                    MaggieStreamMptVersionString(MaggieStreamMptPlayerVersion());
                return false;
            }
            time_per_frame_offset = 8;
        }
    }

    const char encoded[4] = {
        static_cast<char>((time_per_frame >> 24) & 0xffU),
        static_cast<char>((time_per_frame >> 16) & 0xffU),
        static_cast<char>((time_per_frame >> 8) & 0xffU),
        static_cast<char>(time_per_frame & 0xffU)};

    file.clear();
    file.seekp(time_per_frame_offset, std::ios::beg);
    file.write(encoded, static_cast<std::streamsize>(sizeof(encoded)));
    file.flush();
    if (!file) {
        error_message = "Failed while writing ticks/frame to MPT: " + filename.string();
        return false;
    }

    error_message.clear();
    return true;
}

ObjMesh BuildMptFrameMesh(const MptPreviewModel &model, std::size_t frame_index)
{
    if (!model.loaded || frame_index >= model.frame_count) {
        throw std::runtime_error("invalid MPT preview frame");
    }

    ObjMesh mesh;
    std::vector<PreviewVertex> vertices(model.vertex_count);
    const std::size_t frame_offset = frame_index * static_cast<std::size_t>(model.vertex_count);

    for (std::size_t vertex_index = 0; vertex_index < vertices.size(); ++vertex_index) {
        PreviewVertex vertex;
        vertex.pos = Add(model.vertices[vertex_index].pos, model.frame_diffs[frame_offset + vertex_index]);
        if (!IsFinite(vertex.pos)) {
            throw std::runtime_error("MPT frame contains a non-finite vertex position");
        }
        vertex.normal = NormalizeOrFallback(model.frame_normals[frame_offset + vertex_index]);
        vertex.uv = model.vertices[vertex_index].uv;
        vertex.source_pos = static_cast<int>(vertex_index);
        vertices[vertex_index] = vertex;

        if (vertex_index == 0) {
            mesh.bounds_min = vertex.pos;
            mesh.bounds_max = vertex.pos;
        } else {
            ExpandAabb(mesh.bounds_min, mesh.bounds_max, vertex.pos);
        }
    }

    for (std::size_t index = 0; index + 2 < model.indices.size(); index += 3) {
        const std::uint16_t a = model.indices[index + 0];
        const std::uint16_t b = model.indices[index + 1];
        const std::uint16_t c = model.indices[index + 2];
        if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size()) {
            throw std::runtime_error("MPT index is out of range");
        }

        PreviewTriangle triangle;
        triangle.v[0] = vertices[a];
        triangle.v[1] = vertices[b];
        triangle.v[2] = vertices[c];
        triangle.normal = NormalizeOrFallback(Cross(
            Sub(triangle.v[1].pos, triangle.v[0].pos),
            Sub(triangle.v[2].pos, triangle.v[0].pos)));
        mesh.triangles.push_back(triangle);
    }

    mesh.center = {
        (mesh.bounds_min.x + mesh.bounds_max.x) * 0.5f,
        (mesh.bounds_min.y + mesh.bounds_max.y) * 0.5f,
        (mesh.bounds_min.z + mesh.bounds_max.z) * 0.5f,
    };
    const Vec3 size = Sub(mesh.bounds_max, mesh.bounds_min);
    mesh.radius = std::sqrt(std::max(LengthSq(size), 0.0001f)) * 0.5f;
    if (!IsFinite(mesh.center) || !IsFinite(mesh.radius) || mesh.radius <= 0.0f) {
        mesh.center = {};
        mesh.radius = 1.0f;
    }
    if (model.has_stable_bounds) {
        mesh.center = model.stable_center;
        mesh.radius = model.stable_radius;
    }
    mesh.has_uvs = true;

    return mesh;
}

std::string BuildMptPreviewInfoLabel(const MptPreviewModel &model)
{
    std::ostringstream info;
    const std::string min_player_label = model.has_min_player_version
        ? MaggieStreamMptVersionString(model.min_player_version)
        : (model.has_format_version
            ? MaggieStreamMptVersionString(model.format_version) + " (implicit)"
            : std::string("legacy"));
    info
        << "Format version: "
        << (model.has_format_version ? MaggieStreamMptVersionString(model.format_version) : std::string("legacy"))
        << "\n"
        << "Min player: " << min_player_label << "\n"
        << "Current player: " << MaggieStreamMptVersionString(MaggieStreamMptPlayerVersion()) << "\n";
    info
        << "Frames: " << model.frame_count << ", "
        << model.vertex_count << " vertices, "
        << model.index_count << " indices\n"
        << "Ticks/frame: " << model.time_per_frame;
    if (model.has_stable_bounds) {
        info << "\nPreview bounds radius: " << model.stable_radius;
    }
    if (model.texture_width != 0 && model.texture_height != 0) {
        info
            << "\nEmbedded texture: " << model.texture_width << "x" << model.texture_height
            << ", format " << model.texture_format;
        if (!model.texture_mips.empty()) {
            info << "\nEmbedded preview mips: " << model.texture_mips.size();
        }
    } else {
        info << "\nEmbedded texture: none";
    }

    return info.str();
}

bool LoadMptPreviewModel(
    const std::filesystem::path &filename,
    MptPreviewModel &model,
    std::string &error_message)
{
    try {
        std::ifstream file(filename, std::ios::binary | std::ios::ate);
        if (!file) {
            throw std::runtime_error("can't open MPT file: " + filename.string());
        }

        const std::streamoff file_size = file.tellg();
        if (file_size <= 0) {
            throw std::runtime_error("MPT file is empty: " + filename.string());
        }

        std::vector<unsigned char> data(static_cast<std::size_t>(file_size));
        file.seekg(0, std::ios::beg);
        file.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!file) {
            throw std::runtime_error("failed while reading MPT file: " + filename.string());
        }

        std::size_t offset = 0;
        RequireMptBytes(data, offset, 4, "MPT magic");
        if (data[0] != 'M' || data[1] != 'R' || data[2] != 'P' || data[3] != 'H') {
            throw std::runtime_error("MPT file does not start with MRPH: " + filename.string());
        }
        offset += 4;

        MptPreviewModel parsed;
        parsed.loaded = true;
        parsed.path = filename;
        const std::uint32_t version_or_time_per_frame = ReadU32BE(data, offset, "format version or time per frame");
        if (MaggieStreamMptVersionLooksValid(version_or_time_per_frame)) {
            parsed.has_format_version = true;
            parsed.format_version = version_or_time_per_frame;
            const std::uint32_t min_player_or_time_per_frame =
                ReadU32BE(data, offset, "minimum player version or time per frame");
            if (MaggieStreamMptVersionLooksValid(min_player_or_time_per_frame)) {
                parsed.has_min_player_version = true;
                parsed.min_player_version = min_player_or_time_per_frame;
                if (!MaggieStreamMptPlayerSupports(parsed.min_player_version)) {
                    throw std::runtime_error(
                        "Minimum player version mismatch: this .MPT requires player version " +
                        MaggieStreamMptVersionString(parsed.min_player_version) +
                        ", but this build supports player version " +
                        MaggieStreamMptVersionString(MaggieStreamMptPlayerVersion()) +
                        ".");
                }
                parsed.time_per_frame = ReadU32BE(data, offset, "time per frame");
            } else {
                if (!MaggieStreamMptPlayerSupports(parsed.format_version)) {
                    throw std::runtime_error(
                        "Minimum player version mismatch: this .MPT requires player version " +
                        MaggieStreamMptVersionString(parsed.format_version) +
                        ", but this build supports player version " +
                        MaggieStreamMptVersionString(MaggieStreamMptPlayerVersion()) +
                        ".");
                }
                parsed.time_per_frame = min_player_or_time_per_frame;
            }
        } else {
            parsed.time_per_frame = version_or_time_per_frame;
        }
        parsed.frame_count = ReadU32BE(data, offset, "frame count");
        parsed.vertex_count = ReadU32BE(data, offset, "vertex count");
        parsed.index_count = ReadU32BE(data, offset, "index count");
        (void)ReadVec3fBE(data, offset, "morph bounds size");
        (void)ReadVec3fBE(data, offset, "morph bounds min");

        if (parsed.time_per_frame == 0 || parsed.frame_count == 0 || parsed.vertex_count == 0 || parsed.index_count < 3) {
            throw std::runtime_error("MPT has invalid stream counts");
        }
        if ((parsed.index_count % 3U) != 0) {
            throw std::runtime_error("MPT index count is not triangle-aligned");
        }
        if (parsed.vertex_count > 0xffffU || parsed.index_count > 0xffffU) {
            throw std::runtime_error("MPT stream counts exceed preview limits");
        }

        const std::uint64_t frame_vertex_count64 =
            static_cast<std::uint64_t>(parsed.frame_count) * static_cast<std::uint64_t>(parsed.vertex_count);
        if (frame_vertex_count64 > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
            throw std::runtime_error("MPT stream is too large for this preview build");
        }
        const std::size_t frame_vertex_count = static_cast<std::size_t>(frame_vertex_count64);

        parsed.vertices.resize(parsed.vertex_count);
        for (auto &vertex : parsed.vertices) {
            vertex.pos = ReadVec3fBE(data, offset, "base vertex position");
            vertex.uv = ReadVec2fBE(data, offset, "base vertex uv");
            vertex.uv.y = 1.0f - vertex.uv.y;
        }

        parsed.indices.resize(parsed.index_count);
        for (auto &index : parsed.indices) {
            index = ReadU16BE(data, offset, "index buffer");
            if (index >= parsed.vertex_count) {
                throw std::runtime_error("MPT index references a missing vertex");
            }
        }

        parsed.frame_diffs.resize(frame_vertex_count);
        parsed.frame_normals.resize(frame_vertex_count);
        for (std::uint32_t frame_index = 0; frame_index < parsed.frame_count; ++frame_index) {
            const std::size_t frame_offset =
                static_cast<std::size_t>(frame_index) * static_cast<std::size_t>(parsed.vertex_count);

            for (std::uint32_t vertex_index = 0; vertex_index < parsed.vertex_count; ++vertex_index) {
                parsed.frame_diffs[frame_offset + vertex_index] =
                    ReadVec3fBE(data, offset, "frame position delta");
            }
            for (std::uint32_t vertex_index = 0; vertex_index < parsed.vertex_count; ++vertex_index) {
                parsed.frame_normals[frame_offset + vertex_index] = ReadVec3bNormal(data, offset);
            }
        }

        bool stable_bounds_started = false;
        for (std::uint32_t frame_index = 0; frame_index < parsed.frame_count; ++frame_index) {
            const std::size_t frame_offset =
                static_cast<std::size_t>(frame_index) * static_cast<std::size_t>(parsed.vertex_count);

            for (std::uint32_t vertex_index = 0; vertex_index < parsed.vertex_count; ++vertex_index) {
                const Vec3 pos = Add(
                    parsed.vertices[vertex_index].pos,
                    parsed.frame_diffs[frame_offset + vertex_index]);
                if (!IsFinite(pos)) {
                    throw std::runtime_error("MPT contains a non-finite vertex position");
                }

                if (!stable_bounds_started) {
                    parsed.stable_bounds_min = pos;
                    parsed.stable_bounds_max = pos;
                    stable_bounds_started = true;
                } else {
                    ExpandAabb(parsed.stable_bounds_min, parsed.stable_bounds_max, pos);
                }
            }
        }
        if (stable_bounds_started) {
            parsed.stable_center = {
                (parsed.stable_bounds_min.x + parsed.stable_bounds_max.x) * 0.5f,
                (parsed.stable_bounds_min.y + parsed.stable_bounds_max.y) * 0.5f,
                (parsed.stable_bounds_min.z + parsed.stable_bounds_max.z) * 0.5f,
            };
            const Vec3 stable_size = Sub(parsed.stable_bounds_max, parsed.stable_bounds_min);
            parsed.stable_radius = std::sqrt(std::max(LengthSq(stable_size), 0.0001f)) * 0.5f;
            if (!IsFinite(parsed.stable_center) || !IsFinite(parsed.stable_radius) || parsed.stable_radius <= 0.0f) {
                parsed.stable_center = {};
                parsed.stable_radius = 1.0f;
            }
            parsed.has_stable_bounds = true;
        }

        std::size_t texture_offset = offset;
        if (!LooksLikeMptPreviewTextureHeader(data, texture_offset)) {
            const std::array<std::ptrdiff_t, 2> alternate_offsets = {-4, 4};
            for (const std::ptrdiff_t delta : alternate_offsets) {
                if (delta < 0 && texture_offset < static_cast<std::size_t>(-delta)) {
                    continue;
                }
                const std::size_t candidate = static_cast<std::size_t>(
                    static_cast<std::ptrdiff_t>(texture_offset) + delta);
                if (LooksLikeMptPreviewTextureHeader(data, candidate)) {
                    texture_offset = candidate;
                    break;
                }
            }
        }

        parsed.texture_file_offset = static_cast<std::uint64_t>(texture_offset);
        if (LooksLikeMptPreviewTextureHeader(data, texture_offset)) {
            offset = texture_offset;
            (void)ParseMptPreviewTexture(data, offset, parsed);
        }

        parsed.info = BuildMptPreviewInfoLabel(parsed);

        model = std::move(parsed);
        error_message.clear();
        return true;
    } catch (const std::exception &error) {
        model = {};
        error_message = error.what();
        return false;
    }
}

bool ReloadMptPreviewTexture(MptPreviewModel &model, std::string &error_message)
{
    try {
        if (!model.loaded || model.path.empty()) {
            throw std::runtime_error("no MPT is loaded");
        }

        std::ifstream file(model.path, std::ios::binary | std::ios::ate);
        if (!file) {
            throw std::runtime_error("can't open patched MPT: " + model.path.string());
        }

        const std::streamoff end_position = file.tellg();
        if (end_position < 0) {
            throw std::runtime_error("can't determine patched MPT size: " + model.path.string());
        }
        const std::uint64_t file_size = static_cast<std::uint64_t>(end_position);
        if (model.texture_file_offset > file_size || file_size - model.texture_file_offset < 12U) {
            throw std::runtime_error("patched MPT is missing its texture section");
        }
        if (model.texture_file_offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
            throw std::runtime_error("patched MPT texture offset is too large to preview");
        }

        const std::uint64_t tail_size_u64 = file_size - model.texture_file_offset;
        if (tail_size_u64 > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
            throw std::runtime_error("patched MPT texture section is too large to preview");
        }

        std::vector<unsigned char> texture_data(static_cast<std::size_t>(tail_size_u64));
        file.seekg(static_cast<std::streamoff>(model.texture_file_offset), std::ios::beg);
        file.read(
            reinterpret_cast<char *>(texture_data.data()),
            static_cast<std::streamsize>(texture_data.size()));
        if (!file) {
            throw std::runtime_error("failed while reading patched MPT texture");
        }

        MptPreviewModel parsed_texture;
        std::size_t offset = 0;
        if (!ParseMptPreviewTexture(texture_data, offset, parsed_texture)) {
            throw std::runtime_error("patched MPT texture header is missing");
        }
        model.texture_width = parsed_texture.texture_width;
        model.texture_height = parsed_texture.texture_height;
        model.texture_format = parsed_texture.texture_format;
        model.texture_mips = std::move(parsed_texture.texture_mips);
        model.info = BuildMptPreviewInfoLabel(model);
        error_message.clear();
        return true;
    } catch (const std::exception &error) {
        error_message = error.what();
        return false;
    }
}
}
