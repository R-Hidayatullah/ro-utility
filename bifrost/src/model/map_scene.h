// Assembles a whole map into one drawable scene: the GND's ground mesh plus
// every model the RSW places on it, sorted into one batch per texture.
//
// Coordinates follow the client's: x runs east, z runs north, and y is up --
// which means heights and model positions, both stored growing downward, are
// negated on the way in. The ground spans [0, width*zoom] by [0, height*zoom],
// and RSW positions are relative to its centre, so an instance is placed at
// its stored position plus half the map.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "model/gnd.h"
#include "model/mesh.h"
#include "model/rsw.h"

namespace mapscene {

struct Batch {
    std::uint32_t start = 0;
    std::uint32_t count = 0;
    int texture = -1;   // index into Scene::textures, -1 for untextured
};

// A placement whose model moves. These are kept out of the static buffer and
// re-posed every frame instead; maps carry only a handful (Prontera has 7),
// so the per-frame cost stays small.
struct AnimatedInstance {
    std::size_t model = 0;         // index into Scene::animated_models
    mesh::Mat4  xform;             // placement transform, as for a static one
    std::size_t bucket_base = 0;   // where this model's textures start
};

struct Scene {
    std::vector<mesh::Vertex> vertices;
    std::vector<Batch> batches;
    std::vector<std::string> textures;   // archive paths, ready for the loader

    // Everything needed to redraw the moving parts without touching the archive.
    std::vector<rsm::Model>       animated_models;
    std::vector<AnimatedInstance> animated;

    // The world's own lighting, so a map is lit the way its author set it up
    // rather than by a fixed studio light.
    float ambient[3]{1, 1, 1};
    float diffuse[3]{1, 1, 1};

    std::size_t terrain_triangles = 0;
    std::size_t model_triangles = 0;
    std::size_t animated_triangles = 0;   // rebuilt each frame, not in `vertices`
    std::size_t instances = 0;      // placements actually drawn
    std::size_t distinct_models = 0;
    std::size_t missing_models = 0; // named by the RSW but absent or unreadable
    bool truncated = false;         // hit the vertex ceiling and stopped placing

    bool empty() const noexcept { return vertices.empty(); }
};

// Returns the bytes of an archive entry, or false when it has none.
using Loader = std::function<bool(const std::string& grf_path,
                                  std::vector<std::uint8_t>& out)>;

// Builds the ground on its own. `world` may be empty, in which case only the
// terrain is produced.
bool build(const gnd::Ground& ground, const rsw::World& world, const Loader& loader,
           Scene& scene, std::wstring& error);

} // namespace mapscene
