#include "core/MptStreamWriter.h"
#include "core/TexturePayload.h"
#include "gui/MaggieStreamGuiPreviewIO.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
void Require(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

class Fixture
{
public:
    const std::filesystem::path path = "build/preview-texture-tests.mpt";
    Fixture() { Require(!std::filesystem::exists(path), "Fixture already exists; refusing to overwrite"); }
    ~Fixture() { std::error_code error; std::filesystem::remove(path, error); }

    maggie_gui::MptPreviewModel Load(const std::vector<std::uint8_t> &data)
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        out.close();
        Require(static_cast<bool>(out), "Could not write fixture");
        maggie_gui::MptPreviewModel model;
        std::string error;
        if (!maggie_gui::LoadMptPreviewModel(path, model, error)) throw std::runtime_error(error);
        Require(model.loaded && model.frame_count == 2, "MPT geometry did not load");
        Require(maggie_gui::BuildMptFrameMesh(model, 1).triangles.size() == 1, "MPT frame is not renderable");
        return model;
    }
};

void CheckPreviewTextures()
{
    using namespace maggie_gui;
    maggie_stream::KeyFrameModel geometry;
    geometry.positions = {{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0.1f}}};
    geometry.texcoords = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    geometry.index_vertices = {{0, 0, -1}, {1, 1, -1}, {2, 2, -1}};
    MaggieStreamConvertStats stats;
    const auto bare_data = maggie_stream::BuildMptStreamData(geometry, 2, stats);
    Fixture fixture;
    auto bare = fixture.Load(bare_data);
    Require(bare.texture_mips.empty(), "Textureless MPT unexpectedly has a texture");
    auto legacy_data = bare_data;
    legacy_data.erase(legacy_data.begin() + 4, legacy_data.begin() + 12);
    Require(fixture.Load(legacy_data).texture_mips.empty(), "Legacy textureless MPT has a texture");
    auto empty_header = bare_data;
    empty_header.insert(empty_header.end(), 12, 0);
    Require(fixture.Load(empty_header).texture_mips.empty(), "Empty texture header did not fall back");

    PreviewOptions options;
    for (unsigned int p = 0; p < static_cast<unsigned int>(MaggieProceduralTexturePattern::Count); ++p) {
        options.fallback_pattern = static_cast<MaggieProceduralTexturePattern>(p);
        const GLuint generated_id = 100 + p;
        Require(SelectPreviewTexture(options, 0, generated_id) == generated_id, "Textureless MPT ignores selected pattern");
        const auto label = BuildTextureInfoLabel({}, 9, options.fallback_pattern);
        Require(label.find(ProceduralPatternName(options.fallback_pattern)) != std::string::npos,
                "Fallback status does not show the selected pattern");
    }

    auto textured_data = bare_data;
    MaggieStreamConvertOptions conversion;
    conversion.texture_width = 32;
    maggie_stream::AppendTexturePayload(textured_data, maggie_stream::BuildTexturePayload(conversion, geometry));
    const auto textured = fixture.Load(textured_data);
    Require(textured.texture_mips.size() == 1, "Embedded checker texture did not load");
    Require(SelectPreviewTexture(options, 7, 9) == 7, "Embedded texture is not used by default");
    options.generated_texture_override = true;
    Require(SelectPreviewTexture(options, 7, 9) == 9, "Generated override does not replace embedded texture");
    Require(SelectPreviewTexture(options, 7, 10) == 10, "Changing generated pattern keeps the previous texture");
    options.generated_texture_override = false;
    Require(SelectPreviewTexture(options, 7, 9) == 7, "Embedded texture cannot be restored");
    // Loading a textureless file after a textured one must clear decoded mip data.
    auto reloaded = textured;
    fixture.Load(bare_data);
    std::string error;
    Require(LoadMptPreviewModel(fixture.path, reloaded, error) && reloaded.texture_mips.empty(),
            "Textureless load retained the previous MPT texture");
    options.fallback_enabled = false;
    Require(SelectPreviewTexture(options, 0, 9) == 0, "Disabled fallback is still rendered");
    options.texture_enabled = false;
    Require(SelectPreviewTexture(options, 7, 9) == 0, "Disabled texture is still rendered");
}
}

int main()
{
    try {
        CheckPreviewTextures();
        std::cout << "Passed: textureless and embedded MPT previews, all fallback patterns, override and restore.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "Preview texture tests failed: " << error.what() << '\n';
        return 1;
    }
}
