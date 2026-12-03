#ifndef MAGGIE_STREAM_CONVERTER_H
#define MAGGIE_STREAM_CONVERTER_H

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

enum class MaggieProceduralTexturePattern : std::uint32_t
{
    Checkerboard = 0,
    UvTestGrid,
    Grid,
    Stripes,
    Dots,
    ColorBars,
    UvCoordinates,
    LabeledChecker,
    ConcentricRings,
    DiagonalChecker,
    BrickTiles,
    Marble,
    Count,
};

inline constexpr const char *kMaggieStreamConverterName = "Maggie Stream Converter";
inline constexpr const char *kMaggieStreamConverterVersion = "1.0.0";

std::uint32_t MaggieStreamMptFormatVersion();
std::uint32_t MaggieStreamMptMinPlayerVersion();
std::uint32_t MaggieStreamMptPlayerVersion();
bool MaggieStreamMptVersionLooksValid(std::uint32_t version);
bool MaggieStreamMptPlayerSupports(std::uint32_t min_player_version);
std::string MaggieStreamMptVersionString(std::uint32_t version);

struct MaggieStreamProgress
{
    std::uint32_t current = 0;
    std::uint32_t total = 100;
    std::string label;
};

struct MaggieStreamConvertOptions
{
    std::filesystem::path input_path;
    std::filesystem::path output_path;
    std::filesystem::path texture_path;
    std::uint32_t time_per_frame = 2;
    std::uint32_t texture_width = 0;
    std::uint32_t max_frames = 0;
    MaggieProceduralTexturePattern fallback_pattern = MaggieProceduralTexturePattern::Checkerboard;
    std::function<void(const MaggieStreamProgress &progress)> progress;
    bool verbose = true;
};

struct MaggieStreamConvertStats
{
    std::uint32_t frame_count = 0;
    std::uint32_t vertex_count = 0;
    std::uint32_t index_count = 0;
    std::uint32_t texture_width = 0;
    std::uint64_t output_bytes = 0;
    bool used_dds_texture = false;
    bool used_procedural_texture = false;
    bool added_procedural_mip_fallback = false;
};

struct MaggieStreamTexturePatchStats
{
    std::uint32_t texture_width = 0;
    std::uint64_t output_bytes = 0;
    bool added_procedural_mip_fallback = false;
};

std::filesystem::path MaggieDefaultOutputPath(const std::filesystem::path &input_path);

bool MaggieConvertStream(
    const MaggieStreamConvertOptions &options,
    MaggieStreamConvertStats &stats,
    std::string &error_message);

bool MaggiePatchStreamTexture(
    const std::filesystem::path &mpt_path,
    const std::filesystem::path &texture_path,
    MaggieStreamTexturePatchStats &stats,
    std::string &error_message,
    MaggieProceduralTexturePattern fallback_pattern = MaggieProceduralTexturePattern::Checkerboard);

#endif
