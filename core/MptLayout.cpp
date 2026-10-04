#include "MptLayout.h"

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace maggie_stream
{
namespace
{
void AddMptSectionSize(
    std::uint64_t &offset,
    std::uint64_t count,
    std::uint64_t item_size,
    const char *label)
{
    const std::uint64_t max_value = std::numeric_limits<std::uint64_t>::max();
    if (count != 0 && item_size > max_value / count) {
        throw std::runtime_error(std::string("MPT ") + label + " size overflows");
    }

    const std::uint64_t section_size = count * item_size;
    if (section_size > max_value - offset) {
        throw std::runtime_error(std::string("MPT ") + label + " offset overflows");
    }
    offset += section_size;
}
}

std::uint64_t MptTextureSectionOffset(const std::array<std::uint8_t, kVersionedMptHeaderSize> &header)
{
    if (header[0] != 'M' || header[1] != 'R' || header[2] != 'P' || header[3] != 'H') {
        throw std::runtime_error("target file is not an MRPH MPT");
    }

    const std::uint32_t version_or_time_per_frame = ReadU32BE(header.data() + 4);
    std::size_t field_offset = 4;
    std::size_t header_size = kLegacyMptHeaderSize;
    if (MaggieStreamMptVersionLooksValid(version_or_time_per_frame)) {
        field_offset += 4;
        header_size = kSingleVersionMptHeaderSize;
        const std::uint32_t min_player_or_time_per_frame = ReadU32BE(header.data() + field_offset);
        if (MaggieStreamMptVersionLooksValid(min_player_or_time_per_frame)) {
            if (!MaggieStreamMptPlayerSupports(min_player_or_time_per_frame)) {
                throw std::runtime_error(
                    "target MPT requires player version " +
                    MaggieStreamMptVersionString(min_player_or_time_per_frame));
            }
            field_offset += 4;
            header_size = kVersionedMptHeaderSize;
        } else if (!MaggieStreamMptPlayerSupports(version_or_time_per_frame)) {
            throw std::runtime_error(
                "target MPT requires player version " +
                MaggieStreamMptVersionString(version_or_time_per_frame));
        }
    }

    const std::uint32_t time_per_frame = header_size == kLegacyMptHeaderSize
        ? version_or_time_per_frame
        : ReadU32BE(header.data() + field_offset);
    field_offset += 4;
    const std::uint32_t frame_count = ReadU32BE(header.data() + field_offset);
    field_offset += 4;
    const std::uint32_t vertex_count = ReadU32BE(header.data() + field_offset);
    field_offset += 4;
    const std::uint32_t index_count = ReadU32BE(header.data() + field_offset);

    if (
        time_per_frame == 0 || frame_count == 0 || vertex_count == 0 || index_count < 3 ||
        (index_count % 3U) != 0 || vertex_count > 0xffffU || index_count > 0xffffU) {
        throw std::runtime_error("target MPT has invalid stream counts");
    }

    std::uint64_t texture_offset = header_size;
    AddMptSectionSize(texture_offset, vertex_count, 20U, "base vertex");
    AddMptSectionSize(texture_offset, index_count, 2U, "index");

    const std::uint64_t max_value = std::numeric_limits<std::uint64_t>::max();
    if (vertex_count != 0 && frame_count > max_value / vertex_count) {
        throw std::runtime_error("MPT frame vertex count overflows");
    }
    AddMptSectionSize(
        texture_offset,
        static_cast<std::uint64_t>(frame_count) * vertex_count,
        15U,
        "animation");
    return texture_offset;
}
}
