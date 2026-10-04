#ifndef MAGGIE_STREAM_OBJ_SEQUENCE_H
#define MAGGIE_STREAM_OBJ_SEQUENCE_H

#include "ConverterCore.h"

#include <filesystem>
#include <vector>

namespace maggie_stream
{
std::vector<std::filesystem::path> CollectObjFiles(const std::filesystem::path &input_path);
KeyFrameModel LoadKeyFrameModel(
    const std::filesystem::path &input_path,
    const MaggieStreamConvertOptions &options);
}

#endif
