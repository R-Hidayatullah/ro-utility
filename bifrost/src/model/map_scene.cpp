#include "model/map_scene.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace mapscene {
namespace {

// A whole map can run to tens of millions of triangles once every instance is
// expanded. This ceiling keeps one buffer inside a few hundred megabytes; the
// scene reports when it stops early rather than silently dropping geometry.
constexpr std::size_t kMaxVertices = 6u * 1000u * 1000u;

constexpr float kPi = 3.14159265358979323846f;

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// Face normal from three positions, in the winding they are emitted.
void face_normal(const float a[3], const float b[3], const float c[3], float out[3]) {
    const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    out[0] = u[1] * w[2] - u[2] * w[1];
    out[1] = u[2] * w[0] - u[0] * w[2];
    out[2] = u[0] * w[1] - u[1] * w[0];
    mesh::normalize3(out);
}

// Emits the two triangles of a quad given as south-west, south-east,
// north-west, north-east, with the matching corner of the tile's UVs.
void emit_quad(std::vector<mesh::Vertex>& out, const float p[4][3], const float u[4],
               const float v[4]) {
    static const int kOrder[6] = {0, 1, 2, 2, 1, 3};
    float n0[3], n1[3];
    face_normal(p[0], p[1], p[2], n0);
    face_normal(p[2], p[1], p[3], n1);
    for (int i = 0; i < 6; ++i) {
        const int c = kOrder[i];
        mesh::Vertex gv{};
        gv.pos[0] = p[c][0];
        gv.pos[1] = p[c][1];
        gv.pos[2] = p[c][2];
        const float* n = (i < 3) ? n0 : n1;
        gv.normal[0] = n[0];
        gv.normal[1] = n[1];
        gv.normal[2] = n[2];
        gv.uv[0] = u[c];
        gv.uv[1] = v[c];
        out.push_back(gv);
    }
}

// The transform that puts one RSW placement into world space. Rotations are
// degrees about Z, then X, then Y, which is the order the client applies.
mesh::Mat4 placement_transform(const rsw::ModelPlacement& p, float half_x, float half_z) {
    const float to_rad = kPi / 180.0f;
    mesh::Mat4 m = mesh::scaling(p.scale.x, p.scale.y, p.scale.z);
    m = mesh::multiply(m, mesh::rotation(p.rotation.z * to_rad, 0, 0, 1));
    m = mesh::multiply(m, mesh::rotation(p.rotation.x * to_rad, 1, 0, 0));
    m = mesh::multiply(m, mesh::rotation(p.rotation.y * to_rad, 0, 1, 0));
    // Stored positions are relative to the centre of the ground, and y grows
    // downward in the client's axes.
    m = mesh::multiply(m, mesh::translation(p.position.x + half_x, -p.position.y,
                                            p.position.z + half_z));
    return m;
}

} // namespace

bool build(const gnd::Ground& ground, const rsw::World& world, const Loader& loader,
           Scene& scene, std::wstring& error) {
    scene = Scene{};

    if (ground.empty()) {
        error = L"The ground mesh has no cells.";
        return false;
    }

    // --- textures ----------------------------------------------------------
    // The ground's own come first, so a terrain face's bucket is its texture
    // index unchanged. Each distinct model then appends its own block.
    for (const std::string& t : ground.textures)
        scene.textures.push_back("data\\texture\\" + t);
    const std::size_t ground_textures = scene.textures.size();

    // Load each distinct model once, remembering where its textures landed.
    struct Loaded {
        rsm::Model model;
        std::size_t bucket_base = 0;
        bool ok = false;
        int animated = -1;   // index into scene.animated_models, -1 when static
    };
    std::unordered_map<std::string, Loaded> models;

    for (const rsw::ModelPlacement& p : world.models) {
        if (p.model_file.empty()) continue;
        const std::string key = lower(p.model_file);
        if (models.count(key)) continue;

        Loaded entry;
        std::vector<std::uint8_t> bytes;
        std::wstring parse_error;
        if (loader("data\\model\\" + p.model_file, bytes) && !bytes.empty() &&
            rsm::parse(bytes, entry.model, parse_error)) {
            entry.ok = true;
            entry.bucket_base = scene.textures.size();
            for (const std::string& t : entry.model.textures)
                scene.textures.push_back("data\\texture\\" + t);
            // One trailing slot for faces that name no texture.
            scene.textures.push_back(std::string());
            if (mesh::is_animated(entry.model)) {
                entry.animated = static_cast<int>(scene.animated_models.size());
                scene.animated_models.push_back(entry.model);
            }
        }
        models.emplace(key, std::move(entry));
    }
    scene.distinct_models = models.size();

    scene.ambient[0] = world.ambient[0];
    scene.ambient[1] = world.ambient[1];
    scene.ambient[2] = world.ambient[2];
    scene.diffuse[0] = world.diffuse[0];
    scene.diffuse[1] = world.diffuse[1];
    scene.diffuse[2] = world.diffuse[2];

    // A trailing bucket for terrain faces whose tile points at no texture.
    const std::size_t untextured = scene.textures.size();
    std::vector<std::vector<mesh::Vertex>> buckets(untextured + 1);

    // --- ground ------------------------------------------------------------
    const float zoom = (ground.zoom > 0.01f) ? ground.zoom : 10.0f;
    for (std::int32_t y = 0; y < ground.height; ++y) {
        for (std::int32_t x = 0; x < ground.width; ++x) {
            const gnd::Cell& cell = *ground.at(x, y);
            const float x0 = x * zoom, x1 = (x + 1) * zoom;
            const float z0 = y * zoom, z1 = (y + 1) * zoom;

            const auto tile_bucket = [&](std::int32_t index, const gnd::Tile*& tile) {
                if (index < 0 || static_cast<std::size_t>(index) >= ground.tiles.size())
                    return untextured;
                tile = &ground.tiles[static_cast<std::size_t>(index)];
                return (tile->texture < ground_textures) ? static_cast<std::size_t>(tile->texture)
                                                         : untextured;
            };

            // Top face. Heights are stored growing downward, so they negate.
            if (cell.tile_up >= 0) {
                const gnd::Tile* t = nullptr;
                const std::size_t b = tile_bucket(cell.tile_up, t);
                if (t) {
                    const float p[4][3] = {{x0, -cell.height[0], z0},
                                           {x1, -cell.height[1], z0},
                                           {x0, -cell.height[2], z1},
                                           {x1, -cell.height[3], z1}};
                    emit_quad(buckets[b], p, t->u, t->v);
                    scene.terrain_triangles += 2;
                }
            }

            // Wall facing north, raised against the cell one row further on.
            if (cell.tile_north >= 0) {
                const gnd::Cell* n = ground.at(x, y + 1);
                const gnd::Tile* t = nullptr;
                const std::size_t b = tile_bucket(cell.tile_north, t);
                if (t && n) {
                    const float p[4][3] = {{x0, -cell.height[2], z1},
                                           {x1, -cell.height[3], z1},
                                           {x0, -n->height[0], z1},
                                           {x1, -n->height[1], z1}};
                    emit_quad(buckets[b], p, t->u, t->v);
                    scene.terrain_triangles += 2;
                }
            }

            // Wall facing east, raised against the next column.
            if (cell.tile_east >= 0) {
                const gnd::Cell* n = ground.at(x + 1, y);
                const gnd::Tile* t = nullptr;
                const std::size_t b = tile_bucket(cell.tile_east, t);
                if (t && n) {
                    const float p[4][3] = {{x1, -cell.height[1], z0},
                                           {x1, -cell.height[3], z1},
                                           {x1, -n->height[0], z0},
                                           {x1, -n->height[2], z1}};
                    emit_quad(buckets[b], p, t->u, t->v);
                    scene.terrain_triangles += 2;
                }
            }
        }
    }

    // --- placements --------------------------------------------------------
    const float half_x = ground.width * zoom * 0.5f;
    const float half_z = ground.height * zoom * 0.5f;

    std::size_t placed_vertices = 0;
    for (const std::vector<mesh::Vertex>& b : buckets) placed_vertices += b.size();

    for (const rsw::ModelPlacement& p : world.models) {
        if (p.model_file.empty()) continue;
        auto it = models.find(lower(p.model_file));
        if (it == models.end() || !it->second.ok) {
            ++scene.missing_models;
            continue;
        }
        if (placed_vertices >= kMaxVertices) {
            scene.truncated = true;
            break;
        }
        const mesh::Mat4 m = placement_transform(p, half_x, half_z);

        // Moving models are recorded rather than baked, so the renderer can
        // re-pose them each frame.
        if (it->second.animated >= 0) {
            AnimatedInstance inst;
            inst.model = static_cast<std::size_t>(it->second.animated);
            inst.xform = m;
            inst.bucket_base = it->second.bucket_base;
            scene.animated.push_back(inst);
            for (const rsm::Node& n : it->second.model.nodes)
                scene.animated_triangles += n.faces.size();
            ++scene.instances;
            continue;
        }

        std::size_t before = 0;
        for (const std::vector<mesh::Vertex>& b : buckets) before += b.size();
        mesh::append_model(it->second.model, m, buckets, it->second.bucket_base);
        std::size_t after = 0;
        for (const std::vector<mesh::Vertex>& b : buckets) after += b.size();

        scene.model_triangles += (after - before) / 3;
        placed_vertices = after;
        ++scene.instances;
    }

    // --- flatten -----------------------------------------------------------
    std::size_t total = 0;
    for (const std::vector<mesh::Vertex>& b : buckets) total += b.size();
    if (total == 0) {
        error = L"The map has nothing to draw.";
        return false;
    }
    scene.vertices.reserve(total);
    for (std::size_t b = 0; b < buckets.size(); ++b) {
        if (buckets[b].empty()) continue;
        Batch batch;
        batch.start = static_cast<std::uint32_t>(scene.vertices.size());
        batch.count = static_cast<std::uint32_t>(buckets[b].size());
        batch.texture =
            (b < scene.textures.size() && !scene.textures[b].empty()) ? static_cast<int>(b) : -1;
        scene.vertices.insert(scene.vertices.end(), buckets[b].begin(), buckets[b].end());
        scene.batches.push_back(batch);
    }
    return true;
}

} // namespace mapscene
