// Geometry shared by the single-model view and the whole-map scene: the small
// matrix type both use, the node-hierarchy walk that puts an RSM's parts in
// their places, and the conversion of a model into renderable triangles.
//
// Matrices are row-major and vectors are rows, so a point is transformed as
// v * M and `multiply(a, b)` applies `a` first. Translation lives in m[3][*].

#pragma once

#include <cstddef>
#include <vector>

#include "model/rsm.h"

namespace mesh {

struct Mat4 {
    float m[4][4]{};
};

Mat4 identity();
Mat4 multiply(const Mat4& a, const Mat4& b);
Mat4 translation(float x, float y, float z);
Mat4 scaling(float x, float y, float z);
Mat4 rotation(float angle, float ax, float ay, float az);
// `q` is {x, y, z, w}, the order RSM keyframes store it in.
Mat4 quat_rotation(const float q[4]);

void normalize3(float v[3]);
void transform_point(const Mat4& m, const rsm::Vec3& v, float out[3]);
void transform_normal(const Mat4& m, const float in[3], float out[3]);

// What the vertex shader consumes.
struct Vertex {
    float pos[3];
    float normal[3];
    float uv[2];
};

// Every node's world transform, in parent-before-child order.
std::vector<Mat4> node_transforms(const rsm::Model& model);

// The same, with keyframed nodes sampled at `frame` instead of held at their
// rest pose. `frame` is in the model's own keyframe units and wraps within each
// node's key range, so callers can just hand it a free-running counter.
std::vector<Mat4> node_transforms_at(const rsm::Model& model, float frame);

// True when any node carries more than one rotation key, i.e. the model is
// meant to move rather than merely to sit in a fixed pose.
bool is_animated(const rsm::Model& model);

// Appends `model`'s triangles to `buckets`, sorted by texture: a face using the
// model's texture `i` lands in bucket `bucket_base + i`, and an untextured face
// in `bucket_base + model.textures.size()`. The caller sizes `buckets` to cover
// that range. `xform` is applied after each node's own transform, which is what
// places an instance on a map.
void append_model(const rsm::Model& model, const Mat4& xform,
                  std::vector<std::vector<Vertex>>& buckets, std::size_t bucket_base);

// As `append_model`, but posed at `frame`. Used once per drawn frame for the
// handful of instances on a map that actually move.
void append_model_at(const rsm::Model& model, const Mat4& xform, float frame,
                     std::vector<std::vector<Vertex>>& buckets, std::size_t bucket_base);

} // namespace mesh
