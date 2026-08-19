// Direct3D 11 viewport for RSM models, hosted as a child window.
//
// The view owns its device, swap chain and shaders, and rebuilds its vertex
// buffers whenever a new model is handed to it. Textures are pulled through a
// caller-supplied loader so the renderer stays unaware of the archive.

#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "model/map_scene.h"
#include "model/rsm.h"

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
struct ID3D11DepthStencilView;
struct ID3D11Buffer;
struct ID3D11InputLayout;
struct ID3D11VertexShader;
struct ID3D11PixelShader;
struct ID3D11SamplerState;
struct ID3D11RasterizerState;
struct ID3D11DepthStencilState;
struct ID3D11BlendState;
struct ID3D11ShaderResourceView;
struct IDXGISwapChain;

namespace render {

class ModelView {
public:
    // Returns the bytes of `grf_path` (archive-native CP949, backslashes), or
    // false when the archive has no such entry.
    using TextureLoader = std::function<bool(const std::string& grf_path,
                                             std::vector<std::uint8_t>& out)>;

    ModelView() = default;
    ~ModelView();
    ModelView(const ModelView&) = delete;
    ModelView& operator=(const ModelView&) = delete;

    static bool register_class(HINSTANCE instance);

    // Creates the child window. Direct3D itself is brought up lazily on the
    // first model so a machine without D3D11 still runs the rest of the app.
    bool create(HINSTANCE instance, HWND parent);
    void destroy();

    HWND handle() const noexcept { return hwnd_; }
    bool has_model() const noexcept { return !batches_.empty(); }

    // Uploads `model` and frames the camera on it. Returns false and fills
    // `error` when Direct3D is unavailable or the model has nothing to draw.
    bool show(const rsm::Model& model, const TextureLoader& loader, std::wstring& error);

    // Uploads a whole map -- ground plus every placed model, already batched by
    // texture -- and frames the camera on it. Same contract as `show`.
    bool show_scene(const mapscene::Scene& scene, const TextureLoader& loader,
                    std::wstring& error);
    void clear();

    // One composited sprite frame, ready to upload.
    struct ActorFrame {
        std::vector<std::uint8_t> rgba;
        int width = 0, height = 0;
        int origin_x = 0, origin_y = 0;   // where the sprite's anchor sits in it
    };
    // A distinct sprite + action: its frames and how long each is held.
    struct ActorDef {
        std::vector<ActorFrame> frames;
        float frame_ms = 100.0f;
    };
    struct ActorInstance {
        float pos[3]{0, 0, 0};   // scene space, as the map scene builds it
        std::size_t def = 0;
    };

    // Uploads the sprite frames and places the instances. Drawn as camera-facing
    // quads after the world, so they never z-fight with the ground they sit on.
    bool set_actors(const std::vector<ActorDef>& defs,
                    const std::vector<ActorInstance>& instances, std::wstring& error);

    // One line for the status bar: triangle, node and texture counts.
    const std::wstring& summary() const noexcept { return summary_; }

    // Draws a frame and reads it back as tightly packed RGBA, for screenshots.
    bool capture(std::vector<std::uint8_t>& rgba, int& width, int& height);

private:
    static LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle_message(UINT msg, WPARAM wp, LPARAM lp);

    bool ensure_device(std::wstring& error);
    ID3D11ShaderResourceView* upload_texture(const std::string& grf_path,
                                             const TextureLoader& loader);
    ID3D11ShaderResourceView* upload_rgba(const std::uint8_t* pixels, int w, int h);
    bool create_targets(int width, int height);
    void release_targets();
    void resize();
    void render();
    // Re-poses every animated instance for the current time and uploads them.
    void update_animation();
    // Builds and draws the sprite actors for the current camera.
    void draw_actors(const float eye[3]);
    void frame_camera();
    // Screen right and up in world space, for the current orbit angles.
    void camera_basis(float right[3], float up[3]) const;

    struct Batch {
        std::uint32_t start = 0;   // first vertex
        std::uint32_t count = 0;   // vertex count (multiple of three)
        int texture = -1;          // index into textures_, -1 for untextured
    };

    HWND      hwnd_ = nullptr;
    HINSTANCE instance_ = nullptr;

    ID3D11Device*           device_  = nullptr;
    ID3D11DeviceContext*    context_ = nullptr;
    IDXGISwapChain*         swap_    = nullptr;
    ID3D11RenderTargetView* rtv_     = nullptr;
    ID3D11DepthStencilView* dsv_     = nullptr;
    ID3D11Buffer*           vbuf_    = nullptr;
    ID3D11Buffer*           cbuf_    = nullptr;
    ID3D11InputLayout*      layout_  = nullptr;
    ID3D11VertexShader*     vs_      = nullptr;
    ID3D11PixelShader*      ps_      = nullptr;
    ID3D11SamplerState*     sampler_ = nullptr;
    ID3D11RasterizerState*  raster_  = nullptr;
    ID3D11DepthStencilState* depth_  = nullptr;
    ID3D11BlendState*       blend_   = nullptr;
    ID3D11ShaderResourceView* white_ = nullptr;
    std::vector<ID3D11ShaderResourceView*> textures_;

    std::vector<Batch> batches_;

    // Animated placements are re-posed and re-uploaded every frame rather than
    // living in the immutable buffer. Maps carry only a handful of them.
    std::vector<rsm::Model>                anim_models_;
    std::vector<mapscene::AnimatedInstance> anim_instances_;
    ID3D11Buffer*                          anim_vbuf_ = nullptr;
    std::size_t                            anim_capacity_ = 0;   // in vertices
    std::vector<Batch>                     anim_batches_;
    std::vector<std::vector<mesh::Vertex>> anim_buckets_;        // kept to avoid churn
    std::vector<mesh::Vertex>              anim_flat_;
    unsigned long long                     anim_start_ms_ = 0;

    float ambient_[3]{0.45f, 0.45f, 0.45f};
    float diffuse_[3]{0.55f, 0.55f, 0.55f};

    // Sprite actors. One texture per frame, quads rebuilt each frame from the
    // camera basis and drawn back to front so alpha layers correctly.
    struct ActorGpu {
        std::vector<ID3D11ShaderResourceView*> frames;
        std::vector<float> half_w, half_h;    // world half-extents per frame
        std::vector<float> off_x, off_y;      // anchor offset, world units
        float frame_ms = 100.0f;
    };
    std::vector<ActorGpu>       actor_defs_;
    std::vector<ActorInstance>  actor_instances_;
    ID3D11Buffer*               actor_vbuf_ = nullptr;
    std::size_t                 actor_capacity_ = 0;
    std::vector<mesh::Vertex>   actor_verts_;
    std::vector<std::pair<float, std::size_t>> actor_order_;   // depth, instance

    int  target_w_ = 0;
    int  target_h_ = 0;
    bool device_failed_ = false;
    std::wstring device_error_;
    std::wstring summary_;

    // Orbit camera, in model units.
    float center_[3]{0, 0, 0};
    float radius_   = 1.0f;
    float yaw_      = 0.6f;
    float pitch_    = 0.45f;
    float distance_ = 3.0f;
    float pan_[3]{0, 0, 0};   // world-space offset of the orbit centre
    float model_alpha_ = 1.0f;

    int  drag_mode_ = 0;   // 0 none, 1 orbit, 2 pan
    POINT drag_last_{};
};

} // namespace render
