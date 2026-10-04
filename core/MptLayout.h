#ifndef MAGGIE_STREAM_MPT_LAYOUT_H
#define MAGGIE_STREAM_MPT_LAYOUT_H

#include "ConverterCore.h"

#include <array>
#include <cstdint>

namespace maggie_stream
{
inline constexpr std::size_t kLegacyMptHeaderSize = 44;
inline constexpr std::size_t kSingleVersionMptHeaderSize = kLegacyMptHeaderSize + 4;
inline constexpr std::size_t kVersionedMptHeaderSize = kLegacyMptHeaderSize + 8;

std::uint64_t MptTextureSectionOffset(const std::array<std::uint8_t, kVersionedMptHeaderSize> &header);
}

#endif
