#include "ObjSequence.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace maggie_stream
{
namespace
{
void ReportProgress(
    const MaggieStreamConvertOptions &options,
    std::uint32_t current,
    const std::string &label)
{
    if (options.progress) {
        MaggieStreamProgress progress;
        progress.current = std::min<std::uint32_t>(current, 100);
        progress.total = 100;
        progress.label = label;
        options.progress(progress);
    }
}

std::uint32_t ScaleProgress(
    std::size_t current,
    std::size_t total,
    std::uint32_t range_start,
    std::uint32_t range_end)
{
    if (total == 0) {
        return range_end;
    }

    return range_start + static_cast<std::uint32_t>(
        ((range_end - range_start) * current) / total);
}

Vec3 ParseVec3(const std::string &line, const std::string &source)
{
    Vec3 value;
    std::istringstream stream(line);

    if (!(stream >> value.x >> value.y >> value.z)) {
        throw std::runtime_error("invalid vec3 in " + source + ": " + line);
    }

    return value;
}

Vec3 ParseVec2AsVec3(const std::string &line, const std::string &source)
{
    Vec3 value;
    std::istringstream stream(line);

    if (!(stream >> value.x >> value.y)) {
        throw std::runtime_error("invalid texcoord in " + source + ": " + line);
    }

    stream >> value.z;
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

IndexedVertex ParseFaceToken(
    const std::string &token,
    int position_count,
    int texcoord_count,
    int normal_count)
{
    IndexedVertex vertex;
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

std::vector<IndexedVertex> ParseFace(
    const std::string &line,
    int position_count,
    int texcoord_count,
    int normal_count)
{
    std::vector<IndexedVertex> face;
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

void LoadBaseFrame(KeyFrameModel &model, const std::filesystem::path &filename)
{
    std::ifstream file(filename);
    std::string line;

    if (!file) {
        throw std::runtime_error("can't open base OBJ: " + filename.string());
    }

    model.positions.emplace_back();
    auto &positions = model.positions.back();

    while (std::getline(file, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == '#') {
            continue;
        }

        if (StartsWith(line, "v ")) {
            positions.push_back(ParseVec3(Trim(line.substr(2)), filename.string()));
        } else if (StartsWith(line, "vt ")) {
            model.texcoords.push_back(ParseVec2AsVec3(Trim(line.substr(3)), filename.string()));
        } else if (StartsWith(line, "f ")) {
            const auto face = ParseFace(
                Trim(line.substr(2)),
                static_cast<int>(positions.size()),
                static_cast<int>(model.texcoords.size()),
                0);

            for (std::size_t i = 1; i + 1 < face.size(); ++i) {
                model.index_vertices.push_back(face[0]);
                model.index_vertices.push_back(face[i + 1]);
                model.index_vertices.push_back(face[i]);
            }
        }
    }

    if (positions.empty()) {
        throw std::runtime_error("base OBJ has no positions: " + filename.string());
    }
    if (model.index_vertices.empty()) {
        throw std::runtime_error("base OBJ has no faces: " + filename.string());
    }
}

void AddKeyFrame(KeyFrameModel &model, const std::filesystem::path &filename)
{
    std::ifstream file(filename);
    std::string line;

    if (!file) {
        throw std::runtime_error("can't open keyframe OBJ: " + filename.string());
    }

    model.positions.emplace_back();
    auto &positions = model.positions.back();

    while (std::getline(file, line)) {
        line = Trim(line);
        if (StartsWith(line, "v ")) {
            positions.push_back(ParseVec3(Trim(line.substr(2)), filename.string()));
        }
    }

    if (positions.empty()) {
        throw std::runtime_error("keyframe OBJ has no positions: " + filename.string());
    }
}
}

std::vector<std::filesystem::path> CollectObjFiles(const std::filesystem::path &input_path)
{
    std::vector<std::filesystem::path> filenames;
    std::filesystem::path search_dir = input_path;
    std::string filename_pattern;
    bool use_pattern = false;

    if (std::filesystem::is_directory(input_path)) {
        filename_pattern = "*.obj";
        use_pattern = false;
    } else {
        filename_pattern = input_path.filename().string();
        use_pattern = HasWildcard(filename_pattern);
        search_dir = input_path.parent_path();

        if (!use_pattern) {
            throw std::runtime_error("input path is not a folder or filename pattern: " + input_path.string());
        }
        if (search_dir.empty()) {
            search_dir = ".";
        }
        if (HasWildcard(search_dir.string())) {
            throw std::runtime_error("wildcards are only supported in the filename: " + input_path.string());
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

KeyFrameModel LoadKeyFrameModel(
    const std::filesystem::path &input_path,
    const MaggieStreamConvertOptions &options)
{
    KeyFrameModel model;

    ReportProgress(options, 0, "Scanning OBJ frames");
    auto filenames = CollectObjFiles(input_path);

    if (options.max_frames != 0 && filenames.size() > options.max_frames) {
        filenames.resize(options.max_frames);
    }

    if (filenames.size() < 2) {
        throw std::runtime_error("need at least two matching .obj frames for " + input_path.string());
    }

    model.positions.reserve(filenames.size());
    ReportProgress(options, 0, "Loading frame 1/" + std::to_string(filenames.size()));
    LoadBaseFrame(model, filenames[0]);
    ReportProgress(
        options,
        ScaleProgress(1, filenames.size(), 0, 100),
        "Loaded frame 1/" + std::to_string(filenames.size()));

    for (std::size_t i = 1; i < filenames.size(); ++i) {
        ReportProgress(
            options,
            ScaleProgress(i, filenames.size(), 0, 100),
            "Loading frame " + std::to_string(i + 1) + "/" + std::to_string(filenames.size()));
        AddKeyFrame(model, filenames[i]);
        if (model.positions.back().size() != model.positions.front().size()) {
            std::ostringstream message;
            message
                << "keyframe vertex count mismatch in " << filenames[i].string()
                << " (expected " << model.positions.front().size()
                << ", got " << model.positions.back().size() << ")";
            throw std::runtime_error(message.str());
        }
        ReportProgress(
            options,
            ScaleProgress(i + 1, filenames.size(), 0, 100),
            "Loaded frame " + std::to_string(i + 1) + "/" + std::to_string(filenames.size()));
    }

    return model;
}
}
