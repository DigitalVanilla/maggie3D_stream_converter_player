#include "MaggieStreamConverter.h"

#include "ConverterCore.h"
#include "MptLayout.h"
#include "MptStreamWriter.h"
#include "ObjSequence.h"
#include "TexturePayload.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
// Edit these three MPT version longs when the on-disk format/player contract changes.
constexpr std::uint32_t kMptFormatVersion = 0x00010000U;
constexpr std::uint32_t kMptMinPlayerVersion = 0x00010000U;
constexpr std::uint32_t kMptPlayerVersion = 0x00010000U;

void ReportProgress(
    const MaggieStreamConvertOptions &options,
    std::uint32_t current,
    const std::string &label)
{
    if (options.progress) {
        MaggieStreamProgress progress;
        progress.current = std::min<std::uint32_t>(current, 100);
        progress.total = 100;
        progress.label = label;
        options.progress(progress);
    }
}
}

std::uint32_t MaggieStreamMptFormatVersion()
{
    return kMptFormatVersion;
}

std::uint32_t MaggieStreamMptMinPlayerVersion()
{
    return kMptMinPlayerVersion;
}

std::uint32_t MaggieStreamMptPlayerVersion()
{
    return kMptPlayerVersion;
}

bool MaggieStreamMptVersionLooksValid(std::uint32_t version)
{
    return version >= 0x00010000U;
}

bool MaggieStreamMptPlayerSupports(std::uint32_t min_player_version)
{
    return min_player_version <= MaggieStreamMptPlayerVersion();
}

std::string MaggieStreamMptVersionString(std::uint32_t version)
{
    const std::uint32_t major = (version >> 16) & 0xffffU;
    const std::uint32_t minor = (version >> 8) & 0xffU;
    const std::uint32_t patch = version & 0xffU;
    return
        std::to_string(major) +
        "." +
        std::to_string(minor) +
        "." +
        std::to_string(patch);
}

std::filesystem::path MaggieDefaultOutputPath(const std::filesystem::path &input_path)
{
    std::filesystem::path normalized = input_path.lexically_normal();

    if (maggie_stream::HasWildcard(normalized.filename().string())) {
        std::filesystem::path parent_path = normalized.parent_path();
        const std::string pattern = normalized.filename().string();
        const std::size_t wildcard_index = pattern.find_first_of("*?");
        std::string output_name = pattern.substr(0, wildcard_index);

        if (output_name.empty()) {
            output_name = "stream";
        }
        output_name += ".mpt";

        if (parent_path.empty()) {
            return output_name;
        }
        return parent_path / output_name;
    }

    if (normalized.filename().empty()) {
        normalized = normalized.parent_path();
    }
    if (normalized.empty() || normalized == ".") {
        return "stream.mpt";
    }

    normalized += ".mpt";
    return normalized;
}

bool MaggieConvertStream(
    const MaggieStreamConvertOptions &options,
    MaggieStreamConvertStats &stats,
    std::string &error_message)
{
    MaggieStreamConvertStats local_stats;

    try {
        if (options.time_per_frame == 0) {
            throw std::runtime_error("time per frame must be greater than zero");
        }

        ReportProgress(options, 0, "Starting");
        maggie_stream::KeyFrameModel model = maggie_stream::LoadKeyFrameModel(options.input_path, options);
        ReportProgress(options, 100, "Building stream data");
        std::vector<std::uint8_t> data =
            maggie_stream::BuildMptStreamData(model, options.time_per_frame, local_stats);
        ReportProgress(options, 100, "Preparing texture");
        const maggie_stream::TexturePayload texture = maggie_stream::BuildTexturePayload(options, model);
        const std::filesystem::path output_path =
            options.output_path.empty() ? MaggieDefaultOutputPath(options.input_path) : options.output_path;

        ReportProgress(options, 100, "Packing texture");
        maggie_stream::AppendTexturePayload(data, texture);

        if (!output_path.parent_path().empty()) {
            std::filesystem::create_directories(output_path.parent_path());
        }

        ReportProgress(options, 100, "Writing MPT file");
        std::ofstream output(output_path, std::ios::binary);
        if (!output) {
            throw std::runtime_error("can't open output file: " + output_path.string());
        }

        output.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!output) {
            throw std::runtime_error("failed while writing output file: " + output_path.string());
        }

        local_stats.output_bytes = static_cast<std::uint64_t>(data.size());
        local_stats.used_dds_texture = texture.used_dds_texture;
        local_stats.used_procedural_texture = texture.used_procedural_texture;
        local_stats.added_procedural_mip_fallback = texture.added_procedural_mip_fallback;
        local_stats.texture_width = texture.width;

        stats = local_stats;
        error_message.clear();
        ReportProgress(options, 100, "Done");
        return true;
    } catch (const std::exception &error) {
        stats = {};
        error_message = error.what();
        return false;
    }
}

bool MaggiePatchStreamTexture(
    const std::filesystem::path &mpt_path,
    const std::filesystem::path &texture_path,
    MaggieStreamTexturePatchStats &stats,
    std::string &error_message,
    MaggieProceduralTexturePattern fallback_pattern)
{
    MaggieStreamTexturePatchStats local_stats;

    try {
        if (mpt_path.empty()) {
            throw std::runtime_error("MPT path is empty");
        }
        if (texture_path.empty()) {
            throw std::runtime_error("DDS texture path is empty");
        }

        const maggie_stream::TexturePayload texture =
            maggie_stream::LoadDdsTexturePayload(texture_path, 0, fallback_pattern);
        std::vector<std::uint8_t> texture_section;
        maggie_stream::AppendTexturePayload(texture_section, texture);

        std::fstream file(mpt_path, std::ios::in | std::ios::out | std::ios::binary);
        if (!file) {
            throw std::runtime_error("can't open MPT file for texture patching: " + mpt_path.string());
        }

        std::array<std::uint8_t, maggie_stream::kVersionedMptHeaderSize> header{};
        file.read(reinterpret_cast<char *>(header.data()), static_cast<std::streamsize>(header.size()));
        if (file.gcount() != static_cast<std::streamsize>(header.size())) {
            throw std::runtime_error("MPT file is too small to patch: " + mpt_path.string());
        }

        const std::uint64_t texture_offset = maggie_stream::MptTextureSectionOffset(header);
        file.clear();
        file.seekg(0, std::ios::end);
        const std::streamoff end_position = file.tellg();
        if (end_position < 0) {
            throw std::runtime_error("can't determine MPT file size: " + mpt_path.string());
        }

        const std::uint64_t file_size = static_cast<std::uint64_t>(end_position);
        if (texture_offset > file_size || file_size - texture_offset < 12U) {
            throw std::runtime_error("target MPT is truncated before its texture section");
        }
        if (texture_offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
            throw std::runtime_error("target MPT texture offset is too large to patch");
        }
        if (texture_section.size() > std::numeric_limits<std::uint64_t>::max() - texture_offset) {
            throw std::runtime_error("patched MPT size overflows");
        }

        const std::uint64_t output_size = texture_offset + texture_section.size();
        file.clear();
        file.seekp(static_cast<std::streamoff>(texture_offset), std::ios::beg);
        file.write(
            reinterpret_cast<const char *>(texture_section.data()),
            static_cast<std::streamsize>(texture_section.size()));
        file.flush();
        if (!file) {
            throw std::runtime_error("failed while writing DDS texture to MPT: " + mpt_path.string());
        }
        file.close();

        std::error_code resize_error;
        std::filesystem::resize_file(mpt_path, static_cast<std::uintmax_t>(output_size), resize_error);
        if (resize_error) {
            throw std::runtime_error(
                "failed to resize patched MPT: " + mpt_path.string() +
                " (" + resize_error.message() + ")");
        }

        local_stats.texture_width = texture.width;
        local_stats.output_bytes = output_size;
        local_stats.added_procedural_mip_fallback = texture.added_procedural_mip_fallback;
        stats = local_stats;
        error_message.clear();
        return true;
    } catch (const std::exception &error) {
        stats = {};
        error_message = error.what();
        return false;
    }
}
