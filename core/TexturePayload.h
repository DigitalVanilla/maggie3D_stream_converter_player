#ifndef MAGGIE_STREAM_TEXTURE_PAYLOAD_H
#define MAGGIE_STREAM_TEXTURE_PAYLOAD_H

#include "ConverterCore.h"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace maggie_stream
{
TexturePayload LoadDdsTexturePayload(
    const std::filesystem::path &texture_path,
    std::uint32_t requested_width,
    MaggieProceduralTexturePattern fallback_pattern = MaggieProceduralTexturePattern::Checkerboard);
TexturePayload BuildTexturePayload(
    const MaggieStreamConvertOptions &options,
    const KeyFrameModel &model);
void AppendTexturePayload(std::vector<std::uint8_t> &data, const TexturePayload &payload);
}

#endif
