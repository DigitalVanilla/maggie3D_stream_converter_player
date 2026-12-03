#ifndef MAGGIE_STREAM_PROCEDURAL_TEXTURE_H
#define MAGGIE_STREAM_PROCEDURAL_TEXTURE_H

#include "MaggieStreamConverter.h"

#include <cstdint>
#include <vector>

namespace maggie_stream
{
std::vector<unsigned char> MakeProceduralRgbLevel(
    MaggieProceduralTexturePattern pattern,
    std::uint32_t width);

void AppendDxt1RgbLevel(
    std::vector<std::uint8_t> &data,
    const std::vector<unsigned char> &rgb,
    std::uint32_t width);
}

#endif
