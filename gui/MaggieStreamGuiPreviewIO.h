#pragma once

#include "MaggieStreamGuiTypes.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace maggie_gui
{
int TextureExponentFromWidth(std::uint32_t width);

std::string BuildTextureInfoLabel(
    const std::filesystem::path &texture_path,
    int texture_size,
    MaggieProceduralTexturePattern fallback_pattern);

bool LoadDdsDxt1MipLevels(
    const std::filesystem::path &texture_path,
    std::vector<PreviewTextureMip> &mips,
    std::string &error_message);

bool PatchMptTimePerFrameField(
    const std::filesystem::path &filename,
    std::uint32_t time_per_frame,
    std::string &error_message);

ObjMesh BuildMptFrameMesh(const MptPreviewModel &model, std::size_t frame_index);

std::string BuildMptPreviewInfoLabel(const MptPreviewModel &model);

bool LoadMptPreviewModel(
    const std::filesystem::path &filename,
    MptPreviewModel &model,
    std::string &error_message);

bool ReloadMptPreviewTexture(MptPreviewModel &model, std::string &error_message);
}
