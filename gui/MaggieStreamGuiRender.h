#pragma once

#include "MaggieStreamGuiTypes.h"

#include "imgui.h"

#include <cstdint>
#include <vector>

namespace maggie_gui
{
int PreviewCheckerBaseLevelFromTextureSize(int texture_size);
GLuint CreateOpenGlTextureFromRgba(
    std::uint32_t width,
    std::uint32_t height,
    const std::vector<unsigned char> &rgba);
GLuint CreateProceduralTexture(MaggieProceduralTexturePattern pattern);
void RenderPreviewOpenGl(const PreviewRenderJob &job);
void PreviewDrawCallback(const ImDrawList *, const ImDrawCmd *cmd);
}
