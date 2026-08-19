#include "render/model_view.h"

#include <windowsx.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <unordered_map>

#include "stb_image.h"
#include "util/encoding.h"

namespace render {
namespace {

constexpr wchar_t kClassName[] = L"BifrostModelView";

template <class T>
void release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

// --- small row-vector matrix helpers (v' = v * M) --------------------------

// The matrix type and the model-to-triangles work are shared with the map
// scene, so they live in model/mesh.h; only the camera and projection maths
// below are the view's own.
using mesh::Mat4;
using mesh::identity;
using mesh::multiply;
using mesh::normalize3;
using mesh::rotation;
using mesh::scaling;
using mesh::translation;

Mat4 look_at_lh(const float eye[3], const float at[3], const float up[3]) {
    float z[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
    float zl = std::sqrt(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
    if (zl < 1e-8f) zl = 1.0f;
    for (float& v : z) v /= zl;

    float x[3] = {up[1] * z[2] - up[2] * z[1],
                  up[2] * z[0] - up[0] * z[2],
                  up[0] * z[1] - up[1] * z[0]};
    float xl = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    if (xl < 1e-8f) xl = 1.0f;
    for (float& v : x) v /= xl;

    const float y[3] = {z[1] * x[2] - z[2] * x[1],
                        z[2] * x[0] - z[0] * x[2],
                        z[0] * x[1] - z[1] * x[0]};

    Mat4 r = identity();
    r.m[0][0] = x[0]; r.m[0][1] = y[0]; r.m[0][2] = z[0];
    r.m[1][0] = x[1]; r.m[1][1] = y[1]; r.m[1][2] = z[1];
    r.m[2][0] = x[2]; r.m[2][1] = y[2]; r.m[2][2] = z[2];
    r.m[3][0] = -(x[0] * eye[0] + x[1] * eye[1] + x[2] * eye[2]);
    r.m[3][1] = -(y[0] * eye[0] + y[1] * eye[1] + y[2] * eye[2]);
    r.m[3][2] = -(z[0] * eye[0] + z[1] * eye[1] + z[2] * eye[2]);
    return r;
}

Mat4 perspective_lh(float fov_y, float aspect, float zn, float zf) {
    const float ys = 1.0f / std::tan(fov_y * 0.5f);
    Mat4 r;
    r.m[0][0] = ys / (aspect > 0.0f ? aspect : 1.0f);
    r.m[1][1] = ys;
    r.m[2][2] = zf / (zf - zn);
    r.m[2][3] = 1.0f;
    r.m[3][2] = -zn * zf / (zf - zn);
    return r;
}

// --- geometry --------------------------------------------------------------

using GpuVertex = mesh::Vertex;

struct Constants {
    Mat4  mvp;
    float light[4];      // xyz direction, w unused
    float material[4];   // alpha, unused
    float tint[4];       // the world's colour cast, normalised to keep brightness
};

// One tick of the animation clock. The client runs its keyframes at a fixed
// rate rather than tying them to the display, so a wall clock drives them here.
constexpr float kAnimationFramesPerSecond = 60.0f;

// Drives the redraw while a map has moving parts in it.
constexpr UINT_PTR kAnimationTimerId = 1;

// How big a sprite pixel is in world units. One GAT cell is 5 units and a
// person stands a little over a cell tall, which puts a ~90px NPC sprite at
// roughly the right height against the buildings around it.
constexpr float kSpriteUnitsPerPixel = 0.075f;

// Magenta is the transparency key throughout the client's art. Zeroing alpha is
// not enough on its own: mip generation averages the RGB of transparent texels
// into their neighbours, which fringes every cut-out edge in bright purple.
// Pushing surrounding opaque colour into the keyed texels first removes it.
void apply_color_key(std::uint8_t* pixels, int w, int h) {
    const std::size_t count = static_cast<std::size_t>(w) * h;
    for (std::size_t p = 0; p < count; ++p) {
        std::uint8_t* px = pixels + p * 4;
        if (px[0] == 255 && px[1] == 0 && px[2] == 255) px[3] = 0;
    }

    std::vector<std::uint8_t> previous(pixels, pixels + count * 4);
    for (int pass = 0; pass < 2; ++pass) {
        bool changed = false;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4;
                if (previous[i + 3] != 0) continue;
                int sum[3] = {0, 0, 0};
                int n = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                        const std::size_t j = (static_cast<std::size_t>(ny) * w + nx) * 4;
                        if (previous[j + 3] == 0) continue;
                        sum[0] += previous[j];
                        sum[1] += previous[j + 1];
                        sum[2] += previous[j + 2];
                        ++n;
                    }
                }
                if (n == 0) continue;
                pixels[i]     = static_cast<std::uint8_t>(sum[0] / n);
                pixels[i + 1] = static_cast<std::uint8_t>(sum[1] / n);
                pixels[i + 2] = static_cast<std::uint8_t>(sum[2] / n);
                changed = true;
            }
        }
        if (!changed) break;
        // The next pass reads this one's output but must keep the alpha mask, so
        // only the colour channels carry over.
        std::memcpy(previous.data(), pixels, count * 4);
    }
}

const char kShaderSource[] = R"(
cbuffer Constants : register(b0)
{
    row_major float4x4 mvp;
    float4 light;
    float4 material;
    float4 tint;
};

Texture2D    tex : register(t0);
SamplerState smp : register(s0);

struct VSIn  { float3 pos : POSITION; float3 nrm : NORMAL; float2 uv : TEXCOORD0; };
struct VSOut { float4 pos : SV_POSITION; float3 nrm : NORMAL; float2 uv : TEXCOORD0; };

VSOut vs_main(VSIn v)
{
    VSOut o;
    o.pos = mul(float4(v.pos, 1.0f), mvp);
    o.nrm = v.nrm;
    o.uv  = v.uv;
    return o;
}

float4 ps_main(VSOut i) : SV_TARGET
{
    float4 c = tex.Sample(smp, i.uv);
    // Ragnarok textures key out pure magenta rather than carrying an alpha
    // channel, and the loader turns those texels transparent for us.
    clip(c.a - 0.35f);

    // Two-sided lighting: models lean on unculled geometry, so shade the back
    // face with the flipped normal instead of letting it go black.
    float3 n = normalize(i.nrm);
    float d  = abs(dot(n, -light.xyz));
    // The world's ambient and diffuse colours are applied as a tint over a
    // fixed intensity curve, not as the intensity itself. Used directly they
    // flatten every map whose ambient is near white -- Yuno's is (1,1,1), which
    // pins the term at 1 and erases all shading. The client gets away with it
    // because the ground carries a baked lightmap that the ambient term
    // modulates; until that is read, tinting is the honest approximation.
    float lit = 0.45f + 0.55f * saturate(d);

    return float4(c.rgb * lit * tint.rgb, c.a * material.x);
}
)";

using PFN_D3DCOMPILE = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*,
                                        ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT,
                                        ID3DBlob**, ID3DBlob**);

PFN_D3DCOMPILE load_compiler() {
    static PFN_D3DCOMPILE fn = [] {
        for (const wchar_t* dll : {L"d3dcompiler_47.dll", L"d3dcompiler_46.dll",
                                   L"d3dcompiler_43.dll"}) {
            if (HMODULE h = ::LoadLibraryW(dll))
                if (auto p = reinterpret_cast<PFN_D3DCOMPILE>(
                        reinterpret_cast<void*>(::GetProcAddress(h, "D3DCompile"))))
                    return p;
        }
        return static_cast<PFN_D3DCOMPILE>(nullptr);
    }();
    return fn;
}

} // namespace

// ---------------------------------------------------------------------------
// Window plumbing
// ---------------------------------------------------------------------------

ModelView::~ModelView() { destroy(); }

bool ModelView::register_class(HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc = &ModelView::wnd_proc;
    wc.hInstance = instance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_CROSS);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClassName;
    return ::RegisterClassExW(&wc) != 0;
}

bool ModelView::create(HINSTANCE instance, HWND parent) {
    instance_ = instance;
    hwnd_ = ::CreateWindowExW(0, kClassName, L"", WS_CHILD | WS_CLIPSIBLINGS,
                              0, 0, 16, 16, parent, nullptr, instance, this);
    return hwnd_ != nullptr;
}

void ModelView::destroy() {
    clear();
    release(white_);
    release(blend_);
    release(depth_);
    release(raster_);
    release(sampler_);
    release(ps_);
    release(vs_);
    release(layout_);
    release(cbuf_);
    release_targets();
    release(swap_);
    if (context_) context_->ClearState();
    release(context_);
    release(device_);
    if (hwnd_) {
        ::DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

LRESULT CALLBACK ModelView::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<ModelView*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<ModelView*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return ::DefWindowProcW(hwnd, msg, wp, lp);
    return self->handle_message(msg, wp, lp);
}

LRESULT ModelView::handle_message(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        ::BeginPaint(hwnd_, &ps);
        render();
        ::EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_SIZE:
        resize();
        ::InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_TIMER:
        // Only running while the map has something that moves.
        if (wp == kAnimationTimerId) ::InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        drag_mode_ = (msg == WM_LBUTTONDOWN) ? 1 : 2;
        drag_last_.x = GET_X_LPARAM(lp);
        drag_last_.y = GET_Y_LPARAM(lp);
        ::SetCapture(hwnd_);
        return 0;

    case WM_MOUSEMOVE: {
        if (!drag_mode_) return 0;
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        const float dx = static_cast<float>(x - drag_last_.x);
        const float dy = static_cast<float>(y - drag_last_.y);
        drag_last_.x = x;
        drag_last_.y = y;
        if (drag_mode_ == 1) {
            // Drag-the-model semantics: the surface under the cursor follows it,
            // so the camera swings the opposite way on both axes.
            yaw_ -= dx * 0.01f;
            pitch_ += dy * 0.01f;
            // No pole clamp: the view basis below is derived from the angles
            // rather than a fixed world up, so pitching past vertical rolls the
            // camera over and keeps going. Wrap both angles to keep the floats
            // small over a long drag.
            const float two_pi = 6.28318531f;
            yaw_   = std::fmod(yaw_, two_pi);
            pitch_ = std::fmod(pitch_, two_pi);
        } else {
            float right[3], up[3];
            camera_basis(right, up);
            const float step = distance_ * 0.0015f;
            for (int i = 0; i < 3; ++i)
                pan_[i] += (up[i] * dy - right[i] * dx) * step;
        }
        ::InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }

    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
        drag_mode_ = 0;
        ::ReleaseCapture();
        return 0;

    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        distance_ *= std::pow(0.88f, static_cast<float>(delta) / WHEEL_DELTA);
        distance_ = std::clamp(distance_, radius_ * 0.15f, radius_ * 40.0f);
        ::InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }

    case WM_LBUTTONDBLCLK:
        frame_camera();
        ::InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    default:
        break;
    }
    return ::DefWindowProcW(hwnd_, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------

bool ModelView::ensure_device(std::wstring& error) {
    if (device_) return true;
    if (device_failed_) {
        error = device_error_;
        return false;
    }

    auto fail = [&](const wchar_t* what) {
        device_failed_ = true;
        device_error_ = what;
        error = device_error_;
        return false;
    };

    PFN_D3DCOMPILE compile = load_compiler();
    if (!compile)
        return fail(L"d3dcompiler_47.dll is not available, so the model shaders "
                    L"cannot be built.");

    RECT rc{};
    ::GetClientRect(hwnd_, &rc);
    const UINT w = static_cast<UINT>(std::max<LONG>(rc.right - rc.left, 8));
    const UINT h = static_cast<UINT>(std::max<LONG>(rc.bottom - rc.top, 8));

    DXGI_SWAP_CHAIN_DESC scd{};
    scd.BufferCount = 2;
    scd.BufferDesc.Width = w;
    scd.BufferDesc.Height = h;
    scd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = hwnd_;
    scd.SampleDesc.Count = 1;
    scd.Windowed = TRUE;
    scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = ::D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels,
        static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &scd, &swap_, &device_,
        &got, &context_);
    if (FAILED(hr)) {
        hr = ::D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels,
            static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &scd, &swap_, &device_,
            &got, &context_);
    }
    if (FAILED(hr))
        return fail(L"Direct3D 11 is not available on this machine.");

    ID3DBlob* vsb = nullptr;
    ID3DBlob* psb = nullptr;
    ID3DBlob* err = nullptr;
    hr = compile(kShaderSource, sizeof(kShaderSource) - 1, "rsm.hlsl", nullptr, nullptr,
                 "vs_main", "vs_4_0", 0, 0, &vsb, &err);
    if (SUCCEEDED(hr)) {
        release(err);
        hr = compile(kShaderSource, sizeof(kShaderSource) - 1, "rsm.hlsl", nullptr, nullptr,
                     "ps_main", "ps_4_0", 0, 0, &psb, &err);
    }
    if (FAILED(hr)) {
        std::wstring detail;
        if (err) detail = L" " + util::from_utf8(static_cast<const char*>(err->GetBufferPointer()));
        release(err);
        release(vsb);
        release(psb);
        device_failed_ = true;
        device_error_ = L"Shader compilation failed." + detail;
        error = device_error_;
        return false;
    }
    release(err);

    device_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs_);
    device_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps_);

    const D3D11_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    device_->CreateInputLayout(elements, static_cast<UINT>(std::size(elements)),
                               vsb->GetBufferPointer(), vsb->GetBufferSize(), &layout_);
    release(vsb);
    release(psb);
    if (!vs_ || !ps_ || !layout_)
        return fail(L"Could not create the model shaders.");

    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(Constants);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    device_->CreateBuffer(&cb, nullptr, &cbuf_);

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxAnisotropy = 1;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    device_->CreateSamplerState(&sd, &sampler_);

    // RSM leans on two-sided geometry throughout, so nothing is culled.
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    device_->CreateRasterizerState(&rd, &raster_);

    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_LESS;
    device_->CreateDepthStencilState(&dd, &depth_);

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    device_->CreateBlendState(&bd, &blend_);

    // Stand-in for faces whose texture is missing from the archive.
    {
        const std::uint32_t pixel = 0xFFFFFFFFu;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = 1;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sr{};
        sr.pSysMem = &pixel;
        sr.SysMemPitch = 4;
        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(device_->CreateTexture2D(&td, &sr, &tex))) {
            device_->CreateShaderResourceView(tex, nullptr, &white_);
            tex->Release();
        }
    }

    if (!cbuf_ || !sampler_ || !raster_ || !depth_ || !blend_)
        return fail(L"Could not create the Direct3D pipeline state.");

    return create_targets(static_cast<int>(w), static_cast<int>(h))
               ? true
               : fail(L"Could not create the render target.");
}

void ModelView::release_targets() {
    release(rtv_);
    release(dsv_);
}

bool ModelView::create_targets(int width, int height) {
    release_targets();
    if (!device_ || !swap_) return false;

    ID3D11Texture2D* back = nullptr;
    if (FAILED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))))
        return false;
    const HRESULT hr = device_->CreateRenderTargetView(back, nullptr, &rtv_);
    back->Release();
    if (FAILED(hr)) return false;

    D3D11_TEXTURE2D_DESC dd{};
    dd.Width = static_cast<UINT>(width);
    dd.Height = static_cast<UINT>(height);
    dd.MipLevels = dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    dd.SampleDesc.Count = 1;
    dd.Usage = D3D11_USAGE_DEFAULT;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    ID3D11Texture2D* depth = nullptr;
    if (FAILED(device_->CreateTexture2D(&dd, nullptr, &depth))) return false;
    const HRESULT hr2 = device_->CreateDepthStencilView(depth, nullptr, &dsv_);
    depth->Release();
    if (FAILED(hr2)) return false;

    target_w_ = width;
    target_h_ = height;
    return true;
}

void ModelView::resize() {
    if (!device_ || !swap_) return;
    RECT rc{};
    ::GetClientRect(hwnd_, &rc);
    const int w = std::max<int>(rc.right - rc.left, 8);
    const int h = std::max<int>(rc.bottom - rc.top, 8);
    if (w == target_w_ && h == target_h_) return;

    release_targets();
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    swap_->ResizeBuffers(0, static_cast<UINT>(w), static_cast<UINT>(h),
                         DXGI_FORMAT_UNKNOWN, 0);
    create_targets(w, h);
}

// ---------------------------------------------------------------------------
// Model upload
// ---------------------------------------------------------------------------

void ModelView::clear() {
    for (auto*& t : textures_) release(t);
    textures_.clear();
    batches_.clear();
    release(vbuf_);
    summary_.clear();

    if (hwnd_) ::KillTimer(hwnd_, kAnimationTimerId);
    anim_models_.clear();
    anim_instances_.clear();
    anim_batches_.clear();
    anim_buckets_.clear();
    anim_flat_.clear();
    release(anim_vbuf_);
    anim_capacity_ = 0;

    for (ActorGpu& d : actor_defs_)
        for (auto*& f : d.frames) release(f);
    actor_defs_.clear();
    actor_instances_.clear();
    actor_verts_.clear();
    actor_order_.clear();
    release(actor_vbuf_);
    actor_capacity_ = 0;
    ambient_[0] = ambient_[1] = ambient_[2] = 0.45f;
    diffuse_[0] = diffuse_[1] = diffuse_[2] = 0.55f;
}

// Decodes one archive texture and uploads it with mips. Returns null when the
// entry is absent or not an image the decoder handles; callers count those.
// Uploads already-decoded RGBA. Sprites arrive composited rather than as an
// image file, and they are drawn at roughly one texel per pixel, so they get no
// mips -- generating them would only blur the pixel art.
ID3D11ShaderResourceView* ModelView::upload_rgba(const std::uint8_t* pixels, int w, int h) {
    if (!device_ || w <= 0 || h <= 0) return nullptr;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(w);
    td.Height = static_cast<UINT>(h);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sd{};
    sd.pSysMem = pixels;
    sd.SysMemPitch = static_cast<UINT>(w) * 4;

    ID3D11ShaderResourceView* view = nullptr;
    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(device_->CreateTexture2D(&td, &sd, &tex))) {
        device_->CreateShaderResourceView(tex, nullptr, &view);
        tex->Release();
    }
    return view;
}

ID3D11ShaderResourceView* ModelView::upload_texture(const std::string& grf_path,
                                                    const TextureLoader& loader) {
    std::vector<std::uint8_t> bytes;
    if (!loader(grf_path, bytes) || bytes.empty()) return nullptr;

    int w = 0, h = 0, channels = 0;
    stbi_uc* pixels = ::stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                                              &w, &h, &channels, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) ::stbi_image_free(pixels);
        return nullptr;
    }
    apply_color_key(pixels, w, h);

    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(w);
    td.Height = static_cast<UINT>(h);
    td.MipLevels = 0;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

    ID3D11ShaderResourceView* view = nullptr;
    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(device_->CreateTexture2D(&td, nullptr, &tex))) {
        context_->UpdateSubresource(tex, 0, nullptr, pixels, static_cast<UINT>(w) * 4, 0);
        if (SUCCEEDED(device_->CreateShaderResourceView(tex, nullptr, &view)))
            context_->GenerateMips(view);
        tex->Release();
    }
    ::stbi_image_free(pixels);
    return view;
}

bool ModelView::show(const rsm::Model& model, const TextureLoader& loader,
                     std::wstring& error) {
    clear();
    if (!ensure_device(error)) return false;

    // --- textures ----------------------------------------------------------
    int missing = 0;
    textures_.resize(model.textures.size(), nullptr);
    for (std::size_t i = 0; i < model.textures.size(); ++i) {
        textures_[i] = upload_texture("data\\texture\\" + model.textures[i], loader);
        if (!textures_[i]) ++missing;
    }

    // --- geometry ----------------------------------------------------------
    // One bucket per model texture, plus a trailing bucket for untextured faces.
    std::vector<std::vector<GpuVertex>> buckets(model.textures.size() + 1);
    mesh::append_model(model, identity(), buckets, 0);

    std::vector<GpuVertex> vertices;
    for (std::size_t b = 0; b < buckets.size(); ++b) {
        if (buckets[b].empty()) continue;
        Batch batch;
        batch.start = static_cast<std::uint32_t>(vertices.size());
        batch.count = static_cast<std::uint32_t>(buckets[b].size());
        batch.texture = (b < textures_.size()) ? static_cast<int>(b) : -1;
        vertices.insert(vertices.end(), buckets[b].begin(), buckets[b].end());
        batches_.push_back(batch);
    }

    if (vertices.empty()) {
        error = L"The model has no drawable faces.";
        clear();
        return false;
    }

    D3D11_BUFFER_DESC vb{};
    vb.ByteWidth = static_cast<UINT>(vertices.size() * sizeof(GpuVertex));
    vb.Usage = D3D11_USAGE_IMMUTABLE;
    vb.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vd{};
    vd.pSysMem = vertices.data();
    if (FAILED(device_->CreateBuffer(&vb, &vd, &vbuf_))) {
        error = L"Could not upload the model's vertex buffer.";
        clear();
        return false;
    }

    // --- framing -----------------------------------------------------------
    float lo[3] = {1e30f, 1e30f, 1e30f};
    float hi[3] = {-1e30f, -1e30f, -1e30f};
    for (const GpuVertex& v : vertices) {
        for (int c = 0; c < 3; ++c) {
            lo[c] = std::min(lo[c], v.pos[c]);
            hi[c] = std::max(hi[c], v.pos[c]);
        }
    }
    float extent = 0.0f;
    for (int c = 0; c < 3; ++c) {
        center_[c] = (lo[c] + hi[c]) * 0.5f;
        extent = std::max(extent, hi[c] - lo[c]);
    }
    radius_ = std::max(extent * 0.5f, 1e-3f);
    model_alpha_ = static_cast<float>(model.alpha) / 255.0f;
    if (model_alpha_ < 0.05f) model_alpha_ = 1.0f;  // a few models store 0 meaning opaque
    frame_camera();

    std::size_t triangles = 0;
    for (const Batch& b : batches_) triangles += b.count / 3;
    summary_ = L"RSM " + model.version_text() + L" - " +
               util::format_count(model.nodes.size()) + L" node" +
               (model.nodes.size() == 1 ? L"" : L"s") + L", " +
               util::format_count(triangles) + L" triangles, " +
               util::format_count(model.textures.size()) + L" textures";
    if (missing > 0)
        summary_ += L" (" + util::format_count(static_cast<unsigned>(missing)) + L" missing)";

    ::InvalidateRect(hwnd_, nullptr, FALSE);
    return true;
}

bool ModelView::show_scene(const mapscene::Scene& scene, const TextureLoader& loader,
                           std::wstring& error) {
    clear();
    if (!ensure_device(error)) return false;
    if (scene.empty() || scene.batches.empty()) {
        error = L"The map has nothing to draw.";
        return false;
    }

    // The scene names its textures by full archive path already; the empty
    // entries are the untextured slots and stay null.
    int missing = 0;
    textures_.resize(scene.textures.size(), nullptr);
    for (std::size_t i = 0; i < scene.textures.size(); ++i) {
        if (scene.textures[i].empty()) continue;
        textures_[i] = upload_texture(scene.textures[i], loader);
        if (!textures_[i]) ++missing;
    }

    for (const mapscene::Batch& b : scene.batches) {
        Batch batch;
        batch.start = b.start;
        batch.count = b.count;
        batch.texture =
            (b.texture >= 0 && static_cast<std::size_t>(b.texture) < textures_.size())
                ? b.texture
                : -1;
        batches_.push_back(batch);
    }

    D3D11_BUFFER_DESC vb{};
    vb.ByteWidth = static_cast<UINT>(scene.vertices.size() * sizeof(GpuVertex));
    vb.Usage = D3D11_USAGE_IMMUTABLE;
    vb.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vd{};
    vd.pSysMem = scene.vertices.data();
    if (FAILED(device_->CreateBuffer(&vb, &vd, &vbuf_))) {
        error = L"Could not upload the map's vertex buffer; it may be too large for this device.";
        clear();
        return false;
    }

    for (int i = 0; i < 3; ++i) {
        ambient_[i] = scene.ambient[i];
        diffuse_[i] = scene.diffuse[i];
    }

    // The moving placements get a buffer sized to their worst case -- three
    // vertices per face, every face of every instance -- written once a frame.
    anim_models_ = scene.animated_models;
    anim_instances_ = scene.animated;
    if (!anim_instances_.empty()) {
        std::size_t worst = 0;
        for (const mapscene::AnimatedInstance& inst : anim_instances_)
            for (const rsm::Node& n : anim_models_[inst.model].nodes)
                worst += n.faces.size() * 3;

        D3D11_BUFFER_DESC ab{};
        ab.ByteWidth = static_cast<UINT>(worst * sizeof(GpuVertex));
        ab.Usage = D3D11_USAGE_DYNAMIC;
        ab.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        ab.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (worst > 0 && SUCCEEDED(device_->CreateBuffer(&ab, nullptr, &anim_vbuf_))) {
            anim_capacity_ = worst;
            anim_buckets_.resize(scene.textures.size() + 1);
            anim_start_ms_ = ::GetTickCount64();
            ::SetTimer(hwnd_, kAnimationTimerId, 16, nullptr);
        } else {
            // Without the buffer the map is still perfectly drawable, just still.
            anim_instances_.clear();
            anim_models_.clear();
        }
    }

    float lo[3] = {1e30f, 1e30f, 1e30f};
    float hi[3] = {-1e30f, -1e30f, -1e30f};
    for (const mesh::Vertex& v : scene.vertices) {
        for (int c = 0; c < 3; ++c) {
            lo[c] = std::min(lo[c], v.pos[c]);
            hi[c] = std::max(hi[c], v.pos[c]);
        }
    }
    float extent = 0.0f;
    for (int c = 0; c < 3; ++c) {
        center_[c] = (lo[c] + hi[c]) * 0.5f;
        extent = std::max(extent, hi[c] - lo[c]);
    }
    radius_ = std::max(extent * 0.5f, 1e-3f);
    model_alpha_ = 1.0f;
    frame_camera();

    const std::size_t triangles = scene.terrain_triangles + scene.model_triangles;
    summary_ = util::format_count(triangles) + L" triangles - " +
               util::format_count(scene.terrain_triangles) + L" ground, " +
               util::format_count(scene.instances) + L" model" +
               (scene.instances == 1 ? L"" : L"s") + L" from " +
               util::format_count(scene.distinct_models) + L" file" +
               (scene.distinct_models == 1 ? L"" : L"s") + L", " +
               util::format_count(scene.textures.size()) + L" textures";
    if (missing > 0)
        summary_ += L" (" + util::format_count(static_cast<unsigned>(missing)) + L" missing)";
    if (scene.missing_models > 0)
        summary_ += L", " + util::format_count(scene.missing_models) + L" models unresolved";
    if (scene.truncated) summary_ += L", truncated at the vertex ceiling";

    ::InvalidateRect(hwnd_, nullptr, FALSE);
    return true;
}

bool ModelView::capture(std::vector<std::uint8_t>& rgba, int& width, int& height) {
    if (!device_ || !swap_) return false;
    render();

    ID3D11Texture2D* back = nullptr;
    if (FAILED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))))
        return false;

    D3D11_TEXTURE2D_DESC td{};
    back->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;

    ID3D11Texture2D* staging = nullptr;
    bool ok = SUCCEEDED(device_->CreateTexture2D(&td, nullptr, &staging));
    if (ok) {
        context_->CopyResource(staging, back);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ok = SUCCEEDED(context_->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
        if (ok) {
            width = static_cast<int>(td.Width);
            height = static_cast<int>(td.Height);
            rgba.resize(static_cast<std::size_t>(width) * height * 4);
            for (int y = 0; y < height; ++y)
                std::memcpy(rgba.data() + static_cast<std::size_t>(y) * width * 4,
                            static_cast<const std::uint8_t*>(mapped.pData) +
                                static_cast<std::size_t>(y) * mapped.RowPitch,
                            static_cast<std::size_t>(width) * 4);
            context_->Unmap(staging, 0);
        }
    }
    release(staging);
    back->Release();
    return ok;
}

// The orbit places the eye at `pan + distance * (cp*sy, sp, -cp*cy)` looking
// back at `pan`, so screen right and up fall straight out of the angles.
void ModelView::camera_basis(float right[3], float up[3]) const {
    const float cp = std::cos(pitch_), sp = std::sin(pitch_);
    const float cy = std::cos(yaw_), sy = std::sin(yaw_);
    right[0] = cy;
    right[1] = 0.0f;
    right[2] = sy;
    up[0] = -sp * sy;
    up[1] = cp;
    up[2] = sp * cy;
}

void ModelView::update_animation() {
    anim_batches_.clear();
    anim_flat_.clear();
    if (anim_instances_.empty() || !anim_vbuf_) return;

    const unsigned long long now = ::GetTickCount64();
    const float seconds = static_cast<float>(now - anim_start_ms_) / 1000.0f;
    const float frame = seconds * kAnimationFramesPerSecond;

    for (std::vector<mesh::Vertex>& b : anim_buckets_) b.clear();
    for (const mapscene::AnimatedInstance& inst : anim_instances_) {
        mesh::append_model_at(anim_models_[inst.model], inst.xform, frame, anim_buckets_,
                              inst.bucket_base);
    }

    // Flatten into one upload, one batch per texture, exactly as the static
    // path does -- so both draw through the same shader and texture table.
    for (std::size_t b = 0; b < anim_buckets_.size(); ++b) {
        if (anim_buckets_[b].empty()) continue;
        if (anim_flat_.size() + anim_buckets_[b].size() > anim_capacity_) break;
        Batch batch;
        batch.start = static_cast<std::uint32_t>(anim_flat_.size());
        batch.count = static_cast<std::uint32_t>(anim_buckets_[b].size());
        batch.texture = (b < textures_.size() && textures_[b]) ? static_cast<int>(b) : -1;
        anim_flat_.insert(anim_flat_.end(), anim_buckets_[b].begin(), anim_buckets_[b].end());
        anim_batches_.push_back(batch);
    }
    if (anim_flat_.empty()) return;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context_->Map(anim_vbuf_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, anim_flat_.data(), anim_flat_.size() * sizeof(GpuVertex));
        context_->Unmap(anim_vbuf_, 0);
    }
}

bool ModelView::set_actors(const std::vector<ActorDef>& defs,
                           const std::vector<ActorInstance>& instances, std::wstring& error) {
    if (!ensure_device(error)) return false;
    if (defs.empty() || instances.empty()) return true;

    actor_defs_.reserve(defs.size());
    std::size_t max_frames = 0;
    for (const ActorDef& d : defs) {
        ActorGpu gpu;
        gpu.frame_ms = d.frame_ms > 1.0f ? d.frame_ms : 100.0f;
        for (const ActorFrame& f : d.frames) {
            if (f.width <= 0 || f.height <= 0 ||
                f.rgba.size() < static_cast<std::size_t>(f.width) * f.height * 4) {
                continue;
            }
            ID3D11ShaderResourceView* srv = upload_rgba(f.rgba.data(), f.width, f.height);
            if (!srv) continue;
            gpu.frames.push_back(srv);
            gpu.half_w.push_back(f.width * kSpriteUnitsPerPixel * 0.5f);
            gpu.half_h.push_back(f.height * kSpriteUnitsPerPixel * 0.5f);
            // The anchor is where the world position should land; the quad's
            // centre is offset from it by however far the anchor sits from the
            // middle of the canvas.
            gpu.off_x.push_back((f.width * 0.5f - f.origin_x) * kSpriteUnitsPerPixel);
            gpu.off_y.push_back((f.origin_y - f.height * 0.5f) * kSpriteUnitsPerPixel);
        }
        max_frames = std::max(max_frames, gpu.frames.size());
        actor_defs_.push_back(std::move(gpu));
    }

    for (const ActorInstance& inst : instances)
        if (inst.def < actor_defs_.size() && !actor_defs_[inst.def].frames.empty())
            actor_instances_.push_back(inst);

    if (actor_instances_.empty()) return true;

    D3D11_BUFFER_DESC bd{};
    actor_capacity_ = actor_instances_.size() * 6;
    bd.ByteWidth = static_cast<UINT>(actor_capacity_ * sizeof(GpuVertex));
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device_->CreateBuffer(&bd, nullptr, &actor_vbuf_))) {
        actor_instances_.clear();
        actor_capacity_ = 0;
        return true;   // the world still draws; only the actors are lost
    }
    (void)max_frames;

    // Actors move, so the redraw timer has to run even on a still map.
    ::SetTimer(hwnd_, kAnimationTimerId, 16, nullptr);
    return true;
}

void ModelView::draw_actors(const float eye[3]) {
    if (actor_instances_.empty() || !actor_vbuf_) return;

    // Screen right and up, mapped back through the display flip so the quads
    // come out facing the camera once the scene transform is applied.
    float right[3], up[3];
    camera_basis(right, up);
    const float fr[3] = {right[0], -right[1], -right[2]};
    const float fu[3] = {up[0], -up[1], -up[2]};

    const unsigned long long now = ::GetTickCount64();
    const float elapsed_ms = static_cast<float>(now - anim_start_ms_);

    // Back to front: these are alpha-keyed cut-outs drawn after the world.
    actor_order_.clear();
    for (std::size_t i = 0; i < actor_instances_.size(); ++i) {
        const float* p = actor_instances_[i].pos;
        const float dx = p[0] - eye[0], dy = p[1] - eye[1], dz = p[2] - eye[2];
        actor_order_.emplace_back(dx * dx + dy * dy + dz * dz, i);
    }
    std::sort(actor_order_.begin(), actor_order_.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });

    // The shader lights everything; pointing the normal along the key light
    // makes |dot| one, so sprites come out at full brightness like the client's.
    float flat[3] = {-0.45f, -0.75f, 0.5f};
    normalize3(flat);

    const UINT stride = sizeof(GpuVertex);
    const UINT offset = 0;
    context_->IASetVertexBuffers(0, 1, &actor_vbuf_, &stride, &offset);

    for (const auto& [depth, index] : actor_order_) {
        (void)depth;
        const ActorInstance& inst = actor_instances_[index];
        const ActorGpu& def = actor_defs_[inst.def];
        const std::size_t n = def.frames.size();
        const std::size_t f =
            n > 1 ? static_cast<std::size_t>(elapsed_ms / def.frame_ms) % n : 0;

        const float hw = def.half_w[f], hh = def.half_h[f];
        const float cx = inst.pos[0] + fr[0] * def.off_x[f] + fu[0] * def.off_y[f];
        const float cy = inst.pos[1] + fr[1] * def.off_x[f] + fu[1] * def.off_y[f];
        const float cz = inst.pos[2] + fr[2] * def.off_x[f] + fu[2] * def.off_y[f];

        const float uvs[4][2] = {{0, 1}, {1, 1}, {0, 0}, {1, 0}};
        const float sx[4] = {-1, 1, -1, 1};
        const float sy[4] = {-1, -1, 1, 1};
        mesh::Vertex corner[4];
        for (int k = 0; k < 4; ++k) {
            corner[k].pos[0] = cx + fr[0] * sx[k] * hw + fu[0] * sy[k] * hh;
            corner[k].pos[1] = cy + fr[1] * sx[k] * hw + fu[1] * sy[k] * hh;
            corner[k].pos[2] = cz + fr[2] * sx[k] * hw + fu[2] * sy[k] * hh;
            corner[k].normal[0] = flat[0];
            corner[k].normal[1] = flat[1];
            corner[k].normal[2] = flat[2];
            corner[k].uv[0] = uvs[k][0];
            corner[k].uv[1] = uvs[k][1];
        }

        static const int kOrder[6] = {0, 1, 2, 2, 1, 3};
        actor_verts_.clear();
        for (int k = 0; k < 6; ++k) actor_verts_.push_back(corner[kOrder[k]]);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context_->Map(actor_vbuf_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) continue;
        std::memcpy(mapped.pData, actor_verts_.data(), actor_verts_.size() * sizeof(GpuVertex));
        context_->Unmap(actor_vbuf_, 0);

        ID3D11ShaderResourceView* srv = def.frames[f];
        context_->PSSetShaderResources(0, 1, &srv);
        context_->Draw(6, 0);
    }
}

void ModelView::frame_camera() {
    yaw_ = 0.6f;
    pitch_ = 0.45f;
    pan_[0] = pan_[1] = pan_[2] = 0.0f;
    distance_ = radius_ * 3.0f;
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

void ModelView::render() {
    if (!device_ || !rtv_ || !dsv_) return;

    RECT rc{};
    ::GetClientRect(hwnd_, &rc);
    const int w = std::max<int>(rc.right - rc.left, 8);
    const int h = std::max<int>(rc.bottom - rc.top, 8);
    if (w != target_w_ || h != target_h_) resize();
    if (!rtv_ || !dsv_) return;

    const float clear_color[4] = {0.13f, 0.14f, 0.17f, 1.0f};
    context_->ClearRenderTargetView(rtv_, clear_color);
    context_->ClearDepthStencilView(dsv_, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    context_->OMSetRenderTargets(1, &rtv_, dsv_);

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(target_w_);
    vp.Height = static_cast<float>(target_h_);
    vp.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &vp);

    update_animation();

    if (!batches_.empty() && vbuf_) {
        // RSM authors models with +Y pointing down, so Y has to be turned over
        // for display. Negating Y alone is a reflection, which renders the whole
        // scene mirrored -- lettering on textures comes out backwards. Negating
        // Z as well makes this a 180-degree rotation about X instead: Y still
        // ends up pointing the right way, but handedness is preserved. The extra
        // Z negation only spins the world half a turn about the vertical, which
        // an orbiting camera cannot tell from a different starting azimuth.
        const Mat4 flip = scaling(1.0f, -1.0f, -1.0f);
        const Mat4 recenter = translation(-center_[0], -center_[1], -center_[2]);
        const Mat4 model_m = multiply(recenter, flip);

        const float cp = std::cos(pitch_), sp = std::sin(pitch_);
        const float cy = std::cos(yaw_), sy = std::sin(yaw_);
        const float eye[3] = {pan_[0] + distance_ * cp * sy,
                              pan_[1] + distance_ * sp,
                              pan_[2] - distance_ * cp * cy};
        const float at[3] = {pan_[0], pan_[1], pan_[2]};
        // Taking up from the orbit angles instead of world +Y keeps the basis
        // well conditioned when the camera looks straight down or rolls past
        // the pole, where a fixed up would collapse into the view direction.
        float right[3], up[3];
        camera_basis(right, up);   // `right` is unused here; `up` is the point
        (void)right;

        const float near_z = std::max(radius_ * 0.01f, 1e-3f);
        const Mat4 view = look_at_lh(eye, at, up);
        const Mat4 proj = perspective_lh(0.8f, static_cast<float>(target_w_) /
                                                   static_cast<float>(target_h_),
                                         near_z, radius_ * 200.0f);

        Constants c{};
        c.mvp = multiply(multiply(model_m, view), proj);
        // Key light roughly over the viewer's shoulder.
        c.light[0] = -0.45f;
        c.light[1] = -0.75f;
        c.light[2] = 0.5f;
        c.material[0] = model_alpha_;
        // Normalise the world's colours against their own brightest channel, so
        // only the cast survives and no map comes out darker than before.
        float sum[3] = {ambient_[0] + diffuse_[0], ambient_[1] + diffuse_[1],
                        ambient_[2] + diffuse_[2]};
        const float peak = std::max(sum[0], std::max(sum[1], sum[2]));
        for (int i = 0; i < 3; ++i) c.tint[i] = (peak > 1e-4f) ? sum[i] / peak : 1.0f;
        c.tint[3] = 1.0f;

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context_->Map(cbuf_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &c, sizeof c);
            context_->Unmap(cbuf_, 0);
        }

        const UINT stride = sizeof(GpuVertex);
        const UINT offset = 0;
        context_->IASetInputLayout(layout_);
        context_->IASetVertexBuffers(0, 1, &vbuf_, &stride, &offset);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(vs_, nullptr, 0);
        context_->PSSetShader(ps_, nullptr, 0);
        context_->VSSetConstantBuffers(0, 1, &cbuf_);
        context_->PSSetConstantBuffers(0, 1, &cbuf_);
        context_->PSSetSamplers(0, 1, &sampler_);
        context_->RSSetState(raster_);
        context_->OMSetDepthStencilState(depth_, 0);
        const float blend_factor[4] = {0, 0, 0, 0};
        context_->OMSetBlendState(blend_, blend_factor, 0xFFFFFFFF);

        for (const Batch& b : batches_) {
            ID3D11ShaderResourceView* srv = white_;
            if (b.texture >= 0 && textures_[static_cast<std::size_t>(b.texture)])
                srv = textures_[static_cast<std::size_t>(b.texture)];
            context_->PSSetShaderResources(0, 1, &srv);
            context_->Draw(b.count, b.start);
        }

        // The moving parts, from their own buffer, through the same state.
        if (!anim_batches_.empty() && anim_vbuf_) {
            context_->IASetVertexBuffers(0, 1, &anim_vbuf_, &stride, &offset);
            for (const Batch& b : anim_batches_) {
                ID3D11ShaderResourceView* srv = white_;
                if (b.texture >= 0 && textures_[static_cast<std::size_t>(b.texture)])
                    srv = textures_[static_cast<std::size_t>(b.texture)];
                context_->PSSetShaderResources(0, 1, &srv);
                context_->Draw(b.count, b.start);
            }
        }

        draw_actors(eye);
    }

    swap_->Present(1, 0);
}

} // namespace render
