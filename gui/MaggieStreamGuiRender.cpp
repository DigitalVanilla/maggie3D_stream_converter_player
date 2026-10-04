#include "MaggieStreamGuiRender.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#ifndef GL_TEXTURE_BASE_LEVEL
#define GL_TEXTURE_BASE_LEVEL 0x813C
#endif

#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL 0x813D
#endif

namespace maggie_gui
{
namespace
{
int ClampRenderThemeIndex(int index)
{
    return std::max(0, std::min(index, static_cast<int>(kUiThemeChoices.size()) - 1));
}

PreviewThemeColors PreviewThemeForUiTheme(int theme_index)
{
    switch (ClampRenderThemeIndex(theme_index)) {
    case 1:
        return {ImVec4(0.88f, 0.90f, 0.92f, 1.0f), ImVec4(0.58f, 0.62f, 0.66f, 1.0f)};
    case 2:
        return {ImVec4(0.37f, 0.37f, 0.39f, 1.0f), ImVec4(0.22f, 0.23f, 0.25f, 1.0f)};
    case 0:
    default:
        return {ImVec4(0.055f, 0.065f, 0.075f, 1.0f), ImVec4(0.24f, 0.27f, 0.30f, 1.0f)};
    }
}

void GlVertex(const PreviewVertex &vertex, const Vec3 &normal, bool use_vertex_normal)
{
    const Vec3 &active_normal = use_vertex_normal ? vertex.normal : normal;
    glNormal3f(active_normal.x, active_normal.y, active_normal.z);
    glTexCoord2f(vertex.uv.x, 1.0f - vertex.uv.y);
    glVertex3f(vertex.pos.x, vertex.pos.y, vertex.pos.z);
}

void DrawMeshTriangles(const ObjMesh &mesh, const PreviewOptions &options)
{
    const bool use_vertex_normal = options.shading == ShadingMode::Gouraud;

    glBegin(GL_TRIANGLES);
    for (const auto &triangle : mesh.triangles) {
        for (const auto &vertex : triangle.v) {
            GlVertex(vertex, triangle.normal, use_vertex_normal);
        }
    }
    glEnd();
}

void DrawReferenceGrid(const ObjMesh &mesh, const ImVec4 &color)
{
    const float radius = std::max(mesh.radius, 1.0f);
    const float grid_size = radius * 1.5f;
    const float step = grid_size / 8.0f;

    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glColor4f(color.x, color.y, color.z, color.w);
    glBegin(GL_LINES);
    for (int i = -8; i <= 8; ++i) {
        const float p = static_cast<float>(i) * step;
        glVertex3f(-grid_size, 0.0f, p);
        glVertex3f(grid_size, 0.0f, p);
        glVertex3f(p, 0.0f, -grid_size);
        glVertex3f(p, 0.0f, grid_size);
    }
    glEnd();
}

void ResetOpenGlForFixedPipeline()
{
    using GlUseProgramProc = void (APIENTRY *)(GLuint);
    using GlBindBufferProc = void (APIENTRY *)(GLenum, GLuint);
    using GlBindVertexArrayProc = void (APIENTRY *)(GLuint);

    static const auto use_program =
        reinterpret_cast<GlUseProgramProc>(SDL_GL_GetProcAddress("glUseProgram"));
    static const auto bind_buffer =
        reinterpret_cast<GlBindBufferProc>(SDL_GL_GetProcAddress("glBindBuffer"));
    static const auto bind_vertex_array =
        reinterpret_cast<GlBindVertexArrayProc>(SDL_GL_GetProcAddress("glBindVertexArray"));

    if (use_program != nullptr) {
        use_program(0);
    }
    if (bind_vertex_array != nullptr) {
        bind_vertex_array(0);
    }
    if (bind_buffer != nullptr) {
        bind_buffer(GL_ARRAY_BUFFER, 0);
        bind_buffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
}

std::vector<unsigned char> MakeCheckerRgbLevel(std::uint32_t width)
{
    const std::uint32_t height = width;
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 3U);

    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const bool white =
                (((x / kPreviewCheckerTilePixels) +
                  (y / kPreviewCheckerTilePixels)) % 2U) == 0;
            const unsigned char value = white ? 230 : 28;
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 3U;
            pixels[offset + 0] = value;
            pixels[offset + 1] = value;
            pixels[offset + 2] = value;
        }
    }

    return pixels;
}
}

int PreviewCheckerBaseLevelFromTextureSize(int texture_size)
{
    const int clamped = std::max(kPreviewCheckerMinExponent, std::min(texture_size, kPreviewCheckerMaxExponent));
    return kPreviewCheckerMaxExponent - clamped;
}

GLuint CreateOpenGlTextureFromRgba(
    std::uint32_t width,
    std::uint32_t height,
    const std::vector<unsigned char> &rgba)
{
    GLuint texture = 0;

    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(
        GL_TEXTURE_2D,
        0,
        GL_RGBA,
        static_cast<GLsizei>(width),
        static_cast<GLsizei>(height),
        0,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);

    return texture;
}

GLuint CreateCheckerTexture()
{
    GLuint texture = 0;

    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, kPreviewCheckerMaxExponent - kPreviewCheckerMinExponent);

    for (int exponent = kPreviewCheckerMaxExponent; exponent >= kPreviewCheckerMinExponent; --exponent) {
        const std::uint32_t width = 1U << static_cast<std::uint32_t>(exponent);
        const std::vector<unsigned char> pixels = MakeCheckerRgbLevel(width);
        glTexImage2D(
            GL_TEXTURE_2D,
            kPreviewCheckerMaxExponent - exponent,
            GL_RGB,
            static_cast<GLsizei>(width),
            static_cast<GLsizei>(width),
            0,
            GL_RGB,
            GL_UNSIGNED_BYTE,
            pixels.data());
    }

    glBindTexture(GL_TEXTURE_2D, 0);

    return texture;
}

void RenderPreviewOpenGl(const PreviewRenderJob &job)
{
    const ObjMesh *mesh = job.mesh;
    if (job.window == nullptr || mesh == nullptr || mesh->triangles.empty()) {
        return;
    }

    ImGuiIO &io = ImGui::GetIO();
    const ImVec2 scale = io.DisplayFramebufferScale;
    const int fb_width = static_cast<int>(io.DisplaySize.x * scale.x);
    const int fb_height = static_cast<int>(io.DisplaySize.y * scale.y);
    const int x = static_cast<int>(job.top_left.x * scale.x);
    const int y = fb_height - static_cast<int>((job.top_left.y + job.size.y) * scale.y);
    const int width = std::max(1, static_cast<int>(job.size.x * scale.x));
    const int height = std::max(1, static_cast<int>(job.size.y * scale.y));
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const float model_radius = std::max(mesh->radius, 0.01f);
    const float fov_y_radians = 45.0f * kPi / 180.0f;
    const float fov_x_radians = 2.0f * std::atan(std::tan(fov_y_radians * 0.5f) * std::max(aspect, 0.01f));
    const float fit_sin = std::max(
        0.01f,
        std::min(std::sin(fov_y_radians * 0.5f), std::sin(fov_x_radians * 0.5f)));
    const float camera_distance = (model_radius / fit_sin) * std::max(job.distance_scale, 0.1f);
    const float near_plane = std::max(0.01f, camera_distance - model_radius * 3.0f);
    const float far_plane = camera_distance + model_radius * 5.0f + 1.0f;
    const float half_near_height = std::tan(fov_y_radians * 0.5f) * near_plane;
    const float half_near_width = half_near_height * aspect;

    GLint previous_viewport[4] = {};
    GLboolean scissor_was_enabled = glIsEnabled(GL_SCISSOR_TEST);
    GLboolean depth_was_enabled = glIsEnabled(GL_DEPTH_TEST);
    GLboolean cull_was_enabled = glIsEnabled(GL_CULL_FACE);
    GLboolean lighting_was_enabled = glIsEnabled(GL_LIGHTING);
    GLboolean texture_was_enabled = glIsEnabled(GL_TEXTURE_2D);
    GLboolean blend_was_enabled = glIsEnabled(GL_BLEND);
    GLboolean line_smooth_was_enabled = glIsEnabled(GL_LINE_SMOOTH);
    GLint previous_blend_src = GL_ONE;
    GLint previous_blend_dst = GL_ZERO;
    glGetIntegerv(GL_VIEWPORT, previous_viewport);
    glGetIntegerv(GL_BLEND_SRC, &previous_blend_src);
    glGetIntegerv(GL_BLEND_DST, &previous_blend_dst);
    ResetOpenGlForFixedPipeline();

    const PreviewThemeColors preview_theme = PreviewThemeForUiTheme(job.ui_theme);

    glViewport(x, y, width, height);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, width, height);
    glClearColor(preview_theme.background.x, preview_theme.background.y, preview_theme.background.z, preview_theme.background.w);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glFrustum(-half_near_width, half_near_width, -half_near_height, half_near_height, near_plane, far_plane);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glTranslatef(0.0f, 0.0f, -camera_distance);
    glRotatef(job.pitch, 1.0f, 0.0f, 0.0f);
    glRotatef(job.yaw, 0.0f, 1.0f, 0.0f);
    glTranslatef(-mesh->center.x, -mesh->center.y, -mesh->center.z);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glFrontFace(GL_CCW);

    if (job.options.backface_culling) {
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
    } else {
        glDisable(GL_CULL_FACE);
    }

    DrawReferenceGrid(*mesh, preview_theme.grid);

    const GLfloat light_position[] = {0.35f, 0.75f, 0.55f, 0.0f};
    const GLfloat ambient[] = {0.20f, 0.21f, 0.23f, 1.0f};
    const GLfloat diffuse[] = {0.86f, 0.88f, 0.90f, 1.0f};
    const GLfloat material[] = {0.76f, 0.79f, 0.82f, 1.0f};

    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glLightfv(GL_LIGHT0, GL_POSITION, light_position);
    glLightfv(GL_LIGHT0, GL_AMBIENT, ambient);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, diffuse);
    glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE, material);
    glShadeModel(job.options.shading == ShadingMode::Gouraud ? GL_SMOOTH : GL_FLAT);

    const GLuint preview_texture = job.dds_texture != 0
        ? job.dds_texture
        : (job.options.checker_enabled ? job.checker_texture : 0);
    if (job.options.texture_enabled && preview_texture != 0) {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, preview_texture);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    } else {
        glDisable(GL_TEXTURE_2D);
    }

    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    DrawMeshTriangles(*mesh, job.options);

    if (job.options.wireframe_enabled) {
        glDisable(GL_LIGHTING);
        glDisable(GL_TEXTURE_2D);
        if (job.options.xray_wire) {
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_CULL_FACE);
        } else {
            glEnable(GL_DEPTH_TEST);
            if (job.options.backface_culling) {
                glEnable(GL_CULL_FACE);
            }
        }
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glEnable(GL_LINE_SMOOTH);
        glHint(GL_LINE_SMOOTH_HINT, GL_NICEST);
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        glLineWidth(1.25f);
        glColor4f(
            job.options.wire_color.x,
            job.options.wire_color.y,
            job.options.wire_color.z,
            job.options.wire_color.w);
        DrawMeshTriangles(*mesh, job.options);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);

    if (line_smooth_was_enabled) {
        glEnable(GL_LINE_SMOOTH);
    } else {
        glDisable(GL_LINE_SMOOTH);
    }
    glBlendFunc(previous_blend_src, previous_blend_dst);
    if (blend_was_enabled) {
        glEnable(GL_BLEND);
    } else {
        glDisable(GL_BLEND);
    }
    if (texture_was_enabled) {
        glEnable(GL_TEXTURE_2D);
    } else {
        glDisable(GL_TEXTURE_2D);
    }
    if (lighting_was_enabled) {
        glEnable(GL_LIGHTING);
    } else {
        glDisable(GL_LIGHTING);
    }
    if (cull_was_enabled) {
        glEnable(GL_CULL_FACE);
    } else {
        glDisable(GL_CULL_FACE);
    }
    if (depth_was_enabled) {
        glEnable(GL_DEPTH_TEST);
    } else {
        glDisable(GL_DEPTH_TEST);
    }
    if (scissor_was_enabled) {
        glEnable(GL_SCISSOR_TEST);
    } else {
        glDisable(GL_SCISSOR_TEST);
    }
    glViewport(previous_viewport[0], previous_viewport[1], previous_viewport[2], previous_viewport[3]);

    (void)fb_width;
}

void PreviewDrawCallback(const ImDrawList *, const ImDrawCmd *cmd)
{
    RenderPreviewOpenGl(*static_cast<const PreviewRenderJob *>(cmd->UserCallbackData));
}
}
