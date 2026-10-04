#ifndef MAGGIE_STREAM_CONVERTER_CORE_H
#define MAGGIE_STREAM_CONVERTER_CORE_H

#include "MaggieStreamConverter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace maggie_stream
{
inline constexpr std::uint32_t kDefaultStreamTextureWidth = 512;
inline constexpr std::uint32_t kStreamTextureFormatDxt1 = 4;
inline constexpr int kStreamMinMipTextureSize = 5;
inline constexpr int kStreamMaxMipTextureSize = 10;
inline constexpr std::size_t kMaxIndexedVertices = 0xffffU;
inline constexpr std::size_t kDdsHeaderSize = 128;
inline constexpr std::uint32_t kFallbackCheckerTilePixels = 16;

struct Vec2
{
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct IndexedVertex
{
    int pos = -1;
    int texcoord = -1;
    int normal = -1;

    bool operator<(const IndexedVertex &other) const
    {
        if (pos != other.pos) {
            return pos < other.pos;
        }
        if (texcoord != other.texcoord) {
            return texcoord < other.texcoord;
        }
        return normal < other.normal;
    }
};

struct StreamVertex
{
    Vec3 pos;
    Vec2 uv;
};

struct KeyFrameModel
{
    std::vector<std::vector<Vec3>> positions;
    std::vector<std::vector<Vec3>> normals;
    std::vector<Vec3> texcoords;
    std::vector<IndexedVertex> index_vertices;
    std::vector<std::uint32_t> indices;
};

struct TexturePayload
{
    std::vector<std::uint8_t> data;
    std::uint32_t width = 0;
    int texture_size = 0;
    bool used_dds_texture = false;
    bool used_checker_texture = false;
    bool added_checker_mip_fallback = false;
};

inline std::string ToLower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

inline bool HasWildcard(const std::string &value)
{
    return value.find('*') != std::string::npos || value.find('?') != std::string::npos;
}

inline bool WildcardMatch(std::string name, std::string pattern)
{
    constexpr std::size_t npos = std::string::npos;
    std::size_t name_index = 0;
    std::size_t pattern_index = 0;
    std::size_t star_index = npos;
    std::size_t star_name_index = 0;

    name = ToLower(std::move(name));
    pattern = ToLower(std::move(pattern));

    while (name_index < name.size()) {
        if (
            pattern_index < pattern.size() &&
            (pattern[pattern_index] == '?' || pattern[pattern_index] == name[name_index])
        ) {
            name_index++;
            pattern_index++;
        } else if (pattern_index < pattern.size() && pattern[pattern_index] == '*') {
            star_index = pattern_index++;
            star_name_index = name_index;
        } else if (star_index != npos) {
            pattern_index = star_index + 1;
            name_index = ++star_name_index;
        } else {
            return false;
        }
    }

    while (pattern_index < pattern.size() && pattern[pattern_index] == '*') {
        pattern_index++;
    }

    return pattern_index == pattern.size();
}

inline bool StartsWith(const std::string &value, const char *prefix)
{
    const std::size_t prefix_len = std::strlen(prefix);
    return value.size() >= prefix_len && value.compare(0, prefix_len, prefix) == 0;
}

inline std::string Trim(const std::string &value)
{
    const char *whitespace = " \t\r\n\f\v";
    const std::size_t first = value.find_first_not_of(whitespace);

    if (first == std::string::npos) {
        return std::string();
    }

    const std::size_t last = value.find_last_not_of(whitespace);
    return value.substr(first, last - first + 1);
}

inline Vec3 Sub(const Vec3 &a, const Vec3 &b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline Vec3 Cross(const Vec3 &a, const Vec3 &b)
{
    return {
        (a.y * b.z) - (a.z * b.y),
        (a.z * b.x) - (a.x * b.z),
        (a.x * b.y) - (a.y * b.x),
    };
}

inline void AddTo(Vec3 &dst, const Vec3 &src)
{
    dst.x += src.x;
    dst.y += src.y;
    dst.z += src.z;
}

inline float LenSq(const Vec3 &value)
{
    return (value.x * value.x) + (value.y * value.y) + (value.z * value.z);
}

inline Vec3 NormalizeOrFallback(const Vec3 &value)
{
    const float len_sq = LenSq(value);

    if (len_sq <= 0.0f) {
        return {0.0f, 0.0f, 1.0f};
    }

    const float inv_len = 1.0f / std::sqrt(len_sq);
    return {value.x * inv_len, value.y * inv_len, value.z * inv_len};
}

inline void ExpandAabb(Vec3 &bb_min, Vec3 &bb_max, const Vec3 &value)
{
    bb_min.x = std::min(bb_min.x, value.x);
    bb_min.y = std::min(bb_min.y, value.y);
    bb_min.z = std::min(bb_min.z, value.z);
    bb_max.x = std::max(bb_max.x, value.x);
    bb_max.y = std::max(bb_max.y, value.y);
    bb_max.z = std::max(bb_max.z, value.z);
}

inline void WriteByte(std::vector<std::uint8_t> &data, std::uint8_t value)
{
    data.push_back(value);
}

inline void WriteFourCC(std::vector<std::uint8_t> &data, const char *value)
{
    data.push_back(static_cast<std::uint8_t>(value[0]));
    data.push_back(static_cast<std::uint8_t>(value[1]));
    data.push_back(static_cast<std::uint8_t>(value[2]));
    data.push_back(static_cast<std::uint8_t>(value[3]));
}

inline void WriteU16BE(std::vector<std::uint8_t> &data, std::uint16_t value)
{
    data.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
    data.push_back(static_cast<std::uint8_t>(value & 0xff));
}

inline void WriteU32BE(std::vector<std::uint8_t> &data, std::uint32_t value)
{
    data.push_back(static_cast<std::uint8_t>((value >> 24) & 0xff));
    data.push_back(static_cast<std::uint8_t>((value >> 16) & 0xff));
    data.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
    data.push_back(static_cast<std::uint8_t>(value & 0xff));
}

inline void WriteFloatBE(std::vector<std::uint8_t> &data, float value)
{
    static_assert(sizeof(float) == sizeof(std::uint32_t), "float must be 32-bit");

    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    WriteU32BE(data, bits);
}

inline void WriteVec3f(std::vector<std::uint8_t> &data, const Vec3 &value)
{
    WriteFloatBE(data, value.x);
    WriteFloatBE(data, value.y);
    WriteFloatBE(data, value.z);
}

inline void WriteVec2f(std::vector<std::uint8_t> &data, const Vec2 &value)
{
    WriteFloatBE(data, value.x);
    WriteFloatBE(data, value.y);
}

inline float ClampNormal(float value)
{
    if (value < -1.0f) {
        return -1.0f;
    }
    if (value > 1.0f) {
        return 1.0f;
    }
    return value;
}

inline void WriteVec3b(std::vector<std::uint8_t> &data, const Vec3 &value)
{
    const auto write_component = [&data](float component) {
        const auto packed = static_cast<std::int8_t>(ClampNormal(component) * 127.0f);
        WriteByte(data, static_cast<std::uint8_t>(packed));
    };

    write_component(value.x);
    write_component(value.y);
    write_component(value.z);
}

inline std::uint32_t ReadU32LE(const std::uint8_t *data)
{
    return
        static_cast<std::uint32_t>(data[0]) |
        (static_cast<std::uint32_t>(data[1]) << 8) |
        (static_cast<std::uint32_t>(data[2]) << 16) |
        (static_cast<std::uint32_t>(data[3]) << 24);
}

inline std::uint32_t ReadU32BE(const std::uint8_t *data)
{
    return
        (static_cast<std::uint32_t>(data[0]) << 24) |
        (static_cast<std::uint32_t>(data[1]) << 16) |
        (static_cast<std::uint32_t>(data[2]) << 8) |
        static_cast<std::uint32_t>(data[3]);
}
}

#endif
