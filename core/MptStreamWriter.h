#ifndef MAGGIE_STREAM_MPT_STREAM_WRITER_H
#define MAGGIE_STREAM_MPT_STREAM_WRITER_H

#include "ConverterCore.h"

#include <cstdint>
#include <vector>

namespace maggie_stream
{
std::vector<std::uint8_t> BuildMptStreamData(
    KeyFrameModel &model,
    std::uint32_t time_per_frame,
    MaggieStreamConvertStats &stats);
}

#endif
