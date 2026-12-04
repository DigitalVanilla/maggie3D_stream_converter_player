#pragma once

#include "core/MaggieStreamConverter.h"

#include "imgui.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <array>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace maggie_gui
{
inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr int kPathBufferSize = 1024;
inline constexpr int kCommandBufferSize = 4096;
inline constexpr int kPreviewCheckerMinExponent = 5;
inline constexpr int kPreviewCheckerMaxExponent = 10;
inline constexpr double kPreviewTicksPerSecond = 50.0;
inline constexpr std::array<const char *, 12> kProceduralPatternNames = {
    "Checkerboard", "UV Test Grid", "Grid", "Stripes", "Dots", "Color Bars",
    "UV Coordinates", "Labeled Checker", "Concentric Rings", "Diagonal Checker", "Brick Tiles", "Marble",
};
static_assert(kProceduralPatternNames.size() == static_cast<std::size_t>(MaggieProceduralTexturePattern::Count));

inline const char *ProceduralPatternName(MaggieProceduralTexturePattern pattern)
{
    const auto index = static_cast<std::size_t>(pattern);
    return index < kProceduralPatternNames.size() ? kProceduralPatternNames[index] : "Checkerboard";
}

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

struct PreviewVertex
{
    Vec3 pos;
    Vec3 normal;
    Vec2 uv;
    int source_pos = -1;
};

struct PreviewTriangle
{
    PreviewVertex v[3];
    Vec3 normal;
};

struct ObjMesh
{
    std::vector<PreviewTriangle> triangles;
    Vec3 bounds_min;
    Vec3 bounds_max;
    Vec3 center;
    float radius = 1.0f;
    bool has_uvs = false;
};

enum class ShadingMode
{
    Flat = 0,
    Gouraud = 1,
};

struct PreviewOptions
{
    ShadingMode shading = ShadingMode::Gouraud;
    MaggieProceduralTexturePattern fallback_pattern = MaggieProceduralTexturePattern::Checkerboard;
    bool texture_enabled = true;
    bool fallback_enabled = true;
    bool generated_texture_override = false;
    bool wireframe_enabled = true;
    bool xray_wire = false;
    bool backface_culling = false;
    ImVec4 wire_color = ImVec4(0.05f, 0.82f, 0.95f, 1.0f);
};

inline GLuint SelectPreviewTexture(const PreviewOptions &options, GLuint loaded_texture, GLuint generated_texture)
{
    if (!options.texture_enabled) return 0;
    if (loaded_texture != 0 && !options.generated_texture_override) return loaded_texture;
    return options.fallback_enabled ? generated_texture : 0;
}

struct PreviewRenderJob
{
    SDL_Window *window = nullptr;
    const ObjMesh *mesh = nullptr;
    PreviewOptions options;
    GLuint checker_texture = 0;
    GLuint dds_texture = 0;
    ImVec2 top_left;
    ImVec2 size;
    float yaw = 32.0f;
    float pitch = -18.0f;
    float distance_scale = 1.25f;
    int ui_theme = 0;
};

struct ConversionSnapshot
{
    bool running = false;
    bool done = false;
    bool ok = false;
    MaggieStreamProgress progress;
    MaggieStreamConvertStats stats;
    std::string message;
};

struct BakeProbeSnapshot
{
    bool running = false;
    bool done = false;
    bool ok = false;
    int start_frame = 1;
    int end_frame = 120;
    std::string message;
};

struct MptBaseVertex
{
    Vec3 pos;
    Vec2 uv;
};

struct PreviewTextureMip
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<unsigned char> rgba;
};

struct MptPreviewModel
{
    bool loaded = false;
    std::filesystem::path path;
    bool has_format_version = false;
    std::uint32_t format_version = 0;
    bool has_min_player_version = false;
    std::uint32_t min_player_version = 0;
    std::uint32_t time_per_frame = 2;
    std::uint32_t frame_count = 0;
    std::uint32_t vertex_count = 0;
    std::uint32_t index_count = 0;
    std::uint32_t texture_width = 0;
    std::uint32_t texture_height = 0;
    std::uint32_t texture_format = 0;
    std::uint64_t texture_file_offset = 0;
    Vec3 stable_bounds_min;
    Vec3 stable_bounds_max;
    Vec3 stable_center;
    float stable_radius = 1.0f;
    bool has_stable_bounds = false;
    std::vector<MptBaseVertex> vertices;
    std::vector<std::uint16_t> indices;
    std::vector<Vec3> frame_diffs;
    std::vector<Vec3> frame_normals;
    std::vector<PreviewTextureMip> texture_mips;
    std::string info;
};

enum class PreviewLoadKind
{
    None,
    ScanFrames,
    LoadMpt,
    ReloadFrame,
};

struct PreviewLoadResult
{
    PreviewLoadKind kind = PreviewLoadKind::None;
    bool ok = false;
    std::string status;
    std::string error;
    std::vector<std::filesystem::path> frame_files;
    std::size_t available_frame_count = 0;
    int max_frames = 0;
    int selected_frame = 0;
    ObjMesh preview_mesh;
    bool obj_sequence_has_stable_bounds = false;
    Vec3 obj_sequence_stable_center{};
    float obj_sequence_stable_radius = 1.0f;
    MptPreviewModel mpt_model;
};

struct PreviewLoadSnapshot
{
    bool running = false;
    bool done = false;
    bool indeterminate = false;
    float fraction = 0.0f;
    std::string label;
};

struct TextureSizeChoice
{
    int exponent = 9;
    const char *label = "9 - 512x512";
};

struct AxisChoice
{
    const char *value = "-Z";
    const char *forward_label = "-Z Forward";
    const char *up_label = "-Z Up";
};

struct UiThemeChoice
{
    const char *label = "Dark";
};

struct PreviewThemeColors
{
    ImVec4 background;
    ImVec4 grid;
};

inline constexpr std::array<UiThemeChoice, 3> kUiThemeChoices{{
    {"Dark"},
    {"Light"},
    {"Classic"},
}};

inline constexpr std::array<AxisChoice, 6> kAxisChoices{{
    {"X", "X Forward", "X Up"},
    {"Y", "Y Forward", "Y Up"},
    {"Z", "Z Forward", "Z Up"},
    {"-X", "-X Forward", "-X Up"},
    {"-Y", "-Y Forward", "-Y Up"},
    {"-Z", "-Z Forward", "-Z Up"},
}};

inline constexpr std::array<TextureSizeChoice, 6> kTextureSizeChoices{{
    {5, "5 - 32x32"},
    {6, "6 - 64x64"},
    {7, "7 - 128x128"},
    {8, "8 - 256x256"},
    {9, "9 - 512x512"},
    {10, "10 - 1024x1024"},
}};

inline Vec3 Add(const Vec3 &a, const Vec3 &b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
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

inline float LengthSq(const Vec3 &value)
{
    return value.x * value.x + value.y * value.y + value.z * value.z;
}

inline bool IsFinite(float value)
{
    return std::isfinite(value);
}

inline bool IsFinite(const Vec3 &value)
{
    return IsFinite(value.x) && IsFinite(value.y) && IsFinite(value.z);
}

inline Vec3 NormalizeOrFallback(const Vec3 &value)
{
    const float len_sq = LengthSq(value);
    if (len_sq <= 0.0000001f || !IsFinite(len_sq)) {
        return {0.0f, 0.0f, 1.0f};
    }

    const float inv_len = 1.0f / std::sqrt(len_sq);
    return {value.x * inv_len, value.y * inv_len, value.z * inv_len};
}

inline void AddTo(Vec3 &dst, const Vec3 &src)
{
    dst.x += src.x;
    dst.y += src.y;
    dst.z += src.z;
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
}
