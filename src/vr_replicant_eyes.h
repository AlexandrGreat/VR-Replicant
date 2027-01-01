// Direct-to-eyes output: the game picture is submitted to the SteamVR compositor as the scene of each eye,
// with the head pose it was rendered from, so the compositor can re-aim it at display rate.
// Included inside namespace vrscreen by vr_replicant_screen.h.
#pragma once

volatile float g_direct_fov = 1.8f;     // vertical FOV the game must render so that both eyes are covered
volatile float g_direct_brightness = 1.0f;
// setting: render a frame shaped like what the lenses see, so that no pixels are spent outside of it
volatile bool g_lens_shape = true;
volatile float g_shaped_fov = 1.8f, g_shaped_aspect = 1.0f;
vr::IVRCompositor* g_compositor;

constexpr int kRing = 3;  // copies per eye, so the VR thread never reads the one being written
// where a frame was rendered from, in game space: the camera between the eyes
struct Camera { float right[3], up[3], ahead[3], center[3], near_clip, eye_distance, aspect; };
volatile bool g_depth_fix = true;     // setting: in stereo, move the older eye to the newest camera using depth
volatile bool g_depth_found;          // the game's depth buffer is known
// warp: p_old = rotation * p_new + shift, in view space (right, up, ahead)
struct Warp { float rotation[3][3], shift[3]; };
struct EyeImage {
    HANDLE handle, depth;
    vr::HmdMatrix34_t pose;
    float fov, aspect;
    Camera camera;
    bool warped;
    Warp warp;
    unsigned frame;
};
struct Published { EyeImage eye[2]; bool active; unsigned generation, serial; };

SRWLOCK g_eye_lock = SRWLOCK_INIT;
Published g_published;
ID3D11Texture2D* g_ring[2][kRing];  // on the game's device
ID3D11Texture2D* g_depth_ring[2][kRing];
unsigned g_published_frames;
EyeImage g_pending[2];              // stereo: kept until the pair is complete
int g_ring_at[2];
unsigned g_generation;
IDXGIAdapter* g_adapter;
HANDLE g_vr_thread;
volatile bool g_vr_stop;

void ReleaseRing() {
    for (auto& eye : g_ring)
        for (auto& texture : eye)
            if (texture) { texture->Release(); texture = nullptr; }
    for (auto& eye : g_depth_ring)
        for (auto& texture : eye)
            if (texture) { texture->Release(); texture = nullptr; }
}

// render thread: copy the finished frame into a texture the VR thread can open
bool CopyEye(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* back, int eye, EyeImage& out) {
    D3D11_TEXTURE2D_DESC desc, old{};
    back->GetDesc(&desc);
    if (g_ring[0][0]) g_ring[0][0]->GetDesc(&old);
    if (!g_ring[0][0] || old.Width != desc.Width || old.Height != desc.Height || old.Format != desc.Format) {
        ReleaseRing();
        D3D11_TEXTURE2D_DESC own = desc;
        own.MipLevels = own.ArraySize = 1;
        own.SampleDesc.Count = 1;
        own.SampleDesc.Quality = 0;
        own.Usage = D3D11_USAGE_DEFAULT;
        own.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        own.CPUAccessFlags = 0;
        own.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        for (auto& side : g_ring)
            for (auto& texture : side)
                if (FAILED(device->CreateTexture2D(&own, nullptr, &texture))) { ReleaseRing(); return false; }
        ++g_generation;
    }
    g_ring_at[eye] = (g_ring_at[eye] + 1) % kRing;
    ID3D11Texture2D* target = g_ring[eye][g_ring_at[eye]];
    if (desc.SampleDesc.Count > 1) context->ResolveSubresource(target, 0, back, 0, desc.Format);
    else context->CopyResource(target, back);
    IDXGIResource* resource = nullptr;
    if (FAILED(target->QueryInterface(__uuidof(IDXGIResource), reinterpret_cast<void**>(&resource)))) return false;
    resource->GetSharedHandle(&out.handle);
    resource->Release();
    out.aspect = static_cast<float>(desc.Width) / desc.Height;
    return true;
}

// the depth of the frame, as an ordinary texture the VR thread can open
HANDLE CopyDepth(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* depth, int eye) {
    D3D11_TEXTURE2D_DESC desc, old{};
    depth->GetDesc(&desc);
    ID3D11Texture2D*& target = g_depth_ring[eye][g_ring_at[eye]];
    if (target) target->GetDesc(&old);
    if (!target || old.Width != desc.Width || old.Height != desc.Height) {
        if (target) { target->Release(); target = nullptr; }
        desc.Format = DXGI_FORMAT_R32_FLOAT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags = 0;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &target))) return nullptr;
        ++g_generation;
    }
    context->CopyResource(target, depth);
    IDXGIResource* resource = nullptr;
    if (FAILED(target->QueryInterface(__uuidof(IDXGIResource), reinterpret_cast<void**>(&resource)))) return nullptr;
    HANDLE handle = nullptr;
    resource->GetSharedHandle(&handle);
    resource->Release();
    return handle;
}

float Dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// from the newest camera to the one an older picture of this eye was rendered with; false: too different (a cut)
bool MakeWarp(const Camera& from, const Camera& to, int eye, Warp& warp) {
    const float side = (eye == 0 ? -0.5f : 0.5f) * to.eye_distance;
    float moved[3];
    for (int i = 0; i < 3; ++i)
        moved[i] = to.center[i] + to.right[i] * side - from.center[i] - from.right[i] * side;
    const float* old_axes[3] = {from.right, from.up, from.ahead};
    const float* new_axes[3] = {to.right, to.up, to.ahead};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) warp.rotation[row][column] = Dot(old_axes[row], new_axes[column]);
        warp.shift[row] = Dot(old_axes[row], moved);
    }
    return Dot(moved, moved) < 1.0f && Dot(from.ahead, to.ahead) > 0.9f;
}

// one game frame of the first-person view; in stereo the frames alternate between the eyes
void Publish(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* back, const vr::HmdMatrix34_t& pose,
             float fov, int eye, bool stereo, const Camera& camera, ID3D11Texture2D* depth, ID3D11Texture2D* right) {
    if (!g_adapter) {  // the VR thread has to use the same graphics card as the game
        IDXGIDevice* dxgi = nullptr;
        if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi)))) {
            dxgi->GetAdapter(&g_adapter);
            dxgi->Release();
        }
    }
    EyeImage image{};
    image.pose = pose;
    image.fov = fov;
    image.camera = camera;
    image.frame = ++g_published_frames;
    const int slot = stereo ? eye : 0;
    if (!CopyEye(device, context, back, slot, image)) return;
    if (camera.aspect > 0) image.aspect = camera.aspect;
    const bool fix = stereo && g_depth_fix && depth;
    if (fix) image.depth = CopyDepth(device, context, depth, slot);
    EyeImage second = image;  // right: the other eye's picture of the same frame, never together with stereo
    if (right && !CopyEye(device, context, right, 1, second)) right = nullptr;
    if (right && camera.aspect > 0) second.aspect = camera.aspect;
    context->Flush();
    EyeImage shown[2] = {image, right ? second : image};
    if (stereo) {
        g_pending[eye] = image;
        if (!fix) {
            if (eye != 1 || !g_pending[0].handle) return;  // show complete pairs only
            shown[0] = g_pending[0];
            shown[1] = g_pending[1];
        } else {
            // every frame: the new eye as it is, the other one moved to where the camera is now
            EyeImage old = g_pending[eye ^ 1];
            if (old.handle && old.depth && image.frame - old.frame == 1
                && MakeWarp(old.camera, camera, eye ^ 1, old.warp)) {
                old.warped = true;
                old.pose = pose;
                shown[eye ^ 1] = old;
            }
        }
    } else {
        g_pending[0] = g_pending[1] = image;
    }
    AcquireSRWLockExclusive(&g_eye_lock);
    g_published.eye[0] = shown[0];
    g_published.eye[1] = shown[1];
    ++g_published.serial;
    g_published.generation = g_generation;
    g_published.active = true;
    ReleaseSRWLockExclusive(&g_eye_lock);
}

void Idle() {  // menus, cutscenes without tracking: the compositor gets black, the flat screen is shown
    AcquireSRWLockExclusive(&g_eye_lock);
    g_published.active = false;
    ReleaseSRWLockExclusive(&g_eye_lock);
}

// Moves a picture to another camera position: for every pixel of the new view, find the point of the old picture
// that lands there, using the old picture's depth. What the old picture could not see (behind an object) is taken
// from the other eye's fresh picture, which looks from a different side.
const char* kWarpShader = R"(
cbuffer Warp : register(b0) { float4 row0; float4 row1; float4 row2; float4 lens; };  // tan x, tan y, near, eye shift
Texture2D picture : register(t0);
Texture2D<float> depth : register(t1);
Texture2D fresh : register(t2);
Texture2D<float> fresh_depth : register(t3);
SamplerState smooth : register(s0);
SamplerState nearest : register(s1);
struct Pixel { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Pixel VS(uint id : SV_VertexID) {
    Pixel p;
    p.uv = float2(id == 1 ? 2 : 0, id == 2 ? 2 : 0);
    p.position = float4(p.uv.x * 2 - 1, 1 - p.uv.y * 2, 0, 1);
    return p;
}
float2 project(float3 p) { return float2(p.x / (p.z * lens.x) * 0.5 + 0.5, 0.5 - p.y / (p.z * lens.y) * 0.5); }
float far_at(Texture2D<float> map, float2 at) { return lens.z / max(1 - map.SampleLevel(nearest, at, 0), 1e-7); }
struct Found { float2 at; float distance; bool valid; };
Found find(Texture2D<float> map, float3 direction, float3 shift, float2 at) {
    float3 p = direction;
    for (int i = 0; i < 5; ++i) {
        p = direction * max((far_at(map, at) - shift.z) / max(direction.z, 0.1), 0) + shift;
        if (p.z > 0.001) at = project(p);
    }
    Found found;
    found.at = at;
    found.distance = far_at(map, at);
    // the point must really be there in the picture, not something in front of it
    found.valid = all(at >= 0) && all(at <= 1) && abs(found.distance - p.z) < 0.03 * p.z + 0.01;
    return found;
}
float4 PS(Pixel input) : SV_Target {
    float3 ray = float3((input.uv.x * 2 - 1) * lens.x, (1 - input.uv.y * 2) * lens.y, 1);
    float3 direction = float3(dot(row0.xyz, ray), dot(row1.xyz, ray), dot(row2.xyz, ray));
    float3 shift = float3(row0.w, row1.w, row2.w);
    // two starting points, for what is far and for what is near; the nearer of two real answers hides the other
    Found back = find(depth, direction, shift, project(direction));
    float near_start = far_at(depth, input.uv);
    Found front = find(depth, direction, shift, project(direction * near_start + shift));
    if (front.valid && (!back.valid || front.distance < back.distance)) return picture.SampleLevel(smooth, front.at, 0);
    if (back.valid) return picture.SampleLevel(smooth, back.at, 0);
    float3 side = float3(lens.w, 0, 0);
    Found other = find(fresh_depth, ray, side, input.uv);
    if (other.valid) return fresh.SampleLevel(smooth, other.at, 0);
    return picture.SampleLevel(smooth, back.distance > front.distance ? back.at : front.at, 0);
}
)";

struct Warper {
    int state;  // 0 not tried, 1 works, -1 failed
    ID3D11VertexShader* vertex;
    ID3D11PixelShader* pixel;
    ID3D11Buffer* constants;
    ID3D11SamplerState* samplers[2];
    ID3D11Texture2D* out[2];
    ID3D11RenderTargetView* target[2];
};

void ReleaseWarper(Warper& w) {
    for (int i = 0; i < 2; ++i) {
        if (w.samplers[i]) w.samplers[i]->Release();
        if (w.target[i]) w.target[i]->Release();
        if (w.out[i]) w.out[i]->Release();
    }
    if (w.vertex) w.vertex->Release();
    if (w.pixel) w.pixel->Release();
    if (w.constants) w.constants->Release();
    w = {};
}

bool CreateWarper(ID3D11Device* device, Warper& w) {
    HMODULE library = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = library ? reinterpret_cast<pD3DCompile>(GetProcAddress(library, "D3DCompile")) : nullptr;
    if (!compile) return false;
    ID3DBlob *vertex = nullptr, *pixel = nullptr;
    const size_t size = strlen(kWarpShader);
    bool ok = SUCCEEDED(compile(kWarpShader, size, nullptr, nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vertex, nullptr))
              && SUCCEEDED(compile(kWarpShader, size, nullptr, nullptr, nullptr, "PS", "ps_5_0", 0, 0, &pixel, nullptr))
              && SUCCEEDED(device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &w.vertex))
              && SUCCEEDED(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &w.pixel));
    if (vertex) vertex->Release();
    if (pixel) pixel->Release();
    D3D11_BUFFER_DESC buffer{64, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    ok = ok && SUCCEEDED(device->CreateBuffer(&buffer, nullptr, &w.constants))
         && SUCCEEDED(device->CreateSamplerState(&sampler, &w.samplers[0]));
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    return ok && SUCCEEDED(device->CreateSamplerState(&sampler, &w.samplers[1]));
}

// returns the moved picture, or the picture itself if that is not possible
ID3D11Texture2D* Move(ID3D11Device* device, ID3D11DeviceContext* context, Warper& w, int eye,
                      ID3D11Texture2D* picture, ID3D11Texture2D* depth, const EyeImage& image, ID3D11Texture2D* fresh,
                      ID3D11Texture2D* fresh_depth) {
    if (!w.state) {
        w.state = CreateWarper(device, w) ? 1 : -1;
        Log(w.state > 0 ? "Stereo depth fix is working" : "Stereo depth fix: cannot create the shader");
    }
    if (w.state < 0) return picture;
    D3D11_TEXTURE2D_DESC desc, old{};
    picture->GetDesc(&desc);
    if (w.out[eye]) w.out[eye]->GetDesc(&old);
    if (!w.out[eye] || old.Width != desc.Width || old.Height != desc.Height || old.Format != desc.Format) {
        if (w.target[eye]) { w.target[eye]->Release(); w.target[eye] = nullptr; }
        if (w.out[eye]) { w.out[eye]->Release(); w.out[eye] = nullptr; }
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &w.out[eye]))
            || FAILED(device->CreateRenderTargetView(w.out[eye], nullptr, &w.target[eye])))
            return picture;
    }
    ID3D11ShaderResourceView* views[4] = {};
    ID3D11Texture2D* inputs[4] = {picture, depth, fresh, fresh_depth};
    bool done = true;
    for (int i = 0; i < 4; ++i)
        done = done && SUCCEEDED(device->CreateShaderResourceView(inputs[i], nullptr, &views[i]));
    if (done) {
        const float ty = tanf(image.fov / 2.0f);
        float data[16] = {};
        for (int row = 0; row < 3; ++row) {
            memcpy(data + 4 * row, image.warp.rotation[row], 3 * sizeof(float));
            data[4 * row + 3] = image.warp.shift[row];
        }
        data[12] = ty * image.aspect;
        data[13] = ty;
        data[14] = image.camera.near_clip;
        data[15] = (eye == 0 ? -1.0f : 1.0f) * image.camera.eye_distance;  // from the other eye to this one
        context->UpdateSubresource(w.constants, 0, nullptr, data, 0, 0);
        D3D11_VIEWPORT viewport{0, 0, static_cast<float>(desc.Width), static_cast<float>(desc.Height), 0, 1};
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(w.vertex, nullptr, 0);
        context->PSSetShader(w.pixel, nullptr, 0);
        context->PSSetConstantBuffers(0, 1, &w.constants);
        context->PSSetSamplers(0, 2, w.samplers);
        context->PSSetShaderResources(0, 4, views);
        context->RSSetViewports(1, &viewport);
        context->OMSetRenderTargets(1, &w.target[eye], nullptr);
        context->Draw(3, 0);
        ID3D11ShaderResourceView* none[4] = {};
        ID3D11RenderTargetView* no_target = nullptr;
        context->PSSetShaderResources(0, 4, none);
        context->OMSetRenderTargets(1, &no_target, nullptr);
    }
    for (ID3D11ShaderResourceView* view : views)
        if (view) view->Release();
    return done ? w.out[eye] : picture;
}

// SteamVR takes shared textures only from a device whose adapter comes from a DXGI 1.1 factory, and the game
// uses an older one: find the same graphics card again through a new factory
IDXGIAdapter1* ModernAdapter(IDXGIAdapter* game) {
    using CreateFn = HRESULT(WINAPI*)(REFIID, void**);
    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    auto create = dxgi ? reinterpret_cast<CreateFn>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
    IDXGIFactory1* factory = nullptr;
    DXGI_ADAPTER_DESC wanted{};
    if (!create || FAILED(game->GetDesc(&wanted))
        || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))))
        return nullptr;
    IDXGIAdapter1* found = nullptr;
    for (UINT i = 0; !found && factory->EnumAdapters1(i, &found) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        found->GetDesc1(&desc);
        if (memcmp(&desc.AdapterLuid, &wanted.AdapterLuid, sizeof(LUID)) != 0) {
            found->Release();
            found = nullptr;
        }
    }
    factory->Release();
    return found;
}

// interface layer, defined in vr_replicant_hud.h: the VR thread shows it with its own device, like the eyes
void ShowHud(ID3D11Device* device, ID3D11DeviceContext* context, bool closing);

// Some ways of connecting a headset (seen with Quest Link) refuse the game's 10 bit picture. It is then redrawn
// in 8 bits on the VR device
const char* kEightShader = R"(
Texture2D picture : register(t0);
float4 VS(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); }
float4 PS(float4 position : SV_Position) : SV_Target { return float4(picture.Load(int3(position.xy, 0)).rgb, 1); }
)";

struct Eight {
    ID3D11VertexShader* vertex;
    ID3D11PixelShader* pixel;
    ID3D11Texture2D* out[2];
    ID3D11RenderTargetView* target[2];
};

bool CreateEight(ID3D11Device* device, Eight& e) {
    HMODULE library = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = library ? reinterpret_cast<pD3DCompile>(GetProcAddress(library, "D3DCompile")) : nullptr;
    if (!compile) return false;
    ID3DBlob *vertex = nullptr, *pixel = nullptr;
    const size_t size = strlen(kEightShader);
    bool ok = SUCCEEDED(compile(kEightShader, size, nullptr, nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vertex, nullptr))
              && SUCCEEDED(compile(kEightShader, size, nullptr, nullptr, nullptr, "PS", "ps_5_0", 0, 0, &pixel, nullptr))
              && SUCCEEDED(device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &e.vertex))
              && SUCCEEDED(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &e.pixel));
    if (vertex) vertex->Release();
    if (pixel) pixel->Release();
    return ok;
}

ID3D11Texture2D* ToEight(ID3D11Device* device, ID3D11DeviceContext* context, Eight& e, int eye, ID3D11Texture2D* from) {
    if (!e.pixel && !CreateEight(device, e)) return nullptr;
    D3D11_TEXTURE2D_DESC desc, old{};
    from->GetDesc(&desc);
    if (e.out[eye]) e.out[eye]->GetDesc(&old);
    if (!e.out[eye] || old.Width != desc.Width || old.Height != desc.Height) {
        if (e.target[eye]) { e.target[eye]->Release(); e.target[eye] = nullptr; }
        if (e.out[eye]) { e.out[eye]->Release(); e.out[eye] = nullptr; }
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.CPUAccessFlags = desc.MiscFlags = 0;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &e.out[eye]))
            || FAILED(device->CreateRenderTargetView(e.out[eye], nullptr, &e.target[eye])))
            return nullptr;
    }
    ID3D11ShaderResourceView* view = nullptr;
    if (!e.target[eye] || FAILED(device->CreateShaderResourceView(from, nullptr, &view))) return nullptr;
    D3D11_VIEWPORT viewport{0, 0, static_cast<float>(desc.Width), static_cast<float>(desc.Height), 0, 1};
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(e.vertex, nullptr, 0);
    context->PSSetShader(e.pixel, nullptr, 0);
    context->RSSetViewports(1, &viewport);
    context->OMSetRenderTargets(1, &e.target[eye], nullptr);
    context->PSSetShaderResources(0, 1, &view);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* no_view = nullptr;
    ID3D11RenderTargetView* no_target = nullptr;
    context->PSSetShaderResources(0, 1, &no_view);
    context->OMSetRenderTargets(1, &no_target, nullptr);
    view->Release();
    return e.out[eye];
}

void ReleaseEight(Eight& e) {
    for (int eye = 0; eye < 2; ++eye) {
        if (e.target[eye]) e.target[eye]->Release();
        if (e.out[eye]) e.out[eye]->Release();
    }
    if (e.vertex) e.vertex->Release();
    if (e.pixel) e.pixel->Release();
    e = {};
}

DWORD WINAPI VrThread(LPVOID) {
    while (!g_adapter && !g_vr_stop) Sleep(50);
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGIAdapter1* adapter = g_vr_stop ? nullptr : ModernAdapter(g_adapter);
    HRESULT created = adapter ? D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                                                  D3D11_SDK_VERSION, &device, nullptr, &context)
                              : E_FAIL;
    if (adapter) adapter->Release();
    if (FAILED(created)) {
        Log("VR thread: no Direct3D device");
        return 0;
    }
    ID3D11Texture2D* black = nullptr;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = 16;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    uint32_t pixels[256] = {};
    D3D11_SUBRESOURCE_DATA data{pixels, 64, 0};
    device->CreateTexture2D(&desc, &data, &black);

    // the compositor gets private copies: it may refuse textures that are shared resources themselves
    ID3D11Texture2D* own[2] = {};
    bool submitted = false, open_reported = false, wait_reported = false;
    Log("VR thread started");
    struct Opened { HANDLE handle; ID3D11Texture2D* texture; } opened[4 * kRing] = {};
    unsigned generation = 0;
    int next = 0;
    float shown_brightness = 1.0f;
    Warper warper{};
    ID3D11Texture2D* own_depth[2] = {};
    ID3D11Texture2D* moved[2] = {};  // the older eye after the depth fix
    unsigned warped_serial[2] = {};
    bool reported = false;
    Eight eight{};
    bool eight_bit = false;  // the compositor has refused the game's format
    auto open = [&](HANDLE handle) -> ID3D11Texture2D* {
        for (const Opened& o : opened)
            if (o.handle == handle) return o.texture;
        ID3D11Texture2D* texture = nullptr;
        if (FAILED(device->OpenSharedResource(handle, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture))))
            return nullptr;
        Opened& slot = opened[next++ % (4 * kRing)];
        if (slot.texture) slot.texture->Release();
        slot = {handle, texture};
        return texture;
    };

    while (!g_vr_stop) {
        vr::VREvent_t event;
        while (g_system->PollNextEvent(&event, sizeof(event))) {
            if (event.eventType == vr::VREvent_Quit) {  // SteamVR is closing: answer, or it kills the game
                g_system->AcknowledgeQuit_Exiting();
                g_vr_stop = true;
            }
        }
        if (g_vr_stop) break;
        // paces this thread at the headset's rate
        vr::EVRCompositorError waited = g_compositor->WaitGetPoses(nullptr, 0, nullptr, 0);
        if (waited != vr::VRCompositorError_None && !wait_reported) {
            char text[64];
            snprintf(text, sizeof(text), "WaitGetPoses error %d", waited);
            Log(text);
            wait_reported = true;
        }

        AcquireSRWLockShared(&g_eye_lock);
        Published frame = g_published;
        ReleaseSRWLockShared(&g_eye_lock);
        if (frame.generation != generation) {  // the game's textures were recreated
            for (Opened& o : opened) {
                if (o.texture) o.texture->Release();
                o = {};
            }
            generation = frame.generation;
        }
        if (shown_brightness != g_direct_brightness) {
            shown_brightness = g_direct_brightness;
            g_compositor->FadeToColor(0.0f, 0, 0, 0, 1.0f - shown_brightness, false);
        }
        for (int eye = 0; eye < 2; ++eye) {
            const vr::Hmd_Eye side = eye == 0 ? vr::Eye_Left : vr::Eye_Right;
            const EyeImage& image = frame.eye[eye];
            ID3D11Texture2D* source = frame.active ? open(image.handle) : nullptr;
            ID3D11Texture2D* texture = nullptr;
            if (source) {
                D3D11_TEXTURE2D_DESC wanted, current{};
                source->GetDesc(&wanted);
                wanted.MiscFlags = 0;
                if (own[eye]) own[eye]->GetDesc(&current);
                if (!own[eye] || current.Width != wanted.Width || current.Height != wanted.Height
                    || current.Format != wanted.Format) {
                    if (own[eye]) { own[eye]->Release(); own[eye] = nullptr; }
                    char text[80];
                    snprintf(text, sizeof(text), "Eye picture: %ux%u, format %d", wanted.Width, wanted.Height, wanted.Format);
                    Log(text);
                    device->CreateTexture2D(&wanted, nullptr, &own[eye]);
                }
                if (own[eye]) {
                    context->CopyResource(own[eye], source);
                    texture = own[eye];
                }
                if (own[eye] && image.warped) {
                    if (warped_serial[eye] != frame.serial) {  // once per new picture
                        ID3D11Texture2D* depth = open(image.depth);
                        ID3D11Texture2D* fresh = open(frame.eye[eye ^ 1].handle);
                        ID3D11Texture2D* fresh_depth = open(frame.eye[eye ^ 1].depth);
                        if (depth && fresh && fresh_depth) {
                            D3D11_TEXTURE2D_DESC desc{}, current_depth{};
                            depth->GetDesc(&desc);
                            desc.MiscFlags = 0;
                            if (own_depth[eye]) own_depth[eye]->GetDesc(&current_depth);
                            if (!own_depth[eye] || current_depth.Width != desc.Width || current_depth.Height != desc.Height) {
                                if (own_depth[eye]) { own_depth[eye]->Release(); own_depth[eye] = nullptr; }
                                device->CreateTexture2D(&desc, nullptr, &own_depth[eye]);
                            }
                            if (own_depth[eye]) {
                                context->CopyResource(own_depth[eye], depth);
                                moved[eye] = Move(device, context, warper, eye, own[eye], own_depth[eye], image, fresh,
                                                  fresh_depth);
                                warped_serial[eye] = frame.serial;
                            }
                        }
                    }
                    if (warped_serial[eye] == frame.serial) texture = moved[eye];
                }
            } else if (frame.active && !open_reported) {
                Log("Cannot open the game texture on the VR device");
                open_reported = true;
            }
            vr::EVRCompositorError error;
            if (texture && eight_bit) texture = ToEight(device, context, eight, eye, texture);
            if (texture) {
                // the part of the game picture that matches this eye's lens (OpenVR: "top" is the downward tangent)
                float left, right, top, bottom;
                g_system->GetProjectionRaw(side, &left, &right, &top, &bottom);
                float ty = tanf(image.fov / 2.0f), tx = ty * image.aspect;
                vr::VRTextureBounds_t bounds{0.5f + left / (2 * tx), 0.5f - bottom / (2 * ty), 0.5f + right / (2 * tx),
                                             0.5f - top / (2 * ty)};
                vr::VRTextureWithPose_t shot;
                shot.handle = texture;
                shot.eType = vr::TextureType_DirectX;
                shot.eColorSpace = g_linear ? vr::ColorSpace_Linear : vr::ColorSpace_Gamma;
                shot.mDeviceToAbsoluteTracking = image.pose;
                error = g_compositor->Submit(side, &shot, &bounds, vr::Submit_TextureWithPose);
                if (error == vr::VRCompositorError_None && !submitted) {
                    Log("First game frame accepted by the headset");
                    submitted = true;
                }
            } else {
                vr::Texture_t empty{black, vr::TextureType_DirectX, vr::ColorSpace_Gamma};
                error = g_compositor->Submit(side, &empty);
            }
            if (error == vr::VRCompositorError_TextureUsesUnsupportedFormat && texture && !eight_bit) {
                Log("The headset refuses the game's 10 bit picture: sending it in 8 bits");
                eight_bit = true;
            } else if (error != vr::VRCompositorError_None && !reported) {
                char text[64];
                snprintf(text, sizeof(text), "Compositor submit error %d", error);
                Log(text);
                reported = true;
            }
        }
        g_compositor->PostPresentHandoff();
        ShowHud(device, context, false);
    }
    ShowHud(device, context, true);
    for (Opened& o : opened)
        if (o.texture) o.texture->Release();
    ReleaseWarper(warper);
    ReleaseEight(eight);
    for (ID3D11Texture2D* depth : own_depth)
        if (depth) depth->Release();
    if (black) black->Release();
    for (ID3D11Texture2D* texture : own)
        if (texture) texture->Release();
    context->Release();
    device->Release();
    return 0;
}

// the game's vertical FOV has to reach the widest tangent of either eye, plus a small margin for head motion
void StartDirect() {
    float widest = 0, tall = 0, broad = 0;
    for (vr::Hmd_Eye side : {vr::Eye_Left, vr::Eye_Right}) {
        float left, right, top, bottom;
        g_system->GetProjectionRaw(side, &left, &right, &top, &bottom);
        widest = fmaxf(widest, fmaxf(fabsf(top), fabsf(bottom)));
        widest = fmaxf(widest, fmaxf(fabsf(left), fabsf(right)) * 9.0f / 16.0f);
        tall = fmaxf(tall, fmaxf(fabsf(top), fabsf(bottom)));
        broad = fmaxf(broad, fmaxf(fabsf(left), fabsf(right)));
    }
    g_direct_fov = fminf(2.0f, 2.0f * atanf(widest * 1.05f));
    // a margin around the lenses, so that turning the head doesn't show the edge of the picture
    g_shaped_fov = fminf(2.0f, 2.0f * atanf(tall * 1.08f));
    g_shaped_aspect = broad * 1.12f / tanf(g_shaped_fov / 2.0f);
    char text[160];
    snprintf(text, sizeof(text), "Direct output: game FOV %.2f rad; lenses %.2f x %.2f, shaped frame: FOV %.2f, aspect %.2f",
             g_direct_fov, broad, tall, g_shaped_fov, g_shaped_aspect);
    Log(text);
    g_vr_thread = CreateThread(nullptr, 0, VrThread, nullptr, 0, nullptr);
}

void StopDirect() {
    g_vr_stop = true;
    if (g_vr_thread) {
        WaitForSingleObject(g_vr_thread, 2000);
        CloseHandle(g_vr_thread);
        g_vr_thread = nullptr;
    }
    ReleaseRing();
    if (g_adapter) { g_adapter->Release(); g_adapter = nullptr; }
}

bool SteamVrRunning() {
    bool found = false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry{sizeof(entry)};
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok && !found; ok = Process32NextW(snapshot, &entry))
        found = _wcsicmp(entry.szExeFile, L"vrserver.exe") == 0;
    CloseHandle(snapshot);
    return found;
}
