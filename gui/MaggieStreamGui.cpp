#include "core/MaggieStreamConverter.h"
#include "MaggieStreamGuiPreviewIO.h"
#include "MaggieStreamGuiRender.h"
#include "MaggieStreamGuiTypes.h"

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#ifndef GL_TEXTURE_BASE_LEVEL
#define GL_TEXTURE_BASE_LEVEL 0x813C
#endif

#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL 0x813D
#endif

namespace
{
using namespace maggie_gui;

std::string ToLower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

std::string Trim(const std::string &value)
{
    const char *whitespace = " \t\r\n\f\v";
    const std::size_t first = value.find_first_not_of(whitespace);

    if (first == std::string::npos) {
        return std::string();
    }

    const std::size_t last = value.find_last_not_of(whitespace);
    return value.substr(first, last - first + 1);
}

bool StartsWith(const std::string &value, const char *prefix)
{
    const std::size_t prefix_len = std::strlen(prefix);
    return value.size() >= prefix_len && value.compare(0, prefix_len, prefix) == 0;
}

bool HasWildcard(const std::string &value)
{
    return value.find('*') != std::string::npos || value.find('?') != std::string::npos;
}

bool WildcardMatch(std::string name, std::string pattern)
{
    constexpr std::size_t npos = std::string::npos;
    std::size_t name_index = 0;
    std::size_t pattern_index = 0;
    std::size_t star_index = npos;
    std::size_t star_name_index = 0;

    name = ToLower(std::move(name));
    pattern = ToLower(std::move(pattern));

    while (name_index < name.size()) {
        if (
            pattern_index < pattern.size() &&
            (pattern[pattern_index] == '?' || pattern[pattern_index] == name[name_index])
        ) {
            name_index++;
            pattern_index++;
        } else if (pattern_index < pattern.size() && pattern[pattern_index] == '*') {
            star_index = pattern_index++;
            star_name_index = name_index;
        } else if (star_index != npos) {
            pattern_index = star_index + 1;
            name_index = ++star_name_index;
        } else {
            return false;
        }
    }

    while (pattern_index < pattern.size() && pattern[pattern_index] == '*') {
        pattern_index++;
    }

    return pattern_index == pattern.size();
}

bool IsMptPlayerVersionMismatchMessage(const std::string &message)
{
    return message.find("Minimum player version mismatch") != std::string::npos ||
        message.find("requires player version") != std::string::npos;
}

std::string BuildMptPlayerVersionAlertText(const std::string &load_error)
{
    return
        "This .MPT needs a newer Maggie player than this build supports.\n\n" +
        load_error +
        "\n\nUpdate the player/converter, or rebuild the .MPT with a compatible minimum player version.";
}

float WrapDegrees(float value)
{
    if (!IsFinite(value)) {
        return 0.0f;
    }

    value = std::fmod(value, 360.0f);
    if (value > 180.0f) {
        value -= 360.0f;
    } else if (value < -180.0f) {
        value += 360.0f;
    }
    return value;
}

void ApplyPreviewBounds(ObjMesh &mesh, const Vec3 &bounds_min, const Vec3 &bounds_max)
{
    mesh.bounds_min = bounds_min;
    mesh.bounds_max = bounds_max;
    mesh.center = {
        (bounds_min.x + bounds_max.x) * 0.5f,
        (bounds_min.y + bounds_max.y) * 0.5f,
        (bounds_min.z + bounds_max.z) * 0.5f,
    };

    const Vec3 size = Sub(bounds_max, bounds_min);
    mesh.radius = std::sqrt(std::max(LengthSq(size), 0.0001f)) * 0.5f;
    if (!IsFinite(mesh.center) || !IsFinite(mesh.radius) || mesh.radius <= 0.0f) {
        mesh.center = {};
        mesh.radius = 1.0f;
    }
}

Vec3 ParseVec3(const std::string &line, const std::filesystem::path &filename)
{
    Vec3 value;
    std::istringstream stream(line);

    if (!(stream >> value.x >> value.y >> value.z)) {
        throw std::runtime_error("invalid vec3 in " + filename.string() + ": " + line);
    }

    return value;
}

Vec2 ParseVec2(const std::string &line, const std::filesystem::path &filename)
{
    Vec2 value;
    std::istringstream stream(line);

    if (!(stream >> value.x >> value.y)) {
        throw std::runtime_error("invalid texcoord in " + filename.string() + ": " + line);
    }

    return value;
}

int ParseInteger(const std::string &text, const std::string &token)
{
    std::size_t parsed_chars = 0;
    const int value = std::stoi(text, &parsed_chars, 10);

    if (parsed_chars != text.size()) {
        throw std::runtime_error("invalid face token: " + token);
    }

    return value;
}

int ResolveObjIndex(int obj_index, int current_count, const std::string &token)
{
    if (obj_index > 0) {
        return obj_index - 1;
    }
    if (obj_index < 0) {
        const int resolved = current_count + obj_index;
        if (resolved >= 0) {
            return resolved;
        }
    }

    throw std::runtime_error("face index out of range: " + token);
}

struct FaceVertex
{
    int pos = -1;
    int texcoord = -1;
    int normal = -1;
};

FaceVertex ParseFaceToken(
    const std::string &token,
    int position_count,
    int texcoord_count,
    int normal_count)
{
    FaceVertex vertex;
    std::array<std::string, 3> parts;
    std::size_t start = 0;

    for (std::size_t part_index = 0; part_index < parts.size(); ++part_index) {
        const std::size_t slash = token.find('/', start);

        if (slash == std::string::npos) {
            parts[part_index] = token.substr(start);
            if (part_index == 0) {
                parts[1].clear();
                parts[2].clear();
            }
            break;
        }

        parts[part_index] = token.substr(start, slash - start);
        start = slash + 1;

        if (part_index == parts.size() - 1) {
            throw std::runtime_error("too many slashes in face token: " + token);
        }
    }

    if (parts[0].empty()) {
        throw std::runtime_error("missing position index in face token: " + token);
    }

    vertex.pos = ResolveObjIndex(ParseInteger(parts[0], token), position_count, token);
    if (!parts[1].empty()) {
        vertex.texcoord = ResolveObjIndex(ParseInteger(parts[1], token), texcoord_count, token);
    }
    if (!parts[2].empty()) {
        vertex.normal = ResolveObjIndex(ParseInteger(parts[2], token), normal_count, token);
    }

    return vertex;
}

std::vector<FaceVertex> ParseFace(
    const std::string &line,
    int position_count,
    int texcoord_count,
    int normal_count)
{
    std::vector<FaceVertex> face;
    std::istringstream stream(line);
    std::string token;

    while (stream >> token) {
        if (!token.empty() && token[0] == '#') {
            break;
        }
        face.push_back(ParseFaceToken(token, position_count, texcoord_count, normal_count));
    }

    if (face.size() < 3) {
        throw std::runtime_error("face has fewer than three vertices: " + line);
    }

    return face;
}

PreviewVertex MakePreviewVertex(
    const FaceVertex &face_vertex,
    const std::vector<Vec3> &positions,
    const std::vector<Vec2> &texcoords,
    const std::vector<Vec3> &normals)
{
    PreviewVertex vertex;
    vertex.source_pos = face_vertex.pos;
    vertex.pos = positions.at(static_cast<std::size_t>(face_vertex.pos));

    if (face_vertex.texcoord >= 0) {
        vertex.uv = texcoords.at(static_cast<std::size_t>(face_vertex.texcoord));
    }
    if (face_vertex.normal >= 0) {
        vertex.normal = NormalizeOrFallback(normals.at(static_cast<std::size_t>(face_vertex.normal)));
    }

    return vertex;
}

ObjMesh LoadObjMesh(const std::filesystem::path &filename)
{
    std::ifstream file(filename);
    std::string line;
    std::vector<Vec3> positions;
    std::vector<Vec2> texcoords;
    std::vector<Vec3> normals;
    std::vector<Vec3> accumulated_normals;
    ObjMesh mesh;

    if (!file) {
        throw std::runtime_error("can't open OBJ: " + filename.string());
    }

    while (std::getline(file, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == '#') {
            continue;
        }

        if (StartsWith(line, "v ")) {
            positions.push_back(ParseVec3(Trim(line.substr(2)), filename));
        } else if (StartsWith(line, "vt ")) {
            texcoords.push_back(ParseVec2(Trim(line.substr(3)), filename));
            mesh.has_uvs = true;
        } else if (StartsWith(line, "vn ")) {
            normals.push_back(ParseVec3(Trim(line.substr(3)), filename));
        } else if (StartsWith(line, "f ")) {
            const auto face = ParseFace(
                Trim(line.substr(2)),
                static_cast<int>(positions.size()),
                static_cast<int>(texcoords.size()),
                static_cast<int>(normals.size()));

            for (std::size_t i = 1; i + 1 < face.size(); ++i) {
                PreviewTriangle triangle;
                triangle.v[0] = MakePreviewVertex(face[0], positions, texcoords, normals);
                triangle.v[1] = MakePreviewVertex(face[i], positions, texcoords, normals);
                triangle.v[2] = MakePreviewVertex(face[i + 1], positions, texcoords, normals);
                triangle.normal = NormalizeOrFallback(Cross(
                    Sub(triangle.v[1].pos, triangle.v[0].pos),
                    Sub(triangle.v[2].pos, triangle.v[0].pos)));
                mesh.triangles.push_back(triangle);
            }
        }
    }

    if (positions.empty()) {
        throw std::runtime_error("OBJ has no positions: " + filename.string());
    }
    if (mesh.triangles.empty()) {
        throw std::runtime_error("OBJ has no faces: " + filename.string());
    }

    accumulated_normals.assign(positions.size(), {});
    mesh.bounds_min = positions.front();
    mesh.bounds_max = positions.front();

    for (const auto &position : positions) {
        ExpandAabb(mesh.bounds_min, mesh.bounds_max, position);
    }

    for (const auto &triangle : mesh.triangles) {
        for (const auto &vertex : triangle.v) {
            if (vertex.source_pos >= 0) {
                AddTo(accumulated_normals[static_cast<std::size_t>(vertex.source_pos)], triangle.normal);
            }
        }
    }

    for (auto &triangle : mesh.triangles) {
        for (auto &vertex : triangle.v) {
            if (LengthSq(vertex.normal) <= 0.0f && vertex.source_pos >= 0) {
                vertex.normal = NormalizeOrFallback(accumulated_normals[static_cast<std::size_t>(vertex.source_pos)]);
            }
        }
    }

    mesh.center = {
        (mesh.bounds_min.x + mesh.bounds_max.x) * 0.5f,
        (mesh.bounds_min.y + mesh.bounds_max.y) * 0.5f,
        (mesh.bounds_min.z + mesh.bounds_max.z) * 0.5f,
    };

    const Vec3 size = Sub(mesh.bounds_max, mesh.bounds_min);
    mesh.radius = std::sqrt(std::max(LengthSq(size), 0.0001f)) * 0.5f;
    if (!IsFinite(mesh.center) || !IsFinite(mesh.radius) || mesh.radius <= 0.0f) {
        mesh.center = {};
        mesh.radius = 1.0f;
    }

    return mesh;
}

void ReadObjPositionBounds(
    const std::filesystem::path &filename,
    Vec3 &bounds_min,
    Vec3 &bounds_max,
    bool &started)
{
    std::ifstream file(filename);
    std::string line;
    bool file_has_positions = false;

    if (!file) {
        throw std::runtime_error("can't open OBJ for bounds: " + filename.string());
    }

    while (std::getline(file, line)) {
        line = Trim(line);
        if (!StartsWith(line, "v ")) {
            continue;
        }

        const Vec3 position = ParseVec3(Trim(line.substr(2)), filename);
        if (!IsFinite(position)) {
            throw std::runtime_error("OBJ has a non-finite position: " + filename.string());
        }

        if (!started) {
            bounds_min = position;
            bounds_max = position;
            started = true;
        } else {
            ExpandAabb(bounds_min, bounds_max, position);
        }
        file_has_positions = true;
    }

    if (!file_has_positions) {
        throw std::runtime_error("OBJ has no positions: " + filename.string());
    }
}

std::vector<std::filesystem::path> CollectPreviewObjFiles(const std::filesystem::path &input_path)
{
    std::vector<std::filesystem::path> filenames;
    std::filesystem::path search_dir = input_path;
    std::string filename_pattern;
    bool use_pattern = false;

    if (std::filesystem::is_directory(input_path)) {
        filename_pattern = "*.obj";
    } else if (ToLower(input_path.extension().string()) == ".obj" && std::filesystem::is_regular_file(input_path)) {
        filenames.push_back(input_path);
        return filenames;
    } else {
        filename_pattern = input_path.filename().string();
        use_pattern = HasWildcard(filename_pattern);
        search_dir = input_path.parent_path();

        if (!use_pattern) {
            throw std::runtime_error("input path is not a folder, OBJ file, or filename pattern");
        }
        if (search_dir.empty()) {
            search_dir = ".";
        }
        if (HasWildcard(search_dir.string())) {
            throw std::runtime_error("wildcards are only supported in the filename");
        }
        if (!std::filesystem::is_directory(search_dir)) {
            throw std::runtime_error("pattern folder does not exist: " + search_dir.string());
        }
    }

    for (const auto &entry : std::filesystem::directory_iterator(search_dir)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        if (ToLower(entry.path().extension().string()) != ".obj") {
            continue;
        }
        if (!use_pattern || WildcardMatch(entry.path().filename().string(), filename_pattern)) {
            filenames.push_back(entry.path());
        }
    }

    std::sort(filenames.begin(), filenames.end(), [](const auto &a, const auto &b) {
        return ToLower(a.filename().string()) < ToLower(b.filename().string());
    });

    return filenames;
}

std::string BufferText(const std::array<char, kPathBufferSize> &buffer)
{
    return std::string(buffer.data());
}

void SetBufferText(std::array<char, kPathBufferSize> &buffer, const std::string &text)
{
    buffer.fill('\0');
    std::strncpy(buffer.data(), text.c_str(), buffer.size() - 1);
}

int TextureChoiceIndexFromExponent(int exponent)
{
    for (std::size_t i = 0; i < kTextureSizeChoices.size(); ++i) {
        if (kTextureSizeChoices[i].exponent == exponent) {
            return static_cast<int>(i);
        }
    }
    return 4;
}

int ClampUiThemeIndex(int index)
{
    return std::max(0, std::min(index, static_cast<int>(kUiThemeChoices.size()) - 1));
}

float Clamp01(float value)
{
    return std::max(0.0f, std::min(value, 1.0f));
}

std::uint32_t TextureWidthFromGuiValue(int value)
{
    if (value < 5 || value > 10) {
        return 0;
    }
    return 1U << static_cast<std::uint32_t>(value);
}

std::string ExistingDialogFolder(const std::filesystem::path &path)
{
    std::error_code error;

    if (path.empty()) {
        return std::string();
    }
    if (std::filesystem::is_directory(path, error)) {
        return path.string();
    }

    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty() && std::filesystem::is_directory(parent, error)) {
        return parent.string();
    }

    return std::string();
}

std::string ObjSequencePatternFromSelection(const std::filesystem::path &filename)
{
    std::filesystem::path output = filename.parent_path();
    std::string stem = filename.stem().string();
    const std::string extension = filename.extension().empty() ? ".obj" : filename.extension().string();

    while (!stem.empty() && std::isdigit(static_cast<unsigned char>(stem.back()))) {
        stem.pop_back();
    }
    if (stem.empty()) {
        stem = "*";
    } else {
        stem += "*";
    }

    output /= stem + extension;
    return output.string();
}

std::string EnsureMptExtension(const std::filesystem::path &filename)
{
    std::filesystem::path output = filename;
    if (ToLower(output.extension().string()) != ".mpt") {
        output.replace_extension(".mpt");
    }
    return output.string();
}

char AxisBase(const char *axis)
{
    const std::size_t len = std::strlen(axis);
    return len == 0 ? '\0' : axis[len - 1];
}

bool AxisChoicesConflict(int forward_index, int up_index)
{
    forward_index = std::max(0, std::min(forward_index, static_cast<int>(kAxisChoices.size()) - 1));
    up_index = std::max(0, std::min(up_index, static_cast<int>(kAxisChoices.size()) - 1));
    return AxisBase(kAxisChoices[static_cast<std::size_t>(forward_index)].value) ==
        AxisBase(kAxisChoices[static_cast<std::size_t>(up_index)].value);
}

std::string QuoteCommandArg(const std::string &value)
{
    std::string escaped;
    escaped.reserve(value.size() + 2);
    escaped.push_back('"');
    for (const char ch : value) {
        if (ch == '"') {
            escaped += "\\\"";
        } else {
            escaped.push_back(ch);
        }
    }
    escaped.push_back('"');
    return escaped;
}

std::string QuotePowerShellArg(const std::string &value)
{
    std::string escaped;
    escaped.reserve(value.size() + 2);
    escaped.push_back('\'');
    for (const char ch : value) {
        if (ch == '\'') {
            escaped += "''";
        } else {
            escaped.push_back(ch);
        }
    }
    escaped.push_back('\'');
    return escaped;
}

bool HasBakeScript(const std::filesystem::path &folder)
{
    std::error_code ec;
    return std::filesystem::exists(folder / "tools" / "bake_fbx_to_obj_sequence.py", ec);
}

std::filesystem::path FindBakeProjectRoot(std::filesystem::path start)
{
    std::error_code ec;
    if (!start.empty() && std::filesystem::is_regular_file(start, ec)) {
        start = start.parent_path();
    }

    for (int i = 0; i < 8 && !start.empty(); ++i) {
        if (HasBakeScript(start)) {
            return start;
        }
        const auto parent = start.parent_path();
        if (parent.empty() || parent == start) {
            break;
        }
        start = parent;
    }

    return {};
}

std::filesystem::path ProjectRootForBakeScript()
{
    std::error_code ec;
    auto root = FindBakeProjectRoot(std::filesystem::current_path(ec));
    if (!root.empty()) {
        return root;
    }

#ifdef _WIN32
    std::array<char, MAX_PATH> module_path{};
    const DWORD length = GetModuleFileNameA(nullptr, module_path.data(), static_cast<DWORD>(module_path.size()));
    if (length > 0 && length < module_path.size()) {
        root = FindBakeProjectRoot(module_path.data());
        if (!root.empty()) {
            return root;
        }
    }
#endif

    return std::filesystem::current_path(ec);
}

std::filesystem::path BakeScriptPath()
{
    return ProjectRootForBakeScript() / "tools" / "bake_fbx_to_obj_sequence.py";
}

std::filesystem::path PreferencesPath()
{
    return ProjectRootForBakeScript() / "maggie-stream-gui.pref";
}

std::string EncodePrefValue(const std::string &value)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(value.size());

    for (const unsigned char ch : value) {
        if (ch == '%' || ch == '\r' || ch == '\n') {
            encoded.push_back('%');
            encoded.push_back(kHex[(ch >> 4) & 0x0F]);
            encoded.push_back(kHex[ch & 0x0F]);
        } else {
            encoded.push_back(static_cast<char>(ch));
        }
    }

    return encoded;
}

int HexDigitValue(char ch)
{
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return 10 + ch - 'a';
    }
    if (ch >= 'A' && ch <= 'F') {
        return 10 + ch - 'A';
    }
    return -1;
}

std::string DecodePrefValue(const std::string &value)
{
    std::string decoded;
    decoded.reserve(value.size());

    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            const int hi = HexDigitValue(value[i + 1]);
            const int lo = HexDigitValue(value[i + 2]);
            if (hi >= 0 && lo >= 0) {
                decoded.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        decoded.push_back(value[i]);
    }

    return decoded;
}

bool PrefBoolValue(const std::string &value)
{
    const std::string lower = ToLower(Trim(value));
    return lower == "1" || lower == "true" || lower == "yes" || lower == "on";
}

int RunCommandCapture(const std::string &command, std::string &output)
{
#ifdef _WIN32
    FILE *pipe = _popen(command.c_str(), "r");
#else
    FILE *pipe = popen(command.c_str(), "r");
#endif
    if (pipe == nullptr) {
        return -1;
    }

    std::array<char, 512> buffer{};
    while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        output += buffer.data();
    }

#ifdef _WIN32
    return _pclose(pipe);
#else
    return pclose(pipe);
#endif
}

bool ParseKeyedInt(const std::string &text, const char *key, int &value)
{
    std::istringstream stream(text);
    std::string line;
    const std::string prefix = std::string(key) + "=";

    while (std::getline(stream, line)) {
        line = Trim(line);
        if (!StartsWith(line, prefix.c_str())) {
            continue;
        }

        try {
            value = std::stoi(Trim(line.substr(prefix.size())));
            return true;
        } catch (const std::exception &) {
            return false;
        }
    }

    return false;
}

std::string LastOutputLine(const std::string &output)
{
    std::istringstream stream(output);
    std::string line;
    std::string last;

    while (std::getline(stream, line)) {
        line = Trim(line);
        if (!line.empty()) {
            last = line;
        }
    }

    return last;
}

bool LaunchConsoleCommand(const std::string &command, std::string &error_message)
{
#ifdef _WIN32
    std::vector<char> command_line(command.begin(), command.end());
    command_line.push_back('\0');

    STARTUPINFOA startup{};
    PROCESS_INFORMATION process{};
    startup.cb = sizeof(startup);

    const BOOL ok = CreateProcessA(
        nullptr,
        command_line.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NEW_CONSOLE,
        nullptr,
        nullptr,
        &startup,
        &process);
    if (!ok) {
        error_message = "Could not open console (CreateProcess error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
#else
    (void)command;
    error_message = "Run Command is only available on Windows for now.";
    return false;
#endif
}
class GuiApp
{
public:
    GuiApp()
    {
        source_folder_request_.app = this;
        source_folder_request_.kind = DialogKind::SourceFolder;
        source_obj_request_.app = this;
        source_obj_request_.kind = DialogKind::SourceObjPattern;
        output_request_.app = this;
        output_request_.kind = DialogKind::OutputMpt;
        texture_request_.app = this;
        texture_request_.kind = DialogKind::TextureDds;
        mpt_request_.app = this;
        mpt_request_.kind = DialogKind::MptFile;
        blender_request_.app = this;
        blender_request_.kind = DialogKind::BlenderExe;
        bake_fbx_request_.app = this;
        bake_fbx_request_.kind = DialogKind::BakeFbx;
        bake_output_request_.app = this;
        bake_output_request_.kind = DialogKind::BakeOutputFolder;
    }

    ~GuiApp()
    {
        if (preferences_ready_) {
            SavePreferences();
        }
        StopConversionThread();
        StopBakeProbeThread();
        StopPreviewLoadThread();

        DeletePreviewDdsTexture();

        DeletePreviewCheckerTexture();

        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL3_Shutdown();

        if (imgui_created_) {
            ImGui::DestroyContext();
        }

        if (gl_context_ != nullptr) {
            SDL_GL_DestroyContext(gl_context_);
        }
        if (window_ != nullptr) {
            SDL_DestroyWindow(window_);
        }
        if (sdl_initialized_) {
            SDL_Quit();
        }
    }

    bool Init()
    {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
            std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
            return false;
        }
        sdl_initialized_ = true;

        const char *glsl_version = "#version 130";
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

        const float main_scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
        const SDL_WindowFlags flags =
            SDL_WINDOW_OPENGL |
            SDL_WINDOW_RESIZABLE |
            SDL_WINDOW_HIDDEN |
            SDL_WINDOW_HIGH_PIXEL_DENSITY;

        const std::string window_title =
            std::string(kMaggieStreamConverterName) + " " + kMaggieStreamConverterVersion;
        window_ = SDL_CreateWindow(
            window_title.c_str(),
            static_cast<int>(1280 * main_scale),
            static_cast<int>(820 * main_scale),
            flags);
        if (window_ == nullptr) {
            std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
            return false;
        }

        gl_context_ = SDL_GL_CreateContext(window_);
        if (gl_context_ == nullptr) {
            std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
            return false;
        }

        SDL_GL_MakeCurrent(window_, gl_context_);
        SDL_GL_SetSwapInterval(1);
        SDL_SetWindowPosition(window_, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
        SDL_ShowWindow(window_);

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        imgui_created_ = true;
        ImGuiIO &io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;

        ApplyUiTheme();
        ImGuiStyle &style = ImGui::GetStyle();
        style.WindowRounding = 4.0f;
        style.ChildRounding = 4.0f;
        style.FrameRounding = 3.0f;
        style.GrabRounding = 3.0f;
        style.ScaleAllSizes(main_scale);
        style.FontScaleDpi = main_scale;

        if (!ImGui_ImplSDL3_InitForOpenGL(window_, gl_context_)) {
            std::fprintf(stderr, "ImGui SDL backend init failed\n");
            return false;
        }
        if (!ImGui_ImplOpenGL3_Init(glsl_version)) {
            std::fprintf(stderr, "ImGui OpenGL backend init failed\n");
            return false;
        }

        EnsurePreviewCheckerTexture();
        SetBufferText(input_path_, "samples/triangle");
        SetBufferText(output_path_, MaggieDefaultOutputPath(BufferText(input_path_)).string());
        SetBufferText(texture_path_, "");
        SetBufferText(blender_path_, "blender");
        SetBufferText(bake_output_folder_, "bake_objs");
        SetBufferText(bake_prefix_, "frame_");
        SetBufferText(bake_objects_, "");
        const bool restored_preferences = LoadPreferences();
        ApplyUiTheme();
        RefreshMptInfo();
        RefreshTextureInfo();
        preview_status_ = restored_preferences
            ? "Restored previous paths. Scan OBJ frames or open a .MPT to load a preview."
            : "Scan OBJ frames or open a .MPT to load a preview.";
        preferences_ready_ = true;

        return true;
    }

    void Run()
    {
        bool done = false;

        while (!done) {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                ImGui_ImplSDL3_ProcessEvent(&event);
                if (event.type == SDL_EVENT_QUIT) {
                    done = true;
                }
                if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                    event.window.windowID == SDL_GetWindowID(window_)) {
                    done = true;
                }
            }

            if (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) {
                SDL_Delay(10);
                continue;
            }

            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();

            ApplyDialogResults();
            ApplyPreviewLoadResult();
            ApplyBakeProbeResult();
            UpdatePlayback(ImGui::GetIO().DeltaTime);
            DrawMainWindow();

            ImGui::Render();
            ImGuiIO &io = ImGui::GetIO();
            glViewport(0, 0, static_cast<int>(io.DisplaySize.x), static_cast<int>(io.DisplaySize.y));
            const ImVec4 clear_color = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
            glClearColor(clear_color.x, clear_color.y, clear_color.z, clear_color.w);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            SDL_GL_SwapWindow(window_);
        }
    }

private:
    enum class DialogKind
    {
        SourceFolder,
        SourceObjPattern,
        OutputMpt,
        TextureDds,
        MptFile,
        BlenderExe,
        BakeFbx,
        BakeOutputFolder,
    };

    struct DialogRequest
    {
        GuiApp *app = nullptr;
        DialogKind kind = DialogKind::SourceFolder;
    };

    struct PendingDialogResult
    {
        DialogKind kind = DialogKind::SourceFolder;
        std::string path;
        std::string error;
    };

    static void SDLCALL OnDialogResult(void *userdata, const char *const *filelist, int filter)
    {
        (void)filter;

        auto *request = static_cast<DialogRequest *>(userdata);
        if (request == nullptr || request->app == nullptr) {
            return;
        }
        if (filelist == nullptr) {
            request->app->QueueDialogResult(request->kind, std::string(), SDL_GetError());
            return;
        }
        if (filelist[0] == nullptr) {
            return;
        }

        request->app->QueueDialogResult(request->kind, filelist[0], std::string());
    }

    void QueueDialogResult(DialogKind kind, std::string path, std::string error)
    {
        std::lock_guard<std::mutex> lock(dialog_mutex_);
        pending_dialog_results_.push_back({kind, std::move(path), std::move(error)});
    }

    void ApplyUiTheme()
    {
        ui_theme_ = ClampUiThemeIndex(ui_theme_);
        switch (ui_theme_) {
        case 1:
            ImGui::StyleColorsLight();
            break;
        case 2:
            ImGui::StyleColorsClassic();
            break;
        case 0:
        default:
            ImGui::StyleColorsDark();
            break;
        }
    }

    void ApplyPreference(const std::string &key, const std::string &value)
    {
        try {
            if (key == "input_path") {
                SetBufferText(input_path_, value);
            } else if (key == "texture_path") {
                SetBufferText(texture_path_, value);
            } else if (key == "output_path") {
                SetBufferText(output_path_, value);
            } else if (key == "blender_path") {
                SetBufferText(blender_path_, value);
            } else if (key == "bake_fbx_path") {
                SetBufferText(bake_fbx_path_, value);
            } else if (key == "bake_output_folder") {
                SetBufferText(bake_output_folder_, value);
            } else if (key == "bake_prefix") {
                SetBufferText(bake_prefix_, value);
            } else if (key == "bake_objects") {
                SetBufferText(bake_objects_, value);
            } else if (key == "time_per_frame") {
                time_per_frame_ = std::stoi(value);
            } else if (key == "texture_size") {
                texture_size_ = std::stoi(value);
            } else if (key == "fallback_pattern") {
                const int pattern = std::stoi(value);
                if (pattern >= 0 && pattern < static_cast<int>(kProceduralPatternNames.size())) {
                    preview_options_.fallback_pattern = static_cast<MaggieProceduralTexturePattern>(pattern);
                }
            } else if (key == "ui_theme") {
                ui_theme_ = ClampUiThemeIndex(std::stoi(value));
            } else if (key == "wire_color_r") {
                preview_options_.wire_color.x = Clamp01(std::stof(value));
            } else if (key == "wire_color_g") {
                preview_options_.wire_color.y = Clamp01(std::stof(value));
            } else if (key == "wire_color_b") {
                preview_options_.wire_color.z = Clamp01(std::stof(value));
            } else if (key == "wire_color_a") {
                preview_options_.wire_color.w = Clamp01(std::stof(value));
            } else if (key == "bake_start_frame") {
                bake_start_frame_ = std::stoi(value);
            } else if (key == "bake_end_frame") {
                bake_end_frame_ = std::stoi(value);
            } else if (key == "bake_step") {
                bake_step_ = std::stoi(value);
            } else if (key == "bake_zero_pad") {
                bake_zero_pad_ = std::stoi(value);
            } else if (key == "bake_forward_axis") {
                bake_forward_axis_ = std::stoi(value);
            } else if (key == "bake_up_axis") {
                bake_up_axis_ = std::stoi(value);
            } else if (key == "bake_scale") {
                bake_scale_ = std::stof(value);
            } else if (key == "bake_list_objects") {
                bake_list_objects_ = PrefBoolValue(value);
            } else if (key == "bake_no_topology_check") {
                bake_no_topology_check_ = PrefBoolValue(value);
            } else if (key == "bake_strict_topology_check") {
                bake_strict_topology_check_ = PrefBoolValue(value);
            } else if (key == "bake_verbose") {
                bake_verbose_ = PrefBoolValue(value);
            } else if (key == "left_panel_width") {
                left_panel_width_ = std::stof(value);
            }
        } catch (const std::exception &) {
            // Ignore malformed preference values and keep the built-in defaults.
        }
    }

    bool LoadPreferences()
    {
        std::ifstream file(PreferencesPath());
        if (!file) {
            return false;
        }

        std::string line;
        while (std::getline(file, line)) {
            line = Trim(line);
            if (line.empty() || line[0] == '#') {
                continue;
            }

            const std::size_t equals = line.find('=');
            if (equals == std::string::npos) {
                continue;
            }

            const std::string key = Trim(line.substr(0, equals));
            const std::string value = DecodePrefValue(line.substr(equals + 1));
            ApplyPreference(key, value);
        }

        ClampBakeOptions();
        return true;
    }

    void WritePreference(std::ostream &file, const char *key, const std::string &value)
    {
        file << key << '=' << EncodePrefValue(value) << '\n';
    }

    void WritePreference(std::ostream &file, const char *key, int value)
    {
        file << key << '=' << value << '\n';
    }

    void WritePreference(std::ostream &file, const char *key, float value)
    {
        file << key << '=' << value << '\n';
    }

    void WritePreference(std::ostream &file, const char *key, bool value)
    {
        file << key << '=' << (value ? 1 : 0) << '\n';
    }

    void SavePreferences()
    {
        try {
            std::ofstream file(PreferencesPath(), std::ios::binary);
            if (!file) {
                return;
            }

            file << "# Maggie Stream Converter GUI preferences\n";
            WritePreference(file, "input_path", BufferText(input_path_));
            WritePreference(file, "texture_path", BufferText(texture_path_));
            WritePreference(file, "output_path", BufferText(output_path_));
            WritePreference(file, "blender_path", BufferText(blender_path_));
            WritePreference(file, "bake_fbx_path", BufferText(bake_fbx_path_));
            WritePreference(file, "bake_output_folder", BufferText(bake_output_folder_));
            WritePreference(file, "bake_prefix", BufferText(bake_prefix_));
            WritePreference(file, "bake_objects", BufferText(bake_objects_));
            WritePreference(file, "time_per_frame", time_per_frame_);
            WritePreference(file, "texture_size", texture_size_);
            WritePreference(file, "fallback_pattern", static_cast<int>(preview_options_.fallback_pattern));
            WritePreference(file, "ui_theme", ui_theme_);
            WritePreference(file, "wire_color_r", preview_options_.wire_color.x);
            WritePreference(file, "wire_color_g", preview_options_.wire_color.y);
            WritePreference(file, "wire_color_b", preview_options_.wire_color.z);
            WritePreference(file, "wire_color_a", preview_options_.wire_color.w);
            WritePreference(file, "bake_start_frame", bake_start_frame_);
            WritePreference(file, "bake_end_frame", bake_end_frame_);
            WritePreference(file, "bake_step", bake_step_);
            WritePreference(file, "bake_zero_pad", bake_zero_pad_);
            WritePreference(file, "bake_forward_axis", bake_forward_axis_);
            WritePreference(file, "bake_up_axis", bake_up_axis_);
            WritePreference(file, "bake_scale", bake_scale_);
            WritePreference(file, "bake_list_objects", bake_list_objects_);
            WritePreference(file, "bake_no_topology_check", bake_no_topology_check_);
            WritePreference(file, "bake_strict_topology_check", bake_strict_topology_check_);
            WritePreference(file, "bake_verbose", bake_verbose_);
            WritePreference(file, "left_panel_width", left_panel_width_);
        } catch (const std::exception &) {
            // Preferences are convenience-only; conversion should not fail if saving them does.
        }
    }

    void ApplyDialogResults()
    {
        std::vector<PendingDialogResult> results;
        {
            std::lock_guard<std::mutex> lock(dialog_mutex_);
            results.swap(pending_dialog_results_);
        }

        for (const auto &result : results) {
            if (!result.error.empty()) {
                preview_status_ = result.error;
                continue;
            }
            if (result.path.empty()) {
                continue;
            }

            switch (result.kind) {
            case DialogKind::SourceFolder:
                SetBufferText(input_path_, result.path);
                SetBufferText(output_path_, MaggieDefaultOutputPath(BufferText(input_path_)).string());
                StartScanFramesLoad(true);
                break;
            case DialogKind::SourceObjPattern:
                SetBufferText(input_path_, ObjSequencePatternFromSelection(result.path));
                SetBufferText(output_path_, MaggieDefaultOutputPath(BufferText(input_path_)).string());
                StartScanFramesLoad(true);
                break;
            case DialogKind::OutputMpt:
                SetBufferText(output_path_, EnsureMptExtension(result.path));
                break;
            case DialogKind::TextureDds:
                preview_options_.generated_texture_override = false;
                DeletePreviewDdsTexture();
                SetBufferText(texture_path_, result.path);
                RefreshTextureInfo();
                preview_status_ = "Selected .DDS texture: " + std::filesystem::path(result.path).filename().string();
                break;
            case DialogKind::MptFile:
                StartMptPreviewLoad(result.path);
                break;
            case DialogKind::BlenderExe:
                SetBufferText(blender_path_, result.path);
                if (!BufferText(bake_fbx_path_).empty()) {
                    StartBakeFrameProbe();
                }
                break;
            case DialogKind::BakeFbx:
                SetBufferText(bake_fbx_path_, result.path);
                ApplyBakeFbxDefaults(result.path);
                StartBakeFrameProbe();
                break;
            case DialogKind::BakeOutputFolder:
                SetBufferText(bake_output_folder_, result.path);
                break;
            }
        }
    }

    void ShowSourceFolderDialog()
    {
        source_dialog_default_location_ = ExistingDialogFolder(BufferText(input_path_));
        SDL_ShowOpenFolderDialog(
            OnDialogResult,
            &source_folder_request_,
            window_,
            source_dialog_default_location_.empty() ? nullptr : source_dialog_default_location_.c_str(),
            false);
    }

    void ShowSourceObjDialog()
    {
        static constexpr SDL_DialogFileFilter kObjFilters[] = {
            {"Wavefront OBJ", "obj"},
            {"All files", "*"},
        };

        source_dialog_default_location_ = ExistingDialogFolder(BufferText(input_path_));
        SDL_ShowOpenFileDialog(
            OnDialogResult,
            &source_obj_request_,
            window_,
            kObjFilters,
            static_cast<int>(std::size(kObjFilters)),
            source_dialog_default_location_.empty() ? nullptr : source_dialog_default_location_.c_str(),
            false);
    }

    void ShowOutputDialog()
    {
        static constexpr SDL_DialogFileFilter kMptFilters[] = {
            {".MPT stream", "mpt"},
            {"All files", "*"},
        };

        output_dialog_default_location_ = BufferText(output_path_);
        if (output_dialog_default_location_.empty()) {
            output_dialog_default_location_ = MaggieDefaultOutputPath(BufferText(input_path_)).string();
        }
        SDL_ShowSaveFileDialog(
            OnDialogResult,
            &output_request_,
            window_,
            kMptFilters,
            static_cast<int>(std::size(kMptFilters)),
            output_dialog_default_location_.empty() ? nullptr : output_dialog_default_location_.c_str());
    }

    void ShowTextureDialog()
    {
        static constexpr SDL_DialogFileFilter kDdsFilters[] = {
            {".DDS texture", "dds"},
            {"All files", "*"},
        };

        texture_dialog_default_location_ = ExistingDialogFolder(BufferText(texture_path_));
        if (texture_dialog_default_location_.empty()) {
            texture_dialog_default_location_ = ExistingDialogFolder(BufferText(input_path_));
        }
        SDL_ShowOpenFileDialog(
            OnDialogResult,
            &texture_request_,
            window_,
            kDdsFilters,
            static_cast<int>(std::size(kDdsFilters)),
            texture_dialog_default_location_.empty() ? nullptr : texture_dialog_default_location_.c_str(),
            false);
    }

    void ShowMptDialog()
    {
        static constexpr SDL_DialogFileFilter kMptFilters[] = {
            {".MPT stream", "mpt"},
            {"All files", "*"},
        };

        mpt_dialog_default_location_ = ExistingDialogFolder(BufferText(output_path_));
        if (mpt_dialog_default_location_.empty()) {
            mpt_dialog_default_location_ = ExistingDialogFolder(BufferText(input_path_));
        }
        SDL_ShowOpenFileDialog(
            OnDialogResult,
            &mpt_request_,
            window_,
            kMptFilters,
            static_cast<int>(std::size(kMptFilters)),
            mpt_dialog_default_location_.empty() ? nullptr : mpt_dialog_default_location_.c_str(),
            false);
    }

    void ShowBlenderDialog()
    {
        static constexpr SDL_DialogFileFilter kExeFilters[] = {
            {"Executable", "exe"},
            {"All files", "*"},
        };

        blender_dialog_default_location_ = ExistingDialogFolder(BufferText(blender_path_));
        SDL_ShowOpenFileDialog(
            OnDialogResult,
            &blender_request_,
            window_,
            kExeFilters,
            static_cast<int>(std::size(kExeFilters)),
            blender_dialog_default_location_.empty() ? nullptr : blender_dialog_default_location_.c_str(),
            false);
    }

    void ShowBakeFbxDialog()
    {
        static constexpr SDL_DialogFileFilter kFbxFilters[] = {
            {"FBX animation", "fbx"},
            {"All files", "*"},
        };

        bake_fbx_dialog_default_location_ = ExistingDialogFolder(BufferText(bake_fbx_path_));
        if (bake_fbx_dialog_default_location_.empty()) {
            bake_fbx_dialog_default_location_ = ExistingDialogFolder(BufferText(input_path_));
        }
        SDL_ShowOpenFileDialog(
            OnDialogResult,
            &bake_fbx_request_,
            window_,
            kFbxFilters,
            static_cast<int>(std::size(kFbxFilters)),
            bake_fbx_dialog_default_location_.empty() ? nullptr : bake_fbx_dialog_default_location_.c_str(),
            false);
    }

    void ShowBakeOutputFolderDialog()
    {
        bake_output_dialog_default_location_ = ExistingDialogFolder(BufferText(bake_output_folder_));
        if (bake_output_dialog_default_location_.empty()) {
            bake_output_dialog_default_location_ = ExistingDialogFolder(BufferText(bake_fbx_path_));
        }
        SDL_ShowOpenFolderDialog(
            OnDialogResult,
            &bake_output_request_,
            window_,
            bake_output_dialog_default_location_.empty() ? nullptr : bake_output_dialog_default_location_.c_str(),
            false);
    }

    void DeletePreviewDdsTexture()
    {
        DeletePreviewDdsGlTexture();
        preview_texture_mips_.clear();
        loaded_dds_texture_path_.clear();
    }

    void DeletePreviewDdsGlTexture()
    {
        if (dds_texture_ != 0) {
            glDeleteTextures(1, &dds_texture_);
            dds_texture_ = 0;
        }
        loaded_preview_texture_exponent_ = -1;
    }

    void DeletePreviewCheckerTexture()
    {
        if (checker_texture_ != 0) {
            glDeleteTextures(1, &checker_texture_);
            checker_texture_ = 0;
        }
        checker_texture_base_level_ = -1;
    }

    void EnsurePreviewCheckerTexture()
    {
        const int base_level = PreviewCheckerBaseLevelFromTextureSize(texture_size_);
        const MaggieProceduralTexturePattern pattern = preview_options_.fallback_pattern;
        if (checker_texture_ == 0 || checker_texture_pattern_ != pattern) {
            DeletePreviewCheckerTexture();
            checker_texture_ = CreateProceduralTexture(pattern);
            checker_texture_pattern_ = pattern;
        }
        if (checker_texture_base_level_ == base_level) {
            return;
        }

        glBindTexture(GL_TEXTURE_2D, checker_texture_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, base_level);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, kPreviewCheckerMaxExponent - kPreviewCheckerMinExponent);
        glBindTexture(GL_TEXTURE_2D, 0);
        checker_texture_base_level_ = base_level;
    }

    const PreviewTextureMip *FindActivePreviewTextureMip(int exponent) const
    {
        for (const auto &mip : preview_texture_mips_) {
            if (mip.width == mip.height && TextureExponentFromWidth(mip.width) == exponent) {
                return &mip;
            }
        }
        return nullptr;
    }

    bool HasActivePreviewTextureMip(int exponent) const
    {
        return FindActivePreviewTextureMip(exponent) != nullptr;
    }

    bool ActivePreviewTextureIsMpt() const
    {
        return StartsWith(loaded_dds_texture_path_, "mpt:");
    }

    void ClampTextureSizeToActivePreviewTexture()
    {
        if (preview_texture_mips_.empty() || HasActivePreviewTextureMip(texture_size_)) {
            return;
        }

        const int first_exponent = TextureExponentFromWidth(preview_texture_mips_.front().width);
        if (first_exponent >= 5 && first_exponent <= 10) {
            texture_size_ = first_exponent;
        }
    }

    bool ApplySelectedPreviewTextureMip()
    {
        if (preview_texture_mips_.empty()) {
            DeletePreviewDdsGlTexture();
            return false;
        }

        ClampTextureSizeToActivePreviewTexture();
        const PreviewTextureMip *mip = FindActivePreviewTextureMip(texture_size_);
        if (mip == nullptr) {
            DeletePreviewDdsGlTexture();
            return false;
        }

        if (dds_texture_ != 0 && loaded_preview_texture_exponent_ == texture_size_) {
            return true;
        }

        DeletePreviewDdsGlTexture();
        dds_texture_ = CreateOpenGlTextureFromRgba(mip->width, mip->height, mip->rgba);
        loaded_preview_texture_exponent_ = texture_size_;
        preview_options_.texture_enabled = true;
        return true;
    }

    void SetActivePreviewTextureMips(std::vector<PreviewTextureMip> mips, const std::string &source)
    {
        DeletePreviewDdsTexture();
        preview_texture_mips_ = std::move(mips);
        loaded_dds_texture_path_ = source;
        ApplySelectedPreviewTextureMip();
    }

    std::string ActivePreviewTextureStatusLabel() const
    {
        const PreviewTextureMip *mip = FindActivePreviewTextureMip(texture_size_);
        if (mip == nullptr) {
            return "selected mip unavailable";
        }

        std::ostringstream status;
        status << mip->width << "x" << mip->height;
        return status.str();
    }

    void RefreshMptInfo()
    {
        if (!mpt_model_.loaded) {
            mpt_info_ = "No .MPT loaded.";
            return;
        }

        const std::string filename = mpt_model_.path.empty()
            ? std::string("(unnamed)")
            : mpt_model_.path.filename().string();
        mpt_info_ = "Loaded .MPT: " + filename + "\n" + mpt_model_.info;
    }

    void ReloadPreviewDdsTexture()
    {
        const std::string texture_path = BufferText(texture_path_);
        if (ActivePreviewTextureIsMpt()) {
            ApplySelectedPreviewTextureMip();
            texture_info_ += "\nPreview texture: embedded .MPT";
            texture_info_ += "\nPreview mip: " + ActivePreviewTextureStatusLabel();
            return;
        }
        if (texture_path.empty()) {
            DeletePreviewDdsTexture();
            return;
        }
        if (texture_path == loaded_dds_texture_path_) {
            ApplySelectedPreviewTextureMip();
            texture_info_ += "\nPreview mip: " + ActivePreviewTextureStatusLabel();
            return;
        }

        std::vector<PreviewTextureMip> mips;
        std::string error_message;
        if (!LoadDdsDxt1MipLevels(texture_path, mips, error_message)) {
            DeletePreviewDdsTexture();
            texture_info_ += "\nPreview texture: " + error_message;
            return;
        }

        SetActivePreviewTextureMips(std::move(mips), texture_path);
        texture_info_ += "\nPreview mip: " + ActivePreviewTextureStatusLabel();
    }

    void RefreshTextureInfo()
    {
        EnsurePreviewCheckerTexture();
        if (preview_options_.generated_texture_override) {
            texture_info_ = "Preview texture: " + std::string(ProceduralPatternName(preview_options_.fallback_pattern)) +
                " (generated, preview only)";
            return;
        }
        if (BufferText(texture_path_).empty() && ActivePreviewTextureIsMpt()) {
            texture_info_ = "No external .DDS selected.";
        } else {
            texture_info_ = BuildTextureInfoLabel(
                BufferText(texture_path_), texture_size_, preview_options_.fallback_pattern);
        }
        ReloadPreviewDdsTexture();
    }

    void ClearPreviewDdsTextureSelection()
    {
        SetBufferText(texture_path_, "");
        DeletePreviewDdsTexture();
        preview_options_.generated_texture_override = false;
        preview_options_.texture_enabled = true;
        preview_options_.fallback_enabled = true;
        RefreshTextureInfo();
    }

    std::size_t PreviewFrameCount() const
    {
        return mpt_model_.loaded ? static_cast<std::size_t>(mpt_model_.frame_count) : frame_files_.size();
    }

    void RefreshMptEmbeddedPreviewTexture()
    {
        // A newly opened MPT must not inherit an unrelated DDS or preview override.
        SetBufferText(texture_path_, "");
        preview_options_.generated_texture_override = false;
        preview_options_.texture_enabled = true;
        preview_options_.fallback_enabled = true;
        DeletePreviewDdsTexture();
        RefreshMptInfo();
        if (!mpt_model_.texture_mips.empty()) {
            SetActivePreviewTextureMips(mpt_model_.texture_mips, "mpt:" + mpt_model_.path.string());
        }
        RefreshTextureInfo();
    }

    void ShowMptPatchAlert(const std::string &message)
    {
        preview_status_ = message;
        SDL_ShowSimpleMessageBox(
            SDL_MESSAGEBOX_WARNING,
            ".MPT Patch",
            message.c_str(),
            window_);
    }

    void ShowMptLoadVersionAlert(const std::string &load_error)
    {
        const std::string message = BuildMptPlayerVersionAlertText(load_error);
        SDL_ShowSimpleMessageBox(
            SDL_MESSAGEBOX_WARNING,
            ".MPT Player Version",
            message.c_str(),
            window_);
    }

    void PatchLoadedMptDdsTexture()
    {
        if (!mpt_model_.loaded || mpt_model_.path.empty()) {
            ShowMptPatchAlert("Open a .MPT file before patching its .DDS texture.");
            return;
        }

        const std::filesystem::path texture_path = BufferText(texture_path_);
        if (texture_path.empty()) {
            ShowMptPatchAlert("Load a .DDS texture before patching the .MPT.");
            return;
        }

        MaggieStreamTexturePatchStats stats;
        std::string error_message;
        if (!MaggiePatchStreamTexture(
                mpt_model_.path,
                texture_path,
                stats,
                error_message,
                preview_options_.fallback_pattern)) {
            ShowMptPatchAlert(error_message);
            return;
        }

        if (!ReloadMptPreviewTexture(mpt_model_, error_message)) {
            ShowMptPatchAlert(
                "The .DDS texture was patched, but its preview could not be refreshed: " +
                error_message);
            return;
        }

        preview_options_.generated_texture_override = false;
        DeletePreviewDdsTexture();
        RefreshMptInfo();
        RefreshTextureInfo();

        preview_status_ =
            "Patched .DDS texture in " +
            mpt_model_.path.filename().string();
        if (stats.added_procedural_mip_fallback) {
            preview_status_ += " (missing DDS mips filled with selected pattern)";
        }
    }

    void PatchLoadedMptTimePerFrame()
    {
        if (!mpt_model_.loaded || mpt_model_.path.empty()) {
            ShowMptPatchAlert("Open a .MPT file before patching ticks/frame.");
            return;
        }

        time_per_frame_ = std::max(time_per_frame_, 1);
        const auto patched_time = static_cast<std::uint32_t>(time_per_frame_);

        std::string error_message;
        if (!PatchMptTimePerFrameField(mpt_model_.path, patched_time, error_message)) {
            ShowMptPatchAlert(error_message);
            return;
        }

        mpt_model_.time_per_frame = patched_time;
        mpt_model_.info = BuildMptPreviewInfoLabel(mpt_model_);
        RefreshMptInfo();
        RefreshTextureInfo();

        ResetPlaybackClockToSelectedFrame();
        preview_status_ =
            "Patched ticks/frame to " +
            std::to_string(patched_time) +
            " in " +
            mpt_model_.path.filename().string();
    }

    std::size_t PlayableFrameCount(std::size_t frame_count) const
    {
        return frame_count > 1 ? frame_count - 1 : frame_count;
    }

    int CurrentTicksPerFrame() const
    {
        return std::max(time_per_frame_, 1);
    }

    void ResetPlaybackClockToSelectedFrame()
    {
        const int ticks_per_frame = CurrentTicksPerFrame();
        playback_active_ticks_per_frame_ = ticks_per_frame;
        playback_tick_accumulator_ =
            static_cast<double>(std::max(selected_frame_, 0)) *
            static_cast<double>(ticks_per_frame);
    }

    void LoadMptPreviewFile(const std::filesystem::path &path)
    {
        MptPreviewModel model;
        std::string error_message;
        if (!LoadMptPreviewModel(path, model, error_message)) {
            mpt_model_ = {};
            RefreshMptInfo();
            DeletePreviewDdsTexture();
            RefreshTextureInfo();
            preview_mesh_ = {};
            preview_status_ = ".MPT load failed: " + error_message;
            if (IsMptPlayerVersionMismatchMessage(error_message)) {
                ShowMptLoadVersionAlert(error_message);
            }
            return;
        }

        mpt_model_ = std::move(model);
        frame_files_.clear();
        obj_sequence_has_stable_bounds_ = false;
        available_frame_count_ = static_cast<std::size_t>(mpt_model_.frame_count);
        max_frames_ = static_cast<int>(available_frame_count_);
        selected_frame_ = 0;
        playback_tick_accumulator_ = 0.0;
        playback_active_ticks_per_frame_ = 0;
        playing_ = false;
        time_per_frame_ = static_cast<int>(std::max<std::uint32_t>(mpt_model_.time_per_frame, 1U));
        SetBufferText(output_path_, mpt_model_.path.string());

        RefreshMptEmbeddedPreviewTexture();

        LoadSelectedFrame();
    }

    void ApplyBakeFbxDefaults(const std::filesystem::path &path)
    {
        const std::string stem = path.stem().empty() ? "frame" : path.stem().string();
        const std::string current_prefix = BufferText(bake_prefix_);
        if (current_prefix.empty() || current_prefix == "frame_") {
            SetBufferText(bake_prefix_, stem + "_");
        }

        const std::string current_output = BufferText(bake_output_folder_);
        if (current_output.empty() || current_output == "bake_objs") {
            std::filesystem::path output_folder = path.parent_path();
            output_folder /= stem + "_objs";
            SetBufferText(bake_output_folder_, output_folder.string());
        }
    }

    void ClampBakeOptions()
    {
        if (bake_start_frame_ < 0) {
            bake_start_frame_ = 0;
        }
        if (bake_end_frame_ < bake_start_frame_) {
            bake_end_frame_ = bake_start_frame_;
        }
        if (bake_step_ < 1) {
            bake_step_ = 1;
        }
        if (bake_zero_pad_ < 1) {
            bake_zero_pad_ = 1;
        }
        if (bake_scale_ <= 0.0f) {
            bake_scale_ = 1.0f;
        }
        bake_forward_axis_ = std::max(0, std::min(bake_forward_axis_, static_cast<int>(kAxisChoices.size()) - 1));
        bake_up_axis_ = std::max(0, std::min(bake_up_axis_, static_cast<int>(kAxisChoices.size()) - 1));
    }

    void AppendBakeScriptArguments(std::ostream &command, std::string (*quote_arg)(const std::string &))
    {
        const std::string fbx = BufferText(bake_fbx_path_);
        const std::string output_folder = BufferText(bake_output_folder_);
        const std::string prefix = BufferText(bake_prefix_);
        const std::string objects = BufferText(bake_objects_);

        if (!fbx.empty()) {
            command << " --fbx " << quote_arg(fbx);
        }
        if (bake_list_objects_) {
            if (!objects.empty()) {
                command << " --objects " << quote_arg(objects);
            }
            command << " --list-objects";
        } else {
            if (!output_folder.empty()) {
                command << " --out " << quote_arg(output_folder);
            }
            if (!prefix.empty()) {
                command << " --prefix " << quote_arg(prefix);
            }
            command << " --start " << bake_start_frame_
                << " --end " << bake_end_frame_
                << " --step " << bake_step_
                << " --zero-pad " << bake_zero_pad_;
            if (!objects.empty()) {
                command << " --objects " << quote_arg(objects);
            }
            command << " --scale " << bake_scale_
                << " --forward-axis=" << kAxisChoices[static_cast<std::size_t>(bake_forward_axis_)].value
                << " --up-axis=" << kAxisChoices[static_cast<std::size_t>(bake_up_axis_)].value;
            if (bake_no_topology_check_) {
                command << " --no-topology-check";
            }
            if (bake_strict_topology_check_) {
                command << " --strict-topology-check";
            }
            if (bake_verbose_) {
                command << " --verbose";
            }
        }
    }

    void UpdateBakeCommand()
    {
        ClampBakeOptions();

        const std::string blender = BufferText(blender_path_).empty() ? "blender" : BufferText(blender_path_);

        std::ostringstream command;
        command << "& " << QuoteCommandArg(blender)
            << " -b --python " << QuoteCommandArg("tools/bake_fbx_to_obj_sequence.py")
            << " --";
        AppendBakeScriptArguments(command, QuoteCommandArg);

        bake_command_ = command.str();
        bake_command_buffer_.fill('\0');
        std::strncpy(bake_command_buffer_.data(), bake_command_.c_str(), bake_command_buffer_.size() - 1);
    }

    std::string BuildBakePowerShellCommandLine(const std::filesystem::path &script_path)
    {
        const std::string blender = BufferText(blender_path_).empty() ? "blender" : BufferText(blender_path_);

        std::ostringstream command;
        command << "& " << QuotePowerShellArg(blender)
            << " -b --python " << QuotePowerShellArg(script_path.string())
            << " --";
        AppendBakeScriptArguments(command, QuotePowerShellArg);
        return command.str();
    }

    void WriteBakeRunnerScript(const std::filesystem::path &runner_path)
    {
        const std::filesystem::path project_root = ProjectRootForBakeScript();
        const std::string command_line = BuildBakePowerShellCommandLine(BakeScriptPath());

        std::ofstream script(runner_path, std::ios::binary);
        if (!script) {
            throw std::runtime_error("can't create bake runner: " + runner_path.string());
        }

        script << "$ErrorActionPreference = 'Continue'\n";
        script << "Set-Location -LiteralPath " << QuotePowerShellArg(project_root.string()) << "\n";
        script << "Write-Host 'Running FBX bake command...'\n";
        script << "Write-Host 'Command:'\n";
        script << "Write-Host " << QuotePowerShellArg(command_line) << "\n";
        script << "Write-Host ''\n";
        script << command_line << "\n";
        script << "$exitCode = $LASTEXITCODE\n";
        script << "Write-Host ''\n";
        script << "Write-Host ('Bake command finished with exit code ' + $exitCode)\n";
        script << "Write-Host 'This cmd window will stay open so you can read the log.'\n";
        script << "exit $exitCode\n";
    }

    void RunBakeCommand()
    {
        ClampBakeOptions();

        const std::string fbx = BufferText(bake_fbx_path_);
        if (fbx.empty()) {
            bake_status_ = "Select an FBX file first";
            return;
        }
        if (!bake_list_objects_ && BufferText(bake_output_folder_).empty()) {
            bake_status_ = "Select a bake output folder first";
            return;
        }
        if (AxisChoicesConflict(bake_forward_axis_, bake_up_axis_)) {
            bake_status_ = "Forward and Up axes cannot use the same base axis";
            return;
        }

        try {
            const std::filesystem::path script_path = BakeScriptPath();
            std::error_code ec;
            if (!std::filesystem::exists(script_path, ec)) {
                bake_status_ = "Bake script not found: " + script_path.string();
                return;
            }

            const std::filesystem::path runner_folder = ProjectRootForBakeScript() / "build";
            std::filesystem::create_directories(runner_folder);
            const std::filesystem::path runner_path = runner_folder / "run_fbx_bake.ps1";
            WriteBakeRunnerScript(runner_path);

            std::string error_message;
            const std::string command = "cmd.exe /K powershell -NoProfile -ExecutionPolicy Bypass -File " +
                QuoteCommandArg(runner_path.string());
            if (LaunchConsoleCommand(command, error_message)) {
                bake_status_ = "Bake command started in a new cmd window";
            } else {
                bake_status_ = error_message;
            }
        } catch (const std::exception &error) {
            bake_status_ = std::string("Bake command failed: ") + error.what();
        }
    }

    void StartBakeFrameProbe()
    {
        StopBakeProbeThread();

        const std::string fbx = BufferText(bake_fbx_path_);
        if (fbx.empty()) {
            return;
        }

        const std::string blender = BufferText(blender_path_).empty() ? "blender" : BufferText(blender_path_);
        const std::filesystem::path script_path = BakeScriptPath();

        {
            std::lock_guard<std::mutex> lock(bake_probe_mutex_);
            bake_probe_snapshot_ = {};
            bake_probe_snapshot_.running = true;
            bake_probe_snapshot_.message = "Reading FBX frame range...";
        }
        bake_probe_applied_ = false;
        bake_status_ = "Reading FBX frame range...";

        bake_probe_thread_ = std::thread([this, blender, fbx, script_path]() {
            BakeProbeSnapshot snapshot;
            snapshot.done = true;

            std::error_code ec;
            if (!std::filesystem::exists(script_path, ec)) {
                snapshot.message = "Bake script not found: " + script_path.string();
                std::lock_guard<std::mutex> lock(bake_probe_mutex_);
                bake_probe_snapshot_ = snapshot;
                return;
            }

            const std::string power_shell_command = "& " + QuotePowerShellArg(blender) +
                " -b --python " + QuotePowerShellArg(script_path.string()) +
                " -- --fbx " + QuotePowerShellArg(fbx) + " --scene-info";
            const std::string command = "powershell -NoProfile -ExecutionPolicy Bypass -Command " +
                QuoteCommandArg(power_shell_command) + " 2>&1";

            std::string output;
            const int status = RunCommandCapture(command, output);
            int start_frame = 0;
            int end_frame = 0;
            const bool parsed_start = ParseKeyedInt(output, "FRAME_START", start_frame);
            const bool parsed_end = ParseKeyedInt(output, "FRAME_END", end_frame);

            snapshot.ok = status == 0 && parsed_start && parsed_end;
            if (snapshot.ok) {
                snapshot.start_frame = start_frame;
                snapshot.end_frame = end_frame;
                snapshot.message = "FBX scene frame range detected: " +
                    std::to_string(start_frame) + " to " + std::to_string(end_frame);
            } else {
                snapshot.message = "Could not read FBX frame range";
                const std::string last_line = LastOutputLine(output);
                if (!last_line.empty()) {
                    snapshot.message += ": " + last_line;
                }
            }

            std::lock_guard<std::mutex> lock(bake_probe_mutex_);
            bake_probe_snapshot_ = snapshot;
        });
    }

    void StopBakeProbeThread()
    {
        if (bake_probe_thread_.joinable()) {
            bake_probe_thread_.join();
        }
    }

    BakeProbeSnapshot GetBakeProbeSnapshot()
    {
        std::lock_guard<std::mutex> lock(bake_probe_mutex_);
        return bake_probe_snapshot_;
    }

    void ApplyBakeProbeResult()
    {
        const BakeProbeSnapshot snapshot = GetBakeProbeSnapshot();
        if (!snapshot.done || bake_probe_applied_) {
            return;
        }

        bake_probe_applied_ = true;
        if (snapshot.ok) {
            bake_start_frame_ = snapshot.start_frame;
            bake_end_frame_ = snapshot.end_frame;
        }
        bake_status_ = snapshot.message;
    }

    bool DrawAxisCombo(const char *label, int &axis_index, bool up_axis)
    {
        axis_index = std::max(0, std::min(axis_index, static_cast<int>(kAxisChoices.size()) - 1));
        const char *preview = up_axis
            ? kAxisChoices[static_cast<std::size_t>(axis_index)].up_label
            : kAxisChoices[static_cast<std::size_t>(axis_index)].forward_label;
        bool changed = false;
        if (ImGui::BeginCombo(label, preview)) {
            for (std::size_t i = 0; i < kAxisChoices.size(); ++i) {
                const bool selected = static_cast<int>(i) == axis_index;
                const char *item_label = up_axis ? kAxisChoices[i].up_label : kAxisChoices[i].forward_label;
                if (ImGui::Selectable(item_label, selected)) {
                    axis_index = static_cast<int>(i);
                    changed = true;
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        return changed;
    }

    void DrawBakeHelperHelpPopup()
    {
        ImGui::SetNextWindowSize(ImVec2(680.0f, 560.0f), ImGuiCond_Appearing);
        if (!ImGui::BeginPopupModal("FBX Bake Helper Help", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
            return;
        }

        ImGui::BeginChild("fbx_bake_help_scroll", ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing()), false);
        ImGui::TextUnformatted("What this does");
        ImGui::TextWrapped(
            "This section builds the Blender command that runs tools/bake_fbx_to_obj_sequence.py. "
            "The script imports an FBX in Blender, evaluates the animated mesh for each frame, "
            "and writes an OBJ sequence that the MPT converter can use.");

        ImGui::Separator();
        ImGui::TextUnformatted("Basic workflow");
        ImGui::BulletText("Select Blender EXE, or leave it as blender if Blender is in PATH.");
        ImGui::BulletText("Select the FBX file to bake.");
        ImGui::BulletText("Choose the output folder and filename prefix for the OBJ frames.");
        ImGui::BulletText("Set start/end/step, scale, axes, and optional object filters.");
        ImGui::BulletText("Click Copy Command to paste elsewhere, or Run Command to launch it in a kept-open cmd window.");
        ImGui::BulletText("After selecting an FBX, the GUI asks Blender for the scene frame range and fills Bake start/end.");
        ImGui::BulletText("After baking, click Use Baked OBJs to scan the generated OBJ sequence.");

        ImGui::Separator();
        ImGui::TextUnformatted("Fields");
        ImGui::BulletText("Blender EXE: path to blender.exe, or simply blender if it is in PATH.");
        ImGui::BulletText("FBX file: the animated FBX source file.");
        ImGui::BulletText("Bake output: folder where OBJ frames will be written.");
        ImGui::BulletText("Bake prefix: filename prefix, such as dancer_ for dancer_0001.obj.");
        ImGui::BulletText("Bake start/end: first and last Blender frame to export.");
        ImGui::BulletText("Bake step: exports every Nth frame. Step 2 exports 1, 3, 5, etc.");
        ImGui::BulletText("Zero pad: number of digits in frame numbers, usually 4 for 0001.");
        ImGui::BulletText("Bake scale: multiplies exported vertex positions.");

        ImGui::Separator();
        ImGui::TextUnformatted("Objects filter");
        ImGui::TextWrapped(
            "Bake objects is the --objects argument. It selects mesh object names inside the FBX, "
            "not filenames. Leave it empty to bake every mesh object.");
        ImGui::BulletText("Use List objects first to print mesh names from the FBX.");
        ImGui::BulletText("Body bakes only the mesh named Body.");
        ImGui::BulletText("Body,Hair bakes Body and Hair together.");
        ImGui::BulletText("Hair* bakes any mesh name starting with Hair, such as Hair_Long.");
        ImGui::TextWrapped(
            "This is useful for excluding helper meshes, weapons, hidden parts, or accessories. "
            "The selected objects are combined into one OBJ per frame.");

        ImGui::Separator();
        ImGui::TextUnformatted("Axes");
        ImGui::TextWrapped(
            "Forward Axis and Up Axis match Blender's OBJ exporter choices: X, Y, Z, -X, -Y, -Z. "
            "They control how Blender coordinates are remapped when writing OBJ vertices. Forward and Up cannot use the same base axis.");

        ImGui::Separator();
        ImGui::TextUnformatted("Topology checks");
        ImGui::TextWrapped(
            "For MPT conversion, each frame must keep the same vertex count/order. The script locks faces and UVs "
            "from the first baked frame, then writes later frames with that same layout. It checks mesh names and "
            "vertex counts by default. Strict topology also reports evaluated triangle and UV loop changes. No topology "
            "check skips diagnostic comparison, but the writer still requires the first frame vertex count.");

        ImGui::Separator();
        ImGui::TextUnformatted("Important notes");
        ImGui::BulletText("Run the generated command from a terminal. Normal Python cannot run this script because it needs Blender's bpy module.");
        ImGui::BulletText("The -- separator matters: Blender reads options before it, the bake script reads options after it.");
        ImGui::BulletText("After baking, convert the OBJ sequence to MPT with the normal converter controls.");
        ImGui::EndChild();

        if (ImGui::Button("Close", ImVec2(-1.0f, 0.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void DrawBakeHelperSection()
    {
        ImGui::Dummy(ImVec2(0.0f, 12.0f));
        ImGui::Separator();
        ImGui::TextUnformatted("FBX Bake Helper");
        ImGui::SameLine();
        if (ImGui::SmallButton("?")) {
            ImGui::OpenPopup("FBX Bake Helper Help");
        }
        DrawBakeHelperHelpPopup();
        ImGui::Separator();

        ImGui::InputText("Blender EXE", blender_path_.data(), blender_path_.size());
        if (ImGui::Button("Blender...")) {
            ShowBlenderDialog();
        }

        ImGui::InputText("FBX file", bake_fbx_path_.data(), bake_fbx_path_.size());
        if (ImGui::Button("FBX...")) {
            ShowBakeFbxDialog();
        }

        ImGui::InputText("Bake output", bake_output_folder_.data(), bake_output_folder_.size());
        if (ImGui::Button("Bake Folder...")) {
            ShowBakeOutputFolderDialog();
        }

        ImGui::InputText("Bake prefix", bake_prefix_.data(), bake_prefix_.size());
        ImGui::InputText("Bake objects", bake_objects_.data(), bake_objects_.size());
        ImGui::InputInt("Bake start", &bake_start_frame_);
        ImGui::InputInt("Bake end", &bake_end_frame_);
        ImGui::InputInt("Bake step", &bake_step_);
        ImGui::InputInt("Zero pad", &bake_zero_pad_);
        ImGui::InputFloat("Bake scale", &bake_scale_, 0.1f, 1.0f, "%.4f");
        DrawAxisCombo("Forward Axis", bake_forward_axis_, false);
        DrawAxisCombo("Up Axis", bake_up_axis_, true);
        if (AxisChoicesConflict(bake_forward_axis_, bake_up_axis_)) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.30f, 1.0f), "Forward and Up cannot use the same axis");
        }

        ImGui::Checkbox("List objects", &bake_list_objects_);
        ImGui::Checkbox("No topology check", &bake_no_topology_check_);
        ImGui::Checkbox("Strict topology", &bake_strict_topology_check_);
        ImGui::Checkbox("Verbose bake", &bake_verbose_);

        UpdateBakeCommand();
        ImGui::TextUnformatted("Command");
        if (ImGui::BeginChild(
            "CommandWrappedField",
            ImVec2(-1.0f, 84.0f),
            ImGuiChildFlags_FrameStyle,
            ImGuiWindowFlags_NoSavedSettings)) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
            ImGui::TextUnformatted(bake_command_.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndChild();

        if (ImGui::Button("Copy Command")) {
            if (SDL_SetClipboardText(bake_command_.c_str())) {
                bake_status_ = "Bake command copied to clipboard";
            } else {
                bake_status_ = std::string("Clipboard failed: ") + SDL_GetError();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Run Command")) {
            RunBakeCommand();
        }
        ImGui::SameLine();
        if (ImGui::Button("Use Baked OBJs")) {
            const std::filesystem::path folder = BufferText(bake_output_folder_);
            const std::string prefix = BufferText(bake_prefix_).empty() ? "frame_" : BufferText(bake_prefix_);
            const std::filesystem::path pattern = folder / (prefix + "*.obj");
            SetBufferText(input_path_, pattern.string());
            SetBufferText(output_path_, MaggieDefaultOutputPath(BufferText(input_path_)).string());
            StartScanFramesLoad(true);
        }
        if (!bake_status_.empty()) {
            ImGui::TextWrapped("%s", bake_status_.c_str());
        }
    }

    void ClampLeftPanelWidth(float content_width)
    {
        constexpr float kMinLeftPanelWidth = 280.0f;
        constexpr float kMinPreviewWidth = 340.0f;
        constexpr float kSplitterWidth = 12.0f;
        const float max_left = std::max(kMinLeftPanelWidth, content_width - kMinPreviewWidth - kSplitterWidth);
        left_panel_width_ = std::max(kMinLeftPanelWidth, std::min(left_panel_width_, max_left));
    }

    void DrawPanelSplitter()
    {
        constexpr float kSplitterWidth = 12.0f;
        const float height = ImGui::GetContentRegionAvail().y;
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("left_panel_splitter", ImVec2(kSplitterWidth, height), ImGuiButtonFlags_MouseButtonLeft);

        const bool active = ImGui::IsItemActive();
        const bool hovered = ImGui::IsItemHovered() || active;
        if (hovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
        if (active) {
            left_panel_width_ += ImGui::GetIO().MouseDelta.x;
            ClampLeftPanelWidth(ImGui::GetMainViewport()->WorkSize.x);
        }

        ImDrawList *draw_list = ImGui::GetWindowDrawList();
        const ImGuiCol background_color = active
            ? ImGuiCol_SeparatorActive
            : (hovered ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator);
        const ImU32 bg = ImGui::GetColorU32(background_color);
        const ImU32 fg = IM_COL32(255, 255, 255, 255);
        draw_list->AddRectFilled(pos, ImVec2(pos.x + kSplitterWidth, pos.y + height), bg);
        const float center_x = pos.x + kSplitterWidth * 0.5f;
        const float center_y = pos.y + height * 0.5f;
        for (int i = -1; i <= 1; ++i) {
            const float x = center_x + static_cast<float>(i) * 3.0f;
            draw_list->AddLine(ImVec2(x, center_y - 18.0f), ImVec2(x, center_y + 18.0f), fg, 1.0f);
        }
    }

    void DrawMainWindow()
    {
        const ImGuiViewport *viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);

        ImGuiWindowFlags window_flags =
            ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoBringToFrontOnFocus;

        ImGui::Begin(kMaggieStreamConverterName, nullptr, window_flags);
        ClampLeftPanelWidth(ImGui::GetContentRegionAvail().x);
        DrawControlsPanel();
        ImGui::SameLine(0.0f, 0.0f);
        DrawPanelSplitter();
        ImGui::SameLine(0.0f, 0.0f);
        DrawPreviewPanel();
        ImGui::End();
    }

    void DrawThemeControls()
    {
        int theme_index = ClampUiThemeIndex(ui_theme_);
        if (ImGui::BeginCombo("Theme", kUiThemeChoices[static_cast<std::size_t>(theme_index)].label)) {
            for (std::size_t i = 0; i < kUiThemeChoices.size(); ++i) {
                const bool selected = static_cast<int>(i) == theme_index;
                if (ImGui::Selectable(kUiThemeChoices[i].label, selected)) {
                    ui_theme_ = static_cast<int>(i);
                    theme_index = ui_theme_;
                    ApplyUiTheme();
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
    }

    void DrawControlsPanel()
    {
        ImGui::BeginChild("controls", ImVec2(left_panel_width_, 0.0f), true);
        constexpr float kInputGroupGapY = 12.0f;

        ImGui::Text("%s %s", kMaggieStreamConverterName, kMaggieStreamConverterVersion);
        ImGui::Separator();
        DrawThemeControls();
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, kInputGroupGapY));

        if (ImGui::InputText("OBJ folder/pattern", input_path_.data(), input_path_.size())) {
            if (BufferText(output_path_).empty()) {
                SetBufferText(output_path_, MaggieDefaultOutputPath(BufferText(input_path_)).string());
            }
        }
        if (ImGui::Button("Folder...")) {
            ShowSourceFolderDialog();
        }
        ImGui::SameLine();
        if (ImGui::Button("OBJ Pattern...")) {
            ShowSourceObjDialog();
        }

        if (ImGui::Button("Scan Frames")) {
            StartScanFramesLoad(true);
        }
        ImGui::SameLine();
        if (ImGui::Button("Reload Frame")) {
            StartReloadSelectedFrameLoad();
        }

        if (mpt_model_.loaded) {
            ImGui::Text(".MPT frames: %u", mpt_model_.frame_count);
            ImGui::Text("Selected: %s", mpt_model_.path.filename().string().c_str());
        } else {
            ImGui::Text("Frames: %d / %d", static_cast<int>(frame_files_.size()), static_cast<int>(available_frame_count_));
            if (!frame_files_.empty()) {
                ImGui::Text("Selected: %s", frame_files_[static_cast<std::size_t>(selected_frame_)].filename().string().c_str());
            }
        }
        ImGui::TextWrapped("%s", preview_status_.c_str());
        ImGui::Dummy(ImVec2(0.0f, kInputGroupGapY));

        if (ImGui::InputText(".DDS texture", texture_path_.data(), texture_path_.size())) {
            preview_options_.generated_texture_override = false;
            DeletePreviewDdsTexture();
            RefreshTextureInfo();
        }
        if (ImGui::Button("Load .DDS")) {
            ShowTextureDialog();
        }
        ImGui::SameLine();
        const bool can_clear_dds = !BufferText(texture_path_).empty() || dds_texture_ != 0;
        if (!can_clear_dds) {
            ImGui::BeginDisabled();
        }
        if (ImGui::Button("Clear .DDS")) {
            ClearPreviewDdsTextureSelection();
        }
        if (!can_clear_dds) {
            ImGui::EndDisabled();
        }
        ImGui::SameLine();
        if (ImGui::Button("Patch .DDS")) {
            PatchLoadedMptDdsTexture();
        }
        ImGui::TextWrapped("%s", texture_info_.c_str());
        ImGui::Dummy(ImVec2(0.0f, kInputGroupGapY));
        ImGui::InputInt("Ticks/frame", &time_per_frame_);
        ImGui::SameLine();
        if (ImGui::Button("Patch")) {
            PatchLoadedMptTimePerFrame();
        }
        ImGui::InputInt("Max frames", &max_frames_);
        int texture_choice = TextureChoiceIndexFromExponent(texture_size_);
        if (ImGui::BeginCombo("Texture size", kTextureSizeChoices[static_cast<std::size_t>(texture_choice)].label)) {
            for (std::size_t i = 0; i < kTextureSizeChoices.size(); ++i) {
                const bool selected = static_cast<int>(i) == texture_choice;
                const bool choice_enabled =
                    preview_options_.generated_texture_override ||
                    preview_texture_mips_.empty() ||
                    HasActivePreviewTextureMip(kTextureSizeChoices[i].exponent);
                if (!choice_enabled) {
                    ImGui::BeginDisabled();
                }
                if (ImGui::Selectable(kTextureSizeChoices[i].label, selected) && choice_enabled) {
                    texture_size_ = kTextureSizeChoices[i].exponent;
                    texture_choice = static_cast<int>(i);
                    RefreshTextureInfo();
                }
                if (!choice_enabled) {
                    ImGui::EndDisabled();
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        if (time_per_frame_ < 1) {
            time_per_frame_ = 1;
        }
        if (max_frames_ < 0) {
            max_frames_ = 0;
        }
        if (available_frame_count_ > 0 && max_frames_ > static_cast<int>(available_frame_count_)) {
            max_frames_ = static_cast<int>(available_frame_count_);
        }

        ImGui::Dummy(ImVec2(0.0f, kInputGroupGapY));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, kInputGroupGapY));
        const char *shading_items[] = {"Flat", "Gouraud"};
        int shading_index = static_cast<int>(preview_options_.shading);
        if (ImGui::Combo("Shader", &shading_index, shading_items, 2)) {
            preview_options_.shading = shading_index == 0 ? ShadingMode::Flat : ShadingMode::Gouraud;
        }
        ImGui::Checkbox("Texture", &preview_options_.texture_enabled);
        ImGui::Checkbox("Fallback texture", &preview_options_.fallback_enabled);
        if (mpt_model_.loaded || dds_texture_ != 0) {
            if (ImGui::Checkbox("Use generated texture", &preview_options_.generated_texture_override)) {
                preview_options_.texture_enabled = true;
                preview_options_.fallback_enabled = true;
                if (!preview_options_.generated_texture_override && mpt_model_.loaded &&
                    BufferText(texture_path_).empty() && !mpt_model_.texture_mips.empty() &&
                    !ActivePreviewTextureIsMpt()) {
                    SetActivePreviewTextureMips(mpt_model_.texture_mips, "mpt:" + mpt_model_.path.string());
                }
                RefreshTextureInfo();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Override the loaded texture for preview. Uncheck to restore it. The MPT file is unchanged.");
            }
        }
        int pattern_index = static_cast<int>(preview_options_.fallback_pattern);
        if (ImGui::Combo("Fallback pattern", &pattern_index,
                         kProceduralPatternNames.data(), static_cast<int>(kProceduralPatternNames.size()))) {
            preview_options_.fallback_pattern = static_cast<MaggieProceduralTexturePattern>(pattern_index);
            preview_options_.generated_texture_override = mpt_model_.loaded || dds_texture_ != 0;
            preview_options_.texture_enabled = true;
            preview_options_.fallback_enabled = true;
            RefreshTextureInfo();
        }
        ImGui::Checkbox("Wireframe", &preview_options_.wireframe_enabled);
        ImGui::SameLine();
        ImGui::ColorEdit4(
            "Wire color",
            &preview_options_.wire_color.x,
            ImGuiColorEditFlags_NoInputs |
                ImGuiColorEditFlags_NoLabel |
                ImGuiColorEditFlags_AlphaPreviewHalf);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Wireframe line color");
        }
        ImGui::Checkbox("X-Ray Wire", &preview_options_.xray_wire);
        ImGui::Checkbox("Back-face Culling", &preview_options_.backface_culling);

        ImGui::Dummy(ImVec2(0.0f, kInputGroupGapY));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, kInputGroupGapY));
        ImGui::InputText("Output .MPT", output_path_.data(), output_path_.size());
        if (ImGui::Button("Save As...")) {
            ShowOutputDialog();
        }
        ImGui::SameLine();
        if (ImGui::Button("Default Output")) {
            SetBufferText(output_path_, MaggieDefaultOutputPath(BufferText(input_path_)).string());
        }
        ImGui::SameLine();
        if (ImGui::Button("Use Sample")) {
            SetBufferText(input_path_, "samples/triangle");
            SetBufferText(texture_path_, "");
            RefreshTextureInfo();
            SetBufferText(output_path_, MaggieDefaultOutputPath(BufferText(input_path_)).string());
            StartScanFramesLoad(true);
        }
        if (ImGui::Button("Open .MPT...")) {
            ShowMptDialog();
        }
        ImGui::TextWrapped("%s", mpt_info_.c_str());
        ImGui::Dummy(ImVec2(0.0f, kInputGroupGapY));

        const ConversionSnapshot conversion = GetConversionSnapshot();
        if (conversion.running) {
            ImGui::BeginDisabled();
        }
        if (ImGui::Button("Convert to .MPT", ImVec2(-1.0f, 0.0f))) {
            StartConversionThread();
        }
        if (conversion.running) {
            ImGui::EndDisabled();
        }

        const float total = conversion.progress.total == 0 ? 100.0f : static_cast<float>(conversion.progress.total);
        const float fraction = std::min(1.0f, static_cast<float>(conversion.progress.current) / total);
        ImGui::ProgressBar(fraction, ImVec2(-1.0f, 0.0f), conversion.progress.label.c_str());

        if (!conversion.message.empty()) {
            ImGui::TextWrapped("%s", conversion.message.c_str());
        }
        if (conversion.done && conversion.ok) {
            ImGui::Text("Wrote %llu bytes", static_cast<unsigned long long>(conversion.stats.output_bytes));
            ImGui::Text("Frames %u, vertices %u, indices %u",
                conversion.stats.frame_count,
                conversion.stats.vertex_count,
                conversion.stats.index_count);
        }

        DrawBakeHelperSection();

        ImGui::EndChild();
    }

    void DrawPreviewLoadingOverlay(ImDrawList *draw_list, const ImVec2 &canvas_pos, const ImVec2 &canvas_size)
    {
        const PreviewLoadSnapshot loading = GetPreviewLoadSnapshot();
        if (!loading.running) {
            return;
        }

        const ImVec2 canvas_max(canvas_pos.x + canvas_size.x, canvas_pos.y + canvas_size.y);
        draw_list->AddRectFilled(canvas_pos, canvas_max, IM_COL32(0, 0, 0, 118));

        const float panel_width = std::max(220.0f, std::min(canvas_size.x - 36.0f, 520.0f));
        const float panel_height = 78.0f;
        const ImVec2 panel_pos(
            canvas_pos.x + (canvas_size.x - panel_width) * 0.5f,
            canvas_pos.y + (canvas_size.y - panel_height) * 0.5f);
        const ImVec2 panel_max(panel_pos.x + panel_width, panel_pos.y + panel_height);
        const ImU32 panel_bg = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_PopupBg));
        const ImU32 panel_border = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_Border));
        const ImU32 text_color = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_Text));
        const ImU32 bar_bg = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        const ImU32 bar_fill = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));

        draw_list->AddRectFilled(panel_pos, panel_max, panel_bg, 6.0f);
        draw_list->AddRect(panel_pos, panel_max, panel_border, 6.0f);

        const std::string label = loading.label.empty() ? "Loading preview..." : loading.label;
        const ImVec2 label_size = ImGui::CalcTextSize(label.c_str());
        draw_list->AddText(
            ImVec2(panel_pos.x + (panel_width - label_size.x) * 0.5f, panel_pos.y + 15.0f),
            text_color,
            label.c_str());

        const ImVec2 bar_pos(panel_pos.x + 22.0f, panel_pos.y + 48.0f);
        const ImVec2 bar_size(panel_width - 44.0f, 12.0f);
        const ImVec2 bar_max(bar_pos.x + bar_size.x, bar_pos.y + bar_size.y);
        draw_list->AddRectFilled(bar_pos, bar_max, bar_bg, 4.0f);

        if (loading.indeterminate) {
            const float segment_width = bar_size.x * 0.28f;
            const float travel = bar_size.x + segment_width;
            const float phase = static_cast<float>(std::fmod(ImGui::GetTime() * 0.85, 1.0));
            const float segment_start = bar_pos.x - segment_width + travel * phase;
            const float segment_end = std::min(bar_max.x, segment_start + segment_width);
            if (segment_end > bar_pos.x) {
                draw_list->AddRectFilled(
                    ImVec2(std::max(bar_pos.x, segment_start), bar_pos.y),
                    ImVec2(segment_end, bar_max.y),
                    bar_fill,
                    4.0f);
            }
        } else {
            const float fill_width = bar_size.x * Clamp01(loading.fraction);
            draw_list->AddRectFilled(
                bar_pos,
                ImVec2(bar_pos.x + fill_width, bar_max.y),
                bar_fill,
                4.0f);
        }
    }

    void DrawPreviewPanel()
    {
        ImGui::BeginChild("preview_root", ImVec2(0.0f, 0.0f), false);

        DrawTimeline();

        ImVec2 canvas_size = ImGui::GetContentRegionAvail();
        canvas_size.y = std::max(canvas_size.y, 300.0f);
        canvas_size.x = std::max(canvas_size.x, 300.0f);

        const ImVec2 canvas_pos = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("preview_canvas", canvas_size, ImGuiButtonFlags_MouseButtonLeft);

        if (ImGui::IsItemHovered()) {
            const float wheel = ImGui::GetIO().MouseWheel;
            if (wheel != 0.0f) {
                distance_scale_ = std::max(0.25f, std::min(6.0f, distance_scale_ - wheel * 0.08f));
            }
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            const ImVec2 delta = ImGui::GetIO().MouseDelta;
            yaw_ = WrapDegrees(yaw_ + delta.x * 0.35f);
            pitch_ = WrapDegrees(pitch_ + delta.y * 0.35f);
        }

        ImDrawList *draw_list = ImGui::GetWindowDrawList();
        const ImVec2 canvas_max(canvas_pos.x + canvas_size.x, canvas_pos.y + canvas_size.y);
        draw_list->AddRectFilled(canvas_pos, canvas_max, IM_COL32(15, 17, 20, 255));
        if (preview_mesh_.triangles.empty()) {
            draw_list->AddText(ImVec2(canvas_pos.x + 18.0f, canvas_pos.y + 18.0f), IM_COL32(205, 211, 218, 255), preview_status_.c_str());
        } else {
            preview_job_.window = window_;
            preview_job_.mesh = &preview_mesh_;
            preview_job_.options = preview_options_;
            preview_job_.checker_texture = checker_texture_;
            preview_job_.dds_texture = dds_texture_;
            preview_job_.top_left = canvas_pos;
            preview_job_.size = canvas_size;
            preview_job_.yaw = yaw_;
            preview_job_.pitch = pitch_;
            preview_job_.distance_scale = distance_scale_;
            preview_job_.ui_theme = ui_theme_;
            draw_list->AddCallback(PreviewDrawCallback, &preview_job_);
            draw_list->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
        }
        DrawPreviewLoadingOverlay(draw_list, canvas_pos, canvas_size);
        draw_list->AddRect(canvas_pos, canvas_max, IM_COL32(73, 82, 92, 255));

        ImGui::EndChild();
    }

    void DrawTimeline()
    {
        ImGui::BeginChild("timeline", ImVec2(0.0f, 86.0f), true);
        const std::size_t frame_count = PreviewFrameCount();
        const int frame_count_int = static_cast<int>(frame_count);
        const bool preview_loading = IsPreviewLoading();
        if (preview_loading) {
            ImGui::BeginDisabled();
        }

        auto boundary_button = [](const char *label, bool disabled) {
            if (disabled) {
                ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 0.5f);
                ImGui::BeginDisabled();
            }

            const bool clicked = ImGui::Button(label);

            if (disabled) {
                ImGui::EndDisabled();
                ImGui::PopStyleVar();
            }
            return clicked && !disabled;
        };

        if (ImGui::Button("First")) {
            selected_frame_ = 0;
            ResetPlaybackClockToSelectedFrame();
            LoadSelectedFrame();
        }
        ImGui::SameLine();
        if (boundary_button("Prev", frame_count == 0 || selected_frame_ <= 0)) {
            selected_frame_--;
            ResetPlaybackClockToSelectedFrame();
            LoadSelectedFrame();
        }
        ImGui::SameLine();
        if (ImGui::Button(playing_ ? "Pause" : "Play")) {
            playing_ = !playing_;
            if (playing_) {
                ResetPlaybackClockToSelectedFrame();
            }
        }
        ImGui::SameLine();
        if (boundary_button("Next", frame_count == 0 || selected_frame_ >= frame_count_int - 1)) {
            selected_frame_++;
            ResetPlaybackClockToSelectedFrame();
            LoadSelectedFrame();
        }
        ImGui::SameLine();
        if (ImGui::Button("Last") && frame_count != 0) {
            selected_frame_ = frame_count_int - 1;
            ResetPlaybackClockToSelectedFrame();
            LoadSelectedFrame();
        }
        ImGui::SameLine();
        ImGui::Text("Frame %d / %d", frame_count == 0 ? 0 : selected_frame_ + 1, frame_count_int);

        const char *timeline_label = "Timeline";
        const ImGuiStyle &style = ImGui::GetStyle();
        const float timeline_label_width = ImGui::CalcTextSize(timeline_label).x;
        const float timeline_width =
            std::max(1.0f, ImGui::GetContentRegionAvail().x - timeline_label_width - style.ItemInnerSpacing.x - 10.0f);

        if (frame_count != 0) {
            int slider_value = selected_frame_;
            ImGui::SetNextItemWidth(timeline_width);
            if (ImGui::SliderInt(timeline_label, &slider_value, 0, frame_count_int - 1)) {
                selected_frame_ = slider_value;
                ResetPlaybackClockToSelectedFrame();
                LoadSelectedFrame();
            }
        } else {
            int empty_value = 0;
            ImGui::BeginDisabled();
            ImGui::SetNextItemWidth(timeline_width);
            ImGui::SliderInt(timeline_label, &empty_value, 0, 0);
            ImGui::EndDisabled();
        }

        if (preview_loading) {
            ImGui::EndDisabled();
        }
        ImGui::EndChild();
    }

    void UpdatePlayback(float delta_time)
    {
        const std::size_t frame_count = PreviewFrameCount();
        const std::size_t playable_frame_count = PlayableFrameCount(frame_count);
        if (!playing_ || playable_frame_count == 0 || IsPreviewLoading()) {
            return;
        }

        const int ticks_per_frame = CurrentTicksPerFrame();
        if (playback_active_ticks_per_frame_ == 0) {
            playback_active_ticks_per_frame_ = ticks_per_frame;
        } else if (playback_active_ticks_per_frame_ != ticks_per_frame) {
            playback_active_ticks_per_frame_ = ticks_per_frame;
            playback_tick_accumulator_ =
                static_cast<double>(std::max(selected_frame_, 0)) *
                static_cast<double>(ticks_per_frame);
        }

        playback_tick_accumulator_ += static_cast<double>(delta_time) * kPreviewTicksPerSecond;
        const auto time_ticks = static_cast<std::uint64_t>(playback_tick_accumulator_);
        const auto frame_index = static_cast<int>(
            (time_ticks / static_cast<std::uint64_t>(ticks_per_frame)) %
            static_cast<std::uint64_t>(playable_frame_count));

        if (frame_index != selected_frame_) {
            selected_frame_ = frame_index;
            LoadSelectedFrame();
        }
    }

    void RefreshObjSequenceStableBounds()
    {
        obj_sequence_has_stable_bounds_ = false;
        obj_sequence_stable_center_ = {};
        obj_sequence_stable_radius_ = 1.0f;

        if (frame_files_.empty()) {
            return;
        }

        Vec3 bounds_min{};
        Vec3 bounds_max{};
        bool started = false;
        for (const auto &frame_file : frame_files_) {
            ReadObjPositionBounds(frame_file, bounds_min, bounds_max, started);
        }

        ObjMesh bounds_mesh;
        ApplyPreviewBounds(bounds_mesh, bounds_min, bounds_max);
        obj_sequence_stable_center_ = bounds_mesh.center;
        obj_sequence_stable_radius_ = bounds_mesh.radius;
        obj_sequence_has_stable_bounds_ = started;
    }

    void ApplyObjSequenceStableViewBounds()
    {
        if (!obj_sequence_has_stable_bounds_) {
            return;
        }

        preview_mesh_.center = obj_sequence_stable_center_;
        preview_mesh_.radius = obj_sequence_stable_radius_;
    }

    bool IsPreviewLoading()
    {
        std::lock_guard<std::mutex> lock(preview_load_mutex_);
        return preview_load_snapshot_.running;
    }

    PreviewLoadSnapshot GetPreviewLoadSnapshot()
    {
        std::lock_guard<std::mutex> lock(preview_load_mutex_);
        return preview_load_snapshot_;
    }

    void SetPreviewLoadProgress(float fraction, const std::string &label)
    {
        std::lock_guard<std::mutex> lock(preview_load_mutex_);
        if (!preview_load_snapshot_.running) {
            return;
        }
        preview_load_snapshot_.indeterminate = fraction < 0.0f;
        preview_load_snapshot_.fraction = Clamp01(fraction);
        preview_load_snapshot_.label = label;
    }

    void StartPreviewLoadThread(PreviewLoadKind kind, const std::string &label, std::function<PreviewLoadResult()> worker)
    {
        if (IsPreviewLoading()) {
            preview_status_ = "Preview load already running";
            return;
        }
        if (preview_load_thread_.joinable()) {
            preview_load_thread_.join();
        }

        {
            std::lock_guard<std::mutex> lock(preview_load_mutex_);
            preview_load_result_ = {};
            preview_load_snapshot_ = {};
            preview_load_snapshot_.running = true;
            preview_load_snapshot_.indeterminate = true;
            preview_load_snapshot_.label = label;
        }
        preview_status_ = label;

        preview_load_thread_ = std::thread([this, kind, worker = std::move(worker)]() mutable {
            PreviewLoadResult result;
            try {
                result = worker();
            } catch (const std::exception &error) {
                result.kind = kind;
                result.ok = false;
                result.error = error.what();
            }

            std::lock_guard<std::mutex> lock(preview_load_mutex_);
            preview_load_result_ = std::move(result);
            preview_load_snapshot_.done = true;
            preview_load_snapshot_.indeterminate = false;
            preview_load_snapshot_.fraction = 1.0f;
            preview_load_snapshot_.label = preview_load_result_.ok ? "Done" : "Failed";
        });
    }

    void StopPreviewLoadThread()
    {
        if (preview_load_thread_.joinable()) {
            preview_load_thread_.join();
        }
        std::lock_guard<std::mutex> lock(preview_load_mutex_);
        preview_load_snapshot_ = {};
        preview_load_result_ = {};
    }

    void ApplyPreviewLoadResult()
    {
        PreviewLoadResult result;
        {
            std::lock_guard<std::mutex> lock(preview_load_mutex_);
            if (!preview_load_snapshot_.done) {
                return;
            }
            result = std::move(preview_load_result_);
            preview_load_snapshot_ = {};
        }
        if (preview_load_thread_.joinable()) {
            preview_load_thread_.join();
        }

        switch (result.kind) {
        case PreviewLoadKind::ScanFrames:
            ApplyScanFramesResult(std::move(result));
            break;
        case PreviewLoadKind::LoadMpt:
            ApplyMptLoadResult(std::move(result));
            break;
        case PreviewLoadKind::ReloadFrame:
            ApplyReloadFrameResult(std::move(result));
            break;
        case PreviewLoadKind::None:
        default:
            if (!result.ok) {
                preview_status_ = result.error.empty() ? "Preview load failed" : result.error;
            }
            break;
        }
    }

    void ApplyScanFramesResult(PreviewLoadResult result)
    {
        if (ActivePreviewTextureIsMpt()) DeletePreviewDdsTexture();
        preview_options_.generated_texture_override = false;
        mpt_model_ = {};
        RefreshMptInfo();
        RefreshTextureInfo();
        frame_files_ = std::move(result.frame_files);
        available_frame_count_ = result.available_frame_count;
        max_frames_ = result.max_frames;
        selected_frame_ = result.selected_frame;
        playback_tick_accumulator_ = 0.0;
        playback_active_ticks_per_frame_ = 0;
        playing_ = false;

        if (!result.ok) {
            frame_files_.clear();
            preview_mesh_ = {};
            available_frame_count_ = 0;
            selected_frame_ = 0;
            obj_sequence_has_stable_bounds_ = false;
            preview_status_ = result.error.empty() ? "OBJ scan failed" : result.error;
            return;
        }

        obj_sequence_has_stable_bounds_ = result.obj_sequence_has_stable_bounds;
        obj_sequence_stable_center_ = result.obj_sequence_stable_center;
        obj_sequence_stable_radius_ = result.obj_sequence_stable_radius;
        preview_mesh_ = std::move(result.preview_mesh);
        preview_status_ = result.status;
    }

    void ApplyMptLoadResult(PreviewLoadResult result)
    {
        if (!result.ok) {
            mpt_model_ = {};
            RefreshMptInfo();
            DeletePreviewDdsTexture();
            RefreshTextureInfo();
            preview_mesh_ = {};
            const std::string error_message = result.error.empty() ? std::string("unknown error") : result.error;
            preview_status_ = ".MPT load failed: " + error_message;
            if (IsMptPlayerVersionMismatchMessage(error_message)) {
                ShowMptLoadVersionAlert(error_message);
            }
            return;
        }

        mpt_model_ = std::move(result.mpt_model);
        frame_files_.clear();
        obj_sequence_has_stable_bounds_ = false;
        available_frame_count_ = static_cast<std::size_t>(mpt_model_.frame_count);
        max_frames_ = static_cast<int>(std::min<std::size_t>(available_frame_count_, static_cast<std::size_t>(std::numeric_limits<int>::max())));
        selected_frame_ = result.selected_frame;
        playback_tick_accumulator_ = 0.0;
        playback_active_ticks_per_frame_ = 0;
        playing_ = false;
        time_per_frame_ = static_cast<int>(std::max<std::uint32_t>(mpt_model_.time_per_frame, 1U));
        SetBufferText(output_path_, mpt_model_.path.string());

        RefreshMptEmbeddedPreviewTexture();

        preview_mesh_ = std::move(result.preview_mesh);
        preview_status_ = result.status;
    }

    void ApplyReloadFrameResult(PreviewLoadResult result)
    {
        selected_frame_ = result.selected_frame;
        if (!result.ok) {
            preview_mesh_ = {};
            preview_status_ = result.error.empty() ? "Frame load failed" : result.error;
            return;
        }
        preview_mesh_ = std::move(result.preview_mesh);
        preview_status_ = result.status;
    }

    void StartScanFramesLoad(bool reset_max_frames)
    {
        RefreshTextureInfo();
        const std::filesystem::path input_path = BufferText(input_path_);
        const int requested_max_frames = std::max(max_frames_, 0);

        StartPreviewLoadThread(PreviewLoadKind::ScanFrames, "Scanning OBJ frames", [this, input_path, reset_max_frames, requested_max_frames]() {
            PreviewLoadResult result;
            result.kind = PreviewLoadKind::ScanFrames;
            result.selected_frame = 0;

            SetPreviewLoadProgress(-1.0f, "Collecting OBJ files...");
            result.frame_files = CollectPreviewObjFiles(input_path);
            result.available_frame_count = result.frame_files.size();
            const std::size_t clamped_available = std::min<std::size_t>(
                result.available_frame_count,
                static_cast<std::size_t>(std::numeric_limits<int>::max()));
            result.max_frames = reset_max_frames ? static_cast<int>(clamped_available) : requested_max_frames;

            if (result.max_frames > 0 && result.frame_files.size() > static_cast<std::size_t>(result.max_frames)) {
                result.frame_files.resize(static_cast<std::size_t>(result.max_frames));
            }

            if (result.frame_files.empty()) {
                result.ok = true;
                result.status = "No OBJ frames found";
                SetPreviewLoadProgress(1.0f, "Done");
                return result;
            }

            Vec3 bounds_min{};
            Vec3 bounds_max{};
            bool started = false;
            const std::size_t total = result.frame_files.size();
            const std::size_t progress_stride = std::max<std::size_t>(1, total / 200);
            for (std::size_t i = 0; i < total; ++i) {
                ReadObjPositionBounds(result.frame_files[i], bounds_min, bounds_max, started);
                if (i + 1 == total || (i % progress_stride) == 0) {
                    const float fraction = 0.10f + 0.72f * (static_cast<float>(i + 1) / static_cast<float>(total));
                    SetPreviewLoadProgress(
                        fraction,
                        "Reading OBJ bounds " + std::to_string(i + 1) + " / " + std::to_string(total));
                }
            }

            if (started) {
                ObjMesh bounds_mesh;
                ApplyPreviewBounds(bounds_mesh, bounds_min, bounds_max);
                result.obj_sequence_stable_center = bounds_mesh.center;
                result.obj_sequence_stable_radius = bounds_mesh.radius;
                result.obj_sequence_has_stable_bounds = true;
            }

            SetPreviewLoadProgress(0.88f, "Loading preview frame 1 / " + std::to_string(total));
            result.preview_mesh = LoadObjMesh(result.frame_files.front());
            if (result.obj_sequence_has_stable_bounds) {
                result.preview_mesh.center = result.obj_sequence_stable_center;
                result.preview_mesh.radius = result.obj_sequence_stable_radius;
            }

            result.ok = true;
            result.status =
                "Loaded " + std::to_string(result.frame_files.size()) +
                " / " + std::to_string(result.available_frame_count) +
                " OBJ frame(s)";
            SetPreviewLoadProgress(1.0f, "Done");
            return result;
        });
    }

    void StartMptPreviewLoad(const std::filesystem::path &path)
    {
        StartPreviewLoadThread(PreviewLoadKind::LoadMpt, "Loading .MPT", [this, path]() {
            PreviewLoadResult result;
            result.kind = PreviewLoadKind::LoadMpt;
            result.selected_frame = 0;

            SetPreviewLoadProgress(-1.0f, "Reading .MPT file...");
            std::string error_message;
            if (!LoadMptPreviewModel(path, result.mpt_model, error_message)) {
                result.ok = false;
                result.error = error_message;
                return result;
            }

            if (result.mpt_model.frame_count == 0) {
                result.ok = true;
                result.status = ".MPT has no preview frames";
                SetPreviewLoadProgress(1.0f, "Done");
                return result;
            }

            SetPreviewLoadProgress(0.82f, "Building .MPT preview frame 1 / " + std::to_string(result.mpt_model.frame_count));
            result.preview_mesh = BuildMptFrameMesh(result.mpt_model, 0);
            result.ok = true;
            result.status =
                ".MPT preview: " +
                result.mpt_model.path.filename().string() +
                " frame 1 / " +
                std::to_string(result.mpt_model.frame_count) +
                " (" +
                std::to_string(result.preview_mesh.triangles.size()) +
                " tris)";
            SetPreviewLoadProgress(1.0f, "Done");
            return result;
        });
    }

    void StartReloadSelectedFrameLoad()
    {
        if (mpt_model_.loaded) {
            if (mpt_model_.frame_count == 0) {
                preview_mesh_ = {};
                preview_status_ = ".MPT has no preview frames";
                return;
            }
            selected_frame_ = std::max(0, std::min(selected_frame_, static_cast<int>(mpt_model_.frame_count) - 1));
            const int frame = selected_frame_;
            const MptPreviewModel *model = &mpt_model_;

            StartPreviewLoadThread(PreviewLoadKind::ReloadFrame, "Reloading .MPT frame", [this, model, frame]() {
                PreviewLoadResult result;
                result.kind = PreviewLoadKind::ReloadFrame;
                result.selected_frame = frame;
                SetPreviewLoadProgress(0.35f, "Reloading .MPT frame " + std::to_string(frame + 1));
                result.preview_mesh = BuildMptFrameMesh(*model, static_cast<std::size_t>(frame));
                result.ok = true;
                result.status =
                    ".MPT preview: " +
                    model->path.filename().string() +
                    " frame " +
                    std::to_string(frame + 1) +
                    " / " +
                    std::to_string(model->frame_count) +
                    " (" +
                    std::to_string(result.preview_mesh.triangles.size()) +
                    " tris)";
                SetPreviewLoadProgress(1.0f, "Done");
                return result;
            });
            return;
        }

        if (frame_files_.empty()) {
            preview_mesh_ = {};
            preview_status_ = "No OBJ frames found";
            return;
        }

        selected_frame_ = std::max(0, std::min(selected_frame_, static_cast<int>(frame_files_.size()) - 1));
        const int frame = selected_frame_;
        const std::filesystem::path frame_file = frame_files_[static_cast<std::size_t>(frame)];
        const bool has_stable_bounds = obj_sequence_has_stable_bounds_;
        const Vec3 stable_center = obj_sequence_stable_center_;
        const float stable_radius = obj_sequence_stable_radius_;

        StartPreviewLoadThread(PreviewLoadKind::ReloadFrame, "Reloading OBJ frame", [this, frame, frame_file, has_stable_bounds, stable_center, stable_radius]() {
            PreviewLoadResult result;
            result.kind = PreviewLoadKind::ReloadFrame;
            result.selected_frame = frame;
            SetPreviewLoadProgress(0.35f, "Reloading " + frame_file.filename().string());
            result.preview_mesh = LoadObjMesh(frame_file);
            if (has_stable_bounds) {
                result.preview_mesh.center = stable_center;
                result.preview_mesh.radius = stable_radius;
            }
            result.ok = true;
            result.status =
                "Preview: " +
                frame_file.filename().string() +
                " (" +
                std::to_string(result.preview_mesh.triangles.size()) +
                " tris)";
            SetPreviewLoadProgress(1.0f, "Done");
            return result;
        });
    }

    void ScanFrames(bool reset_max_frames)
    {
        mpt_model_ = {};
        RefreshMptInfo();
        obj_sequence_has_stable_bounds_ = false;
        RefreshTextureInfo();

        try {
            frame_files_ = CollectPreviewObjFiles(BufferText(input_path_));
            available_frame_count_ = frame_files_.size();
            if (reset_max_frames) {
                max_frames_ = static_cast<int>(available_frame_count_);
            }
            if (max_frames_ > 0 && frame_files_.size() > static_cast<std::size_t>(max_frames_)) {
                frame_files_.resize(static_cast<std::size_t>(max_frames_));
            }
            RefreshObjSequenceStableBounds();
            selected_frame_ = 0;
            LoadSelectedFrame();
            preview_status_ =
                "Loaded " + std::to_string(frame_files_.size()) +
                " / " + std::to_string(available_frame_count_) +
                " OBJ frame(s)";
        } catch (const std::exception &error) {
            frame_files_.clear();
            preview_mesh_ = {};
            available_frame_count_ = 0;
            selected_frame_ = 0;
            obj_sequence_has_stable_bounds_ = false;
            preview_status_ = error.what();
        }
    }

    void LoadSelectedFrame()
    {
        if (mpt_model_.loaded) {
            if (mpt_model_.frame_count == 0) {
                preview_mesh_ = {};
                preview_status_ = ".MPT has no preview frames";
                return;
            }

            selected_frame_ = std::max(0, std::min(selected_frame_, static_cast<int>(mpt_model_.frame_count) - 1));
            try {
                preview_mesh_ = BuildMptFrameMesh(mpt_model_, static_cast<std::size_t>(selected_frame_));
                preview_status_ =
                    ".MPT preview: " +
                    mpt_model_.path.filename().string() +
                    " frame " +
                    std::to_string(selected_frame_ + 1) +
                    " / " +
                    std::to_string(mpt_model_.frame_count) +
                    " (" +
                    std::to_string(preview_mesh_.triangles.size()) +
                    " tris)";
            } catch (const std::exception &error) {
                preview_mesh_ = {};
                preview_status_ = error.what();
            }
            return;
        }

        if (frame_files_.empty()) {
            preview_mesh_ = {};
            preview_status_ = "No OBJ frames found";
            return;
        }

        selected_frame_ = std::max(0, std::min(selected_frame_, static_cast<int>(frame_files_.size()) - 1));

        try {
            preview_mesh_ = LoadObjMesh(frame_files_[static_cast<std::size_t>(selected_frame_)]);
            ApplyObjSequenceStableViewBounds();
            preview_status_ =
                "Preview: " +
                frame_files_[static_cast<std::size_t>(selected_frame_)].filename().string() +
                " (" +
                std::to_string(preview_mesh_.triangles.size()) +
                " tris)";
        } catch (const std::exception &error) {
            preview_mesh_ = {};
            preview_status_ = error.what();
        }
    }

    void StartConversionThread()
    {
        StopConversionThread();

        MaggieStreamConvertOptions options;
        options.input_path = BufferText(input_path_);
        options.texture_path = BufferText(texture_path_);
        options.output_path = BufferText(output_path_);
        options.time_per_frame = static_cast<std::uint32_t>(std::max(time_per_frame_, 1));
        options.max_frames = static_cast<std::uint32_t>(std::max(max_frames_, 0));
        options.fallback_pattern = preview_options_.fallback_pattern;
        // DDS mip selection is an inspection-only preview control; conversion embeds
        // the DDS top level and lets the converter validate/infer its real size.
        options.texture_width = options.texture_path.empty() ? TextureWidthFromGuiValue(texture_size_) : 0U;
        options.verbose = false;

        if (options.output_path.empty()) {
            options.output_path = MaggieDefaultOutputPath(options.input_path);
        }

        {
            std::lock_guard<std::mutex> lock(conversion_mutex_);
            conversion_snapshot_ = {};
            conversion_snapshot_.running = true;
            conversion_snapshot_.progress.current = 0;
            conversion_snapshot_.progress.total = 100;
            conversion_snapshot_.progress.label = "Starting";
            conversion_snapshot_.message = "Conversion running";
        }

        options.progress = [this](const MaggieStreamProgress &progress) {
            std::lock_guard<std::mutex> lock(conversion_mutex_);
            conversion_snapshot_.progress = progress;
        };

        conversion_thread_ = std::thread([this, options]() {
            MaggieStreamConvertStats stats;
            std::string error_message;
            const bool ok = MaggieConvertStream(options, stats, error_message);

            std::lock_guard<std::mutex> lock(conversion_mutex_);
            conversion_snapshot_.running = false;
            conversion_snapshot_.done = true;
            conversion_snapshot_.ok = ok;
            conversion_snapshot_.stats = stats;
            conversion_snapshot_.progress.current = 100;
            conversion_snapshot_.progress.total = 100;
            conversion_snapshot_.progress.label = ok ? "Done" : "Failed";
            conversion_snapshot_.message = ok ? "Conversion complete" : "Conversion failed: " + error_message;
        });
    }

    void StopConversionThread()
    {
        if (conversion_thread_.joinable()) {
            conversion_thread_.join();
        }
    }

    ConversionSnapshot GetConversionSnapshot()
    {
        std::lock_guard<std::mutex> lock(conversion_mutex_);
        return conversion_snapshot_;
    }

    SDL_Window *window_ = nullptr;
    SDL_GLContext gl_context_ = nullptr;
    bool sdl_initialized_ = false;
    bool imgui_created_ = false;
    GLuint checker_texture_ = 0;
    GLuint dds_texture_ = 0;
    int checker_texture_base_level_ = -1;
    MaggieProceduralTexturePattern checker_texture_pattern_ = MaggieProceduralTexturePattern::Checkerboard;

    std::array<char, kPathBufferSize> input_path_{};
    std::array<char, kPathBufferSize> texture_path_{};
    std::array<char, kPathBufferSize> output_path_{};
    std::array<char, kPathBufferSize> blender_path_{};
    std::array<char, kPathBufferSize> bake_fbx_path_{};
    std::array<char, kPathBufferSize> bake_output_folder_{};
    std::array<char, kPathBufferSize> bake_prefix_{};
    std::array<char, kPathBufferSize> bake_objects_{};
    std::array<char, kCommandBufferSize> bake_command_buffer_{};
    std::string texture_info_;
    std::string mpt_info_ = "No .MPT loaded.";
    std::string loaded_dds_texture_path_;
    std::vector<PreviewTextureMip> preview_texture_mips_;
    int time_per_frame_ = 2;
    int max_frames_ = 0;
    int texture_size_ = 9;
    int loaded_preview_texture_exponent_ = -1;
    int bake_start_frame_ = 1;
    int bake_end_frame_ = 120;
    int bake_step_ = 1;
    int bake_zero_pad_ = 4;
    int bake_forward_axis_ = 5;
    int bake_up_axis_ = 1;
    float bake_scale_ = 1.0f;
    bool bake_list_objects_ = false;
    bool bake_no_topology_check_ = false;
    bool bake_strict_topology_check_ = false;
    bool bake_verbose_ = false;
    int ui_theme_ = 0;
    std::string bake_command_;
    std::string bake_status_;
    bool preferences_ready_ = false;

    PreviewOptions preview_options_;
    PreviewRenderJob preview_job_;
    ObjMesh preview_mesh_;
    std::vector<std::filesystem::path> frame_files_;
    std::size_t available_frame_count_ = 0;
    std::string preview_status_ = "No OBJ frames loaded";
    int selected_frame_ = 0;
    bool playing_ = false;
    double playback_tick_accumulator_ = 0.0;
    int playback_active_ticks_per_frame_ = 0;
    float yaw_ = 32.0f;
    float pitch_ = -18.0f;
    float distance_scale_ = 1.25f;
    bool obj_sequence_has_stable_bounds_ = false;
    Vec3 obj_sequence_stable_center_{};
    float obj_sequence_stable_radius_ = 1.0f;
    float left_panel_width_ = 390.0f;

    DialogRequest source_folder_request_;
    DialogRequest source_obj_request_;
    DialogRequest output_request_;
    DialogRequest texture_request_;
    DialogRequest mpt_request_;
    DialogRequest blender_request_;
    DialogRequest bake_fbx_request_;
    DialogRequest bake_output_request_;
    std::mutex dialog_mutex_;
    std::vector<PendingDialogResult> pending_dialog_results_;
    std::string source_dialog_default_location_;
    std::string output_dialog_default_location_;
    std::string texture_dialog_default_location_;
    std::string mpt_dialog_default_location_;
    std::string blender_dialog_default_location_;
    std::string bake_fbx_dialog_default_location_;
    std::string bake_output_dialog_default_location_;
    MptPreviewModel mpt_model_;

    std::thread preview_load_thread_;
    std::mutex preview_load_mutex_;
    PreviewLoadSnapshot preview_load_snapshot_;
    PreviewLoadResult preview_load_result_;

    std::thread conversion_thread_;
    std::mutex conversion_mutex_;
    ConversionSnapshot conversion_snapshot_;
    std::thread bake_probe_thread_;
    std::mutex bake_probe_mutex_;
    BakeProbeSnapshot bake_probe_snapshot_;
    bool bake_probe_applied_ = true;
};
}

int main(int, char **)
{
    GuiApp app;
    if (!app.Init()) {
        return 1;
    }

    app.Run();
    return 0;
}
