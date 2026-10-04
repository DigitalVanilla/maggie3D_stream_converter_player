#include "MptStreamWriter.h"

#include <cstdint>
#include <map>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace maggie_stream
{
namespace
{
void ValidateIndexedVertex(const IndexedVertex &vertex, const KeyFrameModel &model)
{
    if (vertex.pos < 0 || vertex.pos >= static_cast<int>(model.positions.front().size())) {
        throw std::runtime_error("face position index is out of range");
    }
    if (vertex.texcoord >= static_cast<int>(model.texcoords.size())) {
        throw std::runtime_error("face texcoord index is out of range");
    }
}

void CalculateNormals(KeyFrameModel &model)
{
    for (auto &vertex : model.index_vertices) {
        ValidateIndexedVertex(vertex, model);
        vertex.normal = vertex.pos;
    }

    model.normals.resize(model.positions.size());

    for (std::size_t frame_index = 0; frame_index < model.positions.size(); ++frame_index) {
        auto &frame_normals = model.normals[frame_index];
        frame_normals.assign(model.positions[frame_index].size(), {});

        for (std::size_t index = 0; index + 2 < model.index_vertices.size(); index += 3) {
            const int a = model.index_vertices[index + 0].pos;
            const int b = model.index_vertices[index + 1].pos;
            const int c = model.index_vertices[index + 2].pos;

            const Vec3 edge0 = Sub(model.positions[frame_index][b], model.positions[frame_index][a]);
            const Vec3 edge1 = Sub(model.positions[frame_index][c], model.positions[frame_index][a]);
            const Vec3 normal = Cross(edge0, edge1);

            AddTo(frame_normals[a], normal);
            AddTo(frame_normals[b], normal);
            AddTo(frame_normals[c], normal);
        }

        for (auto &normal : frame_normals) {
            normal = NormalizeOrFallback(normal);
        }
    }
}
}

std::vector<std::uint8_t> BuildMptStreamData(
    KeyFrameModel &model,
    std::uint32_t time_per_frame,
    MaggieStreamConvertStats &stats)
{
    std::vector<std::uint8_t> data;
    std::map<IndexedVertex, std::uint32_t> vertex_map;
    std::vector<IndexedVertex> unique_vertices;
    std::vector<int> remap_positions;
    std::vector<Vec3> diffs;
    Vec3 bounds_min;
    Vec3 bounds_max;

    CalculateNormals(model);

    for (std::size_t frame_index = 0; frame_index < model.positions.size(); ++frame_index) {
        for (std::size_t vertex_index = 0; vertex_index < model.positions[frame_index].size(); ++vertex_index) {
            diffs.push_back(Sub(model.positions[frame_index][vertex_index], model.positions[0][vertex_index]));
        }
    }

    bounds_min = diffs.front();
    bounds_max = diffs.front();
    for (const auto &diff : diffs) {
        ExpandAabb(bounds_min, bounds_max, diff);
    }

    model.indices.clear();
    for (const auto &indexed_vertex : model.index_vertices) {
        auto found = vertex_map.find(indexed_vertex);

        if (found == vertex_map.end()) {
            const std::uint32_t new_index = static_cast<std::uint32_t>(unique_vertices.size());
            found = vertex_map.emplace(indexed_vertex, new_index).first;
            unique_vertices.push_back(indexed_vertex);
            remap_positions.push_back(indexed_vertex.pos);
        }

        model.indices.push_back(found->second);
    }

    if (unique_vertices.empty() || model.indices.empty()) {
        throw std::runtime_error("stream has no geometry");
    }
    if (unique_vertices.size() > kMaxIndexedVertices) {
        std::ostringstream message;
        message
            << "too many unique vertices for 16-bit Maggie stream indices"
            << " (max " << kMaxIndexedVertices
            << ", got " << unique_vertices.size() << ")";
        throw std::runtime_error(message.str());
    }
    if (model.indices.size() > 0xffffU) {
        throw std::runtime_error("too many indices for Maggie stream");
    }

    const std::uint32_t frame_count = static_cast<std::uint32_t>(model.positions.size());
    const std::uint32_t vertex_count = static_cast<std::uint32_t>(unique_vertices.size());
    const std::uint32_t index_count = static_cast<std::uint32_t>(model.indices.size());
    const Vec3 bounds_size = Sub(bounds_max, bounds_min);

    WriteFourCC(data, "MRPH");
    WriteU32BE(data, MaggieStreamMptFormatVersion());
    WriteU32BE(data, MaggieStreamMptMinPlayerVersion());
    WriteU32BE(data, time_per_frame);
    WriteU32BE(data, frame_count);
    WriteU32BE(data, vertex_count);
    WriteU32BE(data, index_count);
    WriteVec3f(data, bounds_size);
    WriteVec3f(data, bounds_min);

    for (const auto &indexed_vertex : unique_vertices) {
        StreamVertex vertex;
        vertex.pos = model.positions[0][indexed_vertex.pos];
        if (indexed_vertex.texcoord >= 0) {
            vertex.uv.x = model.texcoords[indexed_vertex.texcoord].x;
            vertex.uv.y = 1.0f - model.texcoords[indexed_vertex.texcoord].y;
        }

        WriteVec3f(data, vertex.pos);
        WriteVec2f(data, vertex.uv);
    }

    for (const auto index : model.indices) {
        WriteU16BE(data, static_cast<std::uint16_t>(index));
    }

    for (std::uint32_t frame_index = 0; frame_index < frame_count; ++frame_index) {
        for (std::uint32_t vertex_index = 0; vertex_index < vertex_count; ++vertex_index) {
            const int source_pos = remap_positions[vertex_index];
            const Vec3 diff = Sub(model.positions[frame_index][source_pos], model.positions[0][source_pos]);
            WriteVec3f(data, diff);
        }

        for (std::uint32_t vertex_index = 0; vertex_index < vertex_count; ++vertex_index) {
            const int source_pos = remap_positions[vertex_index];
            WriteVec3b(data, model.normals[frame_index][source_pos]);
        }
    }

    stats.frame_count = frame_count;
    stats.vertex_count = vertex_count;
    stats.index_count = index_count;

    return data;
}
}
