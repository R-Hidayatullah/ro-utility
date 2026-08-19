#include "model/mesh.h"

#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace mesh {
namespace {

// The client's shade types: 0 none, 1 flat, 2 smooth.
constexpr int kShadeSmooth = 2;

} // namespace

Mat4 identity() {
    Mat4 r;
    r.m[0][0] = r.m[1][1] = r.m[2][2] = r.m[3][3] = 1.0f;
    return r;
}

Mat4 multiply(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] +
                        a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
    return r;
}

Mat4 translation(float x, float y, float z) {
    Mat4 r = identity();
    r.m[3][0] = x;
    r.m[3][1] = y;
    r.m[3][2] = z;
    return r;
}

Mat4 scaling(float x, float y, float z) {
    Mat4 r = identity();
    r.m[0][0] = x;
    r.m[1][1] = y;
    r.m[2][2] = z;
    return r;
}

Mat4 rotation(float angle, float ax, float ay, float az) {
    const float len = std::sqrt(ax * ax + ay * ay + az * az);
    if (len < 1e-8f) return identity();
    ax /= len;
    ay /= len;
    az /= len;
    const float c = std::cos(angle), s = std::sin(angle), t = 1.0f - c;

    Mat4 r = identity();
    r.m[0][0] = t * ax * ax + c;
    r.m[0][1] = t * ax * ay + s * az;
    r.m[0][2] = t * ax * az - s * ay;
    r.m[1][0] = t * ax * ay - s * az;
    r.m[1][1] = t * ay * ay + c;
    r.m[1][2] = t * ay * az + s * ax;
    r.m[2][0] = t * ax * az + s * ay;
    r.m[2][1] = t * ay * az - s * ax;
    r.m[2][2] = t * az * az + c;
    return r;
}

Mat4 quat_rotation(const float q[4]) {
    const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (len < 1e-8f) return identity();
    const float x = q[0] / len, y = q[1] / len, z = q[2] / len, w = q[3] / len;

    Mat4 r = identity();
    r.m[0][0] = 1.0f - 2.0f * (y * y + z * z);
    r.m[0][1] = 2.0f * (x * y + w * z);
    r.m[0][2] = 2.0f * (x * z - w * y);
    r.m[1][0] = 2.0f * (x * y - w * z);
    r.m[1][1] = 1.0f - 2.0f * (x * x + z * z);
    r.m[1][2] = 2.0f * (y * z + w * x);
    r.m[2][0] = 2.0f * (x * z + w * y);
    r.m[2][1] = 2.0f * (y * z - w * x);
    r.m[2][2] = 1.0f - 2.0f * (x * x + y * y);
    return r;
}

void normalize3(float v[3]) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-12f) {
        v[0] /= l;
        v[1] /= l;
        v[2] /= l;
    }
}

void transform_point(const Mat4& m, const rsm::Vec3& v, float out[3]) {
    out[0] = v.x * m.m[0][0] + v.y * m.m[1][0] + v.z * m.m[2][0] + m.m[3][0];
    out[1] = v.x * m.m[0][1] + v.y * m.m[1][1] + v.z * m.m[2][1] + m.m[3][1];
    out[2] = v.x * m.m[0][2] + v.y * m.m[1][2] + v.z * m.m[2][2] + m.m[3][2];
}

void transform_normal(const Mat4& m, const float in[3], float out[3]) {
    out[0] = in[0] * m.m[0][0] + in[1] * m.m[1][0] + in[2] * m.m[2][0];
    out[1] = in[0] * m.m[0][1] + in[1] * m.m[1][1] + in[2] * m.m[2][1];
    out[2] = in[0] * m.m[0][2] + in[1] * m.m[1][2] + in[2] * m.m[2][2];
    normalize3(out);
}

namespace {

// Shortest-arc interpolation between two keys. Quaternions double-cover the
// rotations, so a negative dot means the far way round and one side flips.
void slerp(const float a[4], const float b[4], float t, float out[4]) {
    float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    float sign = 1.0f;
    if (dot < 0.0f) {
        dot = -dot;
        sign = -1.0f;
    }
    float wa = 1.0f - t, wb = t * sign;
    if (dot < 0.9995f) {
        const float theta = std::acos(dot < -1.0f ? -1.0f : (dot > 1.0f ? 1.0f : dot));
        const float s = std::sin(theta);
        if (s > 1e-6f) {
            wa = std::sin((1.0f - t) * theta) / s;
            wb = sign * std::sin(t * theta) / s;
        }
    }
    for (int i = 0; i < 4; ++i) out[i] = a[i] * wa + b[i] * wb;
}

// `frame` < 0 asks for the rest pose, which is the first key.
void sample_rotation(const std::vector<rsm::RotKey>& keys, float frame, float out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = keys.front().quat[i];
    if (keys.size() < 2 || frame < 0.0f) return;

    const float first = static_cast<float>(keys.front().frame);
    const float last = static_cast<float>(keys.back().frame);
    const float span = last - first;
    if (span <= 0.0f) return;

    // Wrap into the key range so a free-running counter loops the animation.
    float t = std::fmod(frame - first, span);
    if (t < 0.0f) t += span;
    t += first;

    std::size_t i = 0;
    while (i + 2 < keys.size() && static_cast<float>(keys[i + 1].frame) <= t) ++i;
    const rsm::RotKey& a = keys[i];
    const rsm::RotKey& b = keys[i + 1];
    const float step = static_cast<float>(b.frame - a.frame);
    const float u = (step > 0.0f) ? (t - static_cast<float>(a.frame)) / step : 0.0f;
    slerp(a.quat, b.quat, u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u), out);
}

} // namespace

bool is_animated(const rsm::Model& model) {
    for (const rsm::Node& n : model.nodes)
        if (n.rot_keys.size() > 1) return true;
    return false;
}

std::vector<Mat4> node_transforms(const rsm::Model& model) {
    return node_transforms_at(model, -1.0f);
}

std::vector<Mat4> node_transforms_at(const rsm::Model& model, float frame) {
    const std::size_t n = model.nodes.size();
    std::vector<Mat4> world(n, identity());
    std::vector<bool> done(n, false);

    // Depth-first from each node, resolving parents on the way up. The parser
    // has already broken any cycles, so the walk terminates.
    std::vector<int> stack;
    for (std::size_t i = 0; i < n; ++i) {
        if (done[i]) continue;
        stack.clear();
        int cur = static_cast<int>(i);
        while (cur >= 0 && !done[static_cast<std::size_t>(cur)]) {
            stack.push_back(cur);
            cur = model.nodes[static_cast<std::size_t>(cur)].parent;
        }
        for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
            const rsm::Node& node = model.nodes[static_cast<std::size_t>(*it)];
            Mat4 local = scaling(node.scale.x, node.scale.y, node.scale.z);
            // A node that carries keyframes keeps its rest orientation in the
            // first of them; rot_angle/rot_axis is stale filler on those nodes
            // and the client never falls back to it. Only nodes with no keys at
            // all use the axis-angle pair.
            if (!node.rot_keys.empty()) {
                float q[4];
                sample_rotation(node.rot_keys, frame, q);
                local = multiply(local, quat_rotation(q));
            } else if (std::fabs(node.rot_angle) > 1e-6f) {
                local = multiply(local, rotation(node.rot_angle, node.rot_axis.x,
                                                 node.rot_axis.y, node.rot_axis.z));
            }
            local = multiply(local, translation(node.pos.x, node.pos.y, node.pos.z));

            world[static_cast<std::size_t>(*it)] =
                node.parent >= 0 ? multiply(local, world[static_cast<std::size_t>(node.parent)])
                                 : local;
            done[static_cast<std::size_t>(*it)] = true;
        }
    }
    return world;
}

void append_model(const rsm::Model& model, const Mat4& xform,
                  std::vector<std::vector<Vertex>>& buckets, std::size_t bucket_base) {
    append_model_at(model, xform, -1.0f, buckets, bucket_base);
}

void append_model_at(const rsm::Model& model, const Mat4& xform, float frame,
                     std::vector<std::vector<Vertex>>& buckets, std::size_t bucket_base) {
    const std::vector<Mat4> world = node_transforms_at(model, frame);
    const bool smooth = model.shade_type >= kShadeSmooth;
    const std::size_t untextured = bucket_base + model.textures.size();
    if (untextured >= buckets.size()) return;

    std::unordered_map<std::uint64_t, std::size_t> smooth_index;
    std::vector<float> smooth_normals;

    for (std::size_t ni = 0; ni < model.nodes.size(); ++ni) {
        const rsm::Node& node = model.nodes[ni];
        if (node.faces.empty() || node.vertices.empty()) continue;
        const Mat4 m = multiply(world[ni], xform);

        // World-space positions once per node, reused by every face.
        std::vector<float> positions(node.vertices.size() * 3);
        for (std::size_t v = 0; v < node.vertices.size(); ++v)
            transform_point(m, node.vertices[v], &positions[v * 3]);

        auto valid = [&](const rsm::Face& f) {
            for (int k = 0; k < 3; ++k)
                if (f.vertex[k] >= node.vertices.size()) return false;
            return true;
        };

        // Face normals first; smooth shading then averages them per smoothing
        // group, which is exactly what the group id is for.
        std::vector<float> face_normals(node.faces.size() * 3, 0.0f);
        for (std::size_t fi = 0; fi < node.faces.size(); ++fi) {
            const rsm::Face& f = node.faces[fi];
            if (!valid(f)) continue;
            const float* a = &positions[f.vertex[0] * 3];
            const float* b = &positions[f.vertex[1] * 3];
            const float* c = &positions[f.vertex[2] * 3];
            const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const float w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            float* n = &face_normals[fi * 3];
            n[0] = u[1] * w[2] - u[2] * w[1];
            n[1] = u[2] * w[0] - u[0] * w[2];
            n[2] = u[0] * w[1] - u[1] * w[0];
            normalize3(n);
        }

        if (smooth) {
            smooth_index.clear();
            smooth_normals.clear();
            for (std::size_t fi = 0; fi < node.faces.size(); ++fi) {
                const rsm::Face& f = node.faces[fi];
                if (!valid(f)) continue;
                for (int k = 0; k < 3; ++k) {
                    const std::uint64_t key =
                        (static_cast<std::uint64_t>(static_cast<std::uint32_t>(f.smooth_group)) << 32) |
                        f.vertex[k];
                    auto [it, inserted] = smooth_index.emplace(key, smooth_normals.size() / 3);
                    if (inserted) smooth_normals.insert(smooth_normals.end(), {0.0f, 0.0f, 0.0f});
                    float* acc = &smooth_normals[it->second * 3];
                    for (int c = 0; c < 3; ++c) acc[c] += face_normals[fi * 3 + c];
                }
            }
            for (std::size_t i = 0; i + 2 < smooth_normals.size(); i += 3)
                normalize3(&smooth_normals[i]);
        }

        for (std::size_t fi = 0; fi < node.faces.size(); ++fi) {
            const rsm::Face& f = node.faces[fi];
            if (!valid(f)) continue;

            // Face texture ids index the node's own list, which in turn indexes
            // the model's; a few models skip the indirection.
            std::size_t bucket = untextured;
            if (f.texture < node.textures.size()) {
                const std::uint32_t g = node.textures[f.texture];
                if (g < model.textures.size()) bucket = bucket_base + g;
            } else if (f.texture < model.textures.size()) {
                bucket = bucket_base + f.texture;
            }

            for (int k = 0; k < 3; ++k) {
                Vertex gv{};
                const float* p = &positions[f.vertex[k] * 3];
                gv.pos[0] = p[0];
                gv.pos[1] = p[1];
                gv.pos[2] = p[2];

                const float* n = &face_normals[fi * 3];
                if (smooth) {
                    const std::uint64_t key =
                        (static_cast<std::uint64_t>(static_cast<std::uint32_t>(f.smooth_group)) << 32) |
                        f.vertex[k];
                    auto it = smooth_index.find(key);
                    if (it != smooth_index.end()) n = &smooth_normals[it->second * 3];
                }
                // The instance transform is rigid apart from scale, so the node
                // matrix is a good enough basis for the normal.
                transform_normal(m, n, gv.normal);

                if (f.texcoord[k] < node.texcoords.size()) {
                    gv.uv[0] = node.texcoords[f.texcoord[k]].u;
                    gv.uv[1] = node.texcoords[f.texcoord[k]].v;
                }
                buckets[bucket].push_back(gv);
            }
        }
    }
}

} // namespace mesh
