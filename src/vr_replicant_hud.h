// Interface layer for direct output: the game's 2D draws are redirected into a transparent texture of their own,
// which is shown as a flat layer in front of the head. The eye pictures stay free of interface.
// Included inside namespace vrscreen by vr_replicant_screen.h.
#pragma once

volatile bool g_hud_layer = true;  // setting, on at every start and not saved
volatile float g_hud_size = 1.0f;  // setting: size of the moved bars, map and subtitles
volatile bool g_hud_redirect;      // decided at every Present

constexpr UINT kUiStride = 72;     // size of an interface vertex, the draws are recognized by it
vr::VROverlayHandle_t g_hud[4];  // [0] what belongs to the world, then the parts moved into view
SRWLOCK g_hud_lock = SRWLOCK_INIT;  // the game records its draws on several threads
ID3D11Texture2D* g_layer;           // drawn into by the game
ID3D11RenderTargetView* g_layer_view;
ID3D11Texture2D* g_layer_out;       // single sample copy for the overlay
volatile UINT g_screen_width, g_screen_height;

struct LayerBlend { ID3D11BlendState* game; ID3D11BlendState* layer; };
LayerBlend g_blends[64];
int g_blend_count;

bool g_draws_hooked;

// the game's blend state, changed so that the layer also collects coverage in its alpha (premultiplied)
ID3D11BlendState* BlendForLayer(ID3D11Device* device, ID3D11BlendState* game) {
    for (int i = 0; i < g_blend_count; ++i)
        if (g_blends[i].game == game) return g_blends[i].layer;
    if (g_blend_count == 64) return game;
    D3D11_BLEND_DESC desc{};
    game->GetDesc(&desc);  // only blending states get here, see Overlays()
    D3D11_RENDER_TARGET_BLEND_DESC& target = desc.RenderTarget[0];
    const bool additive = target.DestBlend == D3D11_BLEND_ONE;  // glows add light but cover nothing
    target.SrcBlendAlpha = additive ? D3D11_BLEND_ZERO : D3D11_BLEND_ONE;
    target.DestBlendAlpha = additive ? D3D11_BLEND_ONE : D3D11_BLEND_INV_SRC_ALPHA;
    target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    target.RenderTargetWriteMask |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
    ID3D11BlendState* layer = nullptr;
    if (FAILED(device->CreateBlendState(&desc, &layer))) return game;
    game->AddRef();  // keeps the address from being reused for another state
    g_blends[g_blend_count++] = {game, layer};
    return layer;
}

// the layer matching the target the game is drawing into
ID3D11RenderTargetView* LayerFor(ID3D11Device* device, ID3D11DeviceContext* context,
                                 const D3D11_TEXTURE2D_DESC& target, bool srgb) {
    D3D11_TEXTURE2D_DESC old{};
    if (g_layer) g_layer->GetDesc(&old);
    const DXGI_FORMAT format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    if (g_layer && old.Width == target.Width && old.Height == target.Height && old.Format == format
        && old.SampleDesc.Count == target.SampleDesc.Count)
        return g_layer_view;
    if (g_layer_view) { g_layer_view->Release(); g_layer_view = nullptr; }
    if (g_layer) { g_layer->Release(); g_layer = nullptr; }
    if (g_layer_out) { g_layer_out->Release(); g_layer_out = nullptr; }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = target.Width;
    desc.Height = target.Height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc = target.SampleDesc;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &g_layer))) return nullptr;
    if (FAILED(device->CreateRenderTargetView(g_layer, nullptr, &g_layer_view))) return nullptr;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    device->CreateTexture2D(&desc, nullptr, &g_layer_out);
    const float empty[4] = {};
    context->ClearRenderTargetView(g_layer_view, empty);
    char text[80];
    snprintf(text, sizeof(text), "Interface layer: %ux%u", desc.Width, desc.Height);
    Log(text);
    return g_layer_view;
}

// one channel formats (and depth): masks, not pictures. DXGI_FORMAT 39 to 65 is R32, R24G8, R16, R8 and A8
bool IsMask(DXGI_FORMAT format) { return format >= DXGI_FORMAT_R32_TYPELESS && format <= DXGI_FORMAT_A8_UNORM; }

// whether the draw lays something over the picture. Draws that replace it, only prepare masks, or work on the
// picture itself (their texture is a rendered screen) belong to the frame and stay where they are
bool Overlays(ID3D11DeviceContext* context, ID3D11BlendState* state, UINT indices) {
    D3D11_BLEND_DESC blend{};
    if (state) state->GetDesc(&blend);
    const D3D11_RENDER_TARGET_BLEND_DESC& target = blend.RenderTarget[0];
    bool over = state && target.BlendEnable && target.RenderTargetWriteMask && target.BlendOp == D3D11_BLEND_OP_ADD
                && (target.DestBlend == D3D11_BLEND_INV_SRC_ALPHA || target.DestBlend == D3D11_BLEND_ONE);

    D3D11_TEXTURE2D_DESC source{};
    bool rendered = false;
    ID3D11ShaderResourceView* views[4] = {};
    context->PSGetShaderResources(0, 4, views);
    for (ID3D11ShaderResourceView* view : views) {
        if (!view) continue;
        ID3D11Resource* resource = nullptr;
        view->GetResource(&resource);
        ID3D11Texture2D* texture = nullptr;
        if (resource && SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture)))) {
            D3D11_TEXTURE2D_DESC desc;
            texture->GetDesc(&desc);
            // a screen sized mask is part of the interface (the game masks its bars and map with one)
            if ((desc.BindFlags & D3D11_BIND_RENDER_TARGET) && desc.Width >= g_screen_width / 2 && !IsMask(desc.Format)) {
                rendered = true;
                source = desc;
            } else if (!source.Width) {
                source = desc;
            }
            texture->Release();
        }
        if (resource) resource->Release();
        view->Release();
    }

    return over && !rendered;
}

#include "vr_replicant_aim.h"

volatile float g_widen = 1.0f;  // decided at every Present
ID3D11Buffer* g_wide_matrix;    // immediate context only
float g_wide_factor;
UINT g_wide_width, g_wide_height;

// whether the draw takes its picture from the big interface atlas
bool FromAtlas(ID3D11DeviceContext* context) {
    if (context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return false;
    ID3D11ShaderResourceView* view = nullptr;
    context->PSGetShaderResources(0, 1, &view);
    if (!view) return false;
    ID3D11Resource* resource = nullptr;
    view->GetResource(&resource);
    view->Release();
    ID3D11Texture2D* texture = nullptr;
    D3D11_TEXTURE2D_DESC desc{};
    if (resource && SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture)))) {
        texture->GetDesc(&desc);
        texture->Release();
    }
    if (resource) resource->Release();
    return desc.Width == 2048 && desc.Height == 2048
           && (desc.Format == DXGI_FORMAT_BC3_UNORM || desc.Format == DXGI_FORMAT_BC3_UNORM_SRGB);
}

// screen pixels to clip space like the game's own, the horizontal axis stretched around the middle
ID3D11Buffer* WideMatrix(ID3D11Device* device, UINT width, UINT height) {
    const float factor = g_widen;
    if (g_wide_matrix && factor == g_wide_factor && width == g_wide_width && height == g_wide_height)
        return g_wide_matrix;
    if (g_wide_matrix) { g_wide_matrix->Release(); g_wide_matrix = nullptr; }
    const float matrix[16] = {2.0f * factor / width, 0, 0, -factor, 0, -2.0f / height, 0, 1,
                              0, 0, -1, 0, 0, 0, 0, 1};
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(matrix);
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{matrix, 0, 0};
    if (FAILED(device->CreateBuffer(&desc, &data, &g_wide_matrix))) return nullptr;
    g_wide_factor = factor;
    g_wide_width = width;
    g_wide_height = height;
    return g_wide_matrix;
}

template <class Call> void DrawUi(ID3D11DeviceContext* context, bool indexed, UINT indices, UINT start, INT base,
                                  Call call) {
    if (!g_hud_redirect) return call();
    ID3D11Buffer* buffer = nullptr;
    UINT stride = 0, offset = 0;
    context->IAGetVertexBuffers(0, 1, &buffer, &stride, &offset);
    if (buffer) buffer->Release();
    if (stride != kUiStride) return call();

    ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* depth = nullptr;
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, &depth);
    D3D11_TEXTURE2D_DESC desc{};
    bool srgb = false;
    if (targets[0]) {
        ID3D11Resource* resource = nullptr;
        targets[0]->GetResource(&resource);
        ID3D11Texture2D* texture = nullptr;
        if (resource && SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture)))) {
            texture->GetDesc(&desc);
            texture->Release();
        }
        if (resource) resource->Release();
        D3D11_RENDER_TARGET_VIEW_DESC view;
        targets[0]->GetDesc(&view);
        srgb = view.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || view.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    }
    // only what goes to the screen: the game may also build pieces of its interface in small textures
    const UINT width = g_screen_width, height = g_screen_height;
    // masks are drawn into screen sized textures too: those draws stay where they are
    bool screen = desc.Width >= width / 2 && width && height && !IsMask(desc.Format)
                  && fabsf(static_cast<float>(desc.Width) / desc.Height - static_cast<float>(width) / height) < 0.02f;
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    ID3D11RenderTargetView* layer = nullptr;
    ID3D11BlendState *state = nullptr, *changed = nullptr;
    FLOAT factor[4];
    UINT mask = 0;
    if (screen) {
        context->OMGetBlendState(&state, factor, &mask);
        screen = Overlays(context, state, indices);
    }
    if (screen) {
        AcquireSRWLockExclusive(&g_hud_lock);
        layer = LayerFor(device, context, desc, srgb);
        if (layer) {
            layer->AddRef();
            changed = BlendForLayer(device, state);
        }
        ReleaseSRWLockExclusive(&g_hud_lock);
    }
    if (layer) {
        context->OMSetRenderTargets(1, &layer, depth);  // same depth and stencil, so masks keep working
        context->OMSetBlendState(changed, factor, mask);
        ID3D11Buffer* wide = nullptr;
        if (g_widen > 1.01f && indexed && indices >= 24 && indices <= kMostIndices && indices % 6 == 0 && !base
            && FromAtlas(context) && SplitAtAim(device, context, indices, start))
            wide = WideMatrix(device, desc.Width, desc.Height);
        if (wide) {
            // before the crosshair, the crosshair widened, after it: the same order as the game's
            ID3D11Buffer* own = nullptr;
            context->VSGetConstantBuffers(0, 1, &own);
            context->DrawIndexedInstancedIndirect(g_aim.draws, 0);
            context->VSSetConstantBuffers(0, 1, &wide);
            context->DrawIndexedInstancedIndirect(g_aim.draws, 20);
            context->VSSetConstantBuffers(0, 1, &own);
            context->DrawIndexedInstancedIndirect(g_aim.draws, 40);
            if (own) own->Release();
        } else {
            call();
        }
        context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, depth);
        context->OMSetBlendState(state, factor, mask);
        layer->Release();
    } else {
        call();
    }
    if (state) state->Release();
    device->Release();
    for (ID3D11RenderTargetView* target : targets)
        if (target) target->Release();
    if (depth) depth->Release();
}

// Direct3D has several implementations of each drawing function and switches between them in the context's
// function table, so every variant that shows up gets its own detour.
constexpr int kVariants = 12;
constexpr int kSlots[4] = {12, 13, 20, 21};  // DrawIndexed, Draw, DrawIndexedInstanced, DrawInstanced
using DrawIndexedFn = void(__stdcall*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawPlainFn = void(__stdcall*)(ID3D11DeviceContext*, UINT, UINT);
using DrawIndexedInstancedFn = void(__stdcall*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using DrawInstancedFn = void(__stdcall*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
DrawIndexedFn g_indexed[kVariants];
DrawPlainFn g_plain[kVariants];
DrawIndexedInstancedFn g_indexed_instanced[kVariants];
DrawInstancedFn g_instanced[kVariants];
void* g_hooked[4][kVariants];
int g_variants[4];

// the depth buffer of the game world: taken from the first big draw of each frame into the full-size HDR picture
ID3D11Texture2D* g_scene_depth;
SRWLOCK g_scene_depth_lock = SRWLOCK_INIT;
volatile bool g_look_for_depth;

void FindDepth(ID3D11DeviceContext* context, UINT count) {
    if (count < 300) return;
    ID3D11RenderTargetView* target = nullptr;
    ID3D11DepthStencilView* view = nullptr;
    context->OMGetRenderTargets(1, &target, &view);
    bool world = false;
    if (target) {
        D3D11_RENDER_TARGET_VIEW_DESC desc;
        target->GetDesc(&desc);
        world = desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
        target->Release();
    }
    if (!view) return;
    ID3D11Resource* resource = nullptr;
    if (world) view->GetResource(&resource);
    view->Release();
    if (!resource) return;
    ID3D11Texture2D* texture = nullptr;
    resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
    resource->Release();
    if (!texture) return;
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    if (desc.Width == g_screen_width && desc.Height == g_screen_height && desc.Format == DXGI_FORMAT_R32_TYPELESS
        && desc.SampleDesc.Count == 1 && desc.ArraySize == 1 && desc.MipLevels == 1) {
        AcquireSRWLockExclusive(&g_scene_depth_lock);
        if (g_scene_depth) g_scene_depth->Release();
        g_scene_depth = texture;  // keeps the reference
        ReleaseSRWLockExclusive(&g_scene_depth_lock);
        g_depth_found = true;
        g_look_for_depth = false;
        return;
    }
    texture->Release();
}

// variants may call each other: only the outermost call counts
thread_local int t_nested;

template <class Call> void Intercept(bool indexed, ID3D11DeviceContext* context, UINT count, UINT start, INT base,
                                     Call call) {
    if (t_nested) return call();
    ++t_nested;
    if (g_look_for_depth) FindDepth(context, count);
    DrawUi(context, indexed, count, start, base, [&] { Mirrored(context, call); });
    --t_nested;
}
template <int V> void __stdcall OnDrawIndexed(ID3D11DeviceContext* context, UINT count, UINT start, INT base) {
    Intercept(true, context, count, start, base, [&] { g_indexed[V](context, count, start, base); });
}
template <int V> void __stdcall OnDraw(ID3D11DeviceContext* context, UINT count, UINT start) {
    Intercept(false, context, count, start, 0, [&] { g_plain[V](context, count, start); });
}
template <int V> void __stdcall OnDrawIndexedInstanced(ID3D11DeviceContext* context, UINT count, UINT instances,
                                                       UINT start, INT base, UINT first) {
    Intercept(false, context, count, start, base,
              [&] { g_indexed_instanced[V](context, count, instances, start, base, first); });
}
template <int V> void __stdcall OnDrawInstanced(ID3D11DeviceContext* context, UINT count, UINT instances, UINT start,
                                                UINT first) {
    Intercept(false, context, count, start, 0, [&] { g_instanced[V](context, count, instances, start, first); });
}

#define VARIANTS(function) \
    {reinterpret_cast<void*>(&function<0>), reinterpret_cast<void*>(&function<1>), reinterpret_cast<void*>(&function<2>), \
     reinterpret_cast<void*>(&function<3>), reinterpret_cast<void*>(&function<4>), reinterpret_cast<void*>(&function<5>), \
     reinterpret_cast<void*>(&function<6>), reinterpret_cast<void*>(&function<7>), reinterpret_cast<void*>(&function<8>), \
     reinterpret_cast<void*>(&function<9>), reinterpret_cast<void*>(&function<10>), reinterpret_cast<void*>(&function<11>)}

bool Detour(void* target, void* replacement, void** original) {
    return MH_CreateHook(target, replacement, original) == MH_OK && MH_EnableHook(target) == MH_OK;
}

// kind is an index into kSlots; returns true when a new variant was taken
bool HookDrawVariant(int kind, void* target) {
    static void* replacement[4][kVariants] = {VARIANTS(OnDrawIndexed), VARIANTS(OnDraw), VARIANTS(OnDrawIndexedInstanced),
                                              VARIANTS(OnDrawInstanced)};
    void** original[4] = {reinterpret_cast<void**>(g_indexed), reinterpret_cast<void**>(g_plain),
                          reinterpret_cast<void**>(g_indexed_instanced), reinterpret_cast<void**>(g_instanced)};
    for (int i = 0; i < g_variants[kind]; ++i)
        if (g_hooked[kind][i] == target) return false;
    const int at = g_variants[kind];
    if (at >= kVariants || !Detour(target, replacement[kind][at], &original[kind][at])) return false;
    g_hooked[kind][at] = target;
    ++g_variants[kind];
    return true;
}
#undef VARIANTS

// detours the D3D11 functions themselves, which catches every context of the game, deferred ones included
void HookDraws(ID3D11Device* device, ID3D11DeviceContext* immediate) {
    if (g_draws_hooked) return;
    g_draws_hooked = true;
    ID3D11DeviceContext* deferred = nullptr;
    if (MH_Initialize() != MH_OK || FAILED(device->CreateDeferredContext(0, &deferred))) {
        Log("Interface layer: could not hook drawing");
        return;
    }
    int count = 0;
    for (ID3D11DeviceContext* context : {immediate, deferred}) {
        void** table = *reinterpret_cast<void***>(context);
        for (int kind = 0; kind < 4; ++kind) count += HookDrawVariant(kind, table[kSlots[kind]]);
    }
    deferred->Release();
    char text[64];
    snprintf(text, sizeof(text), "Draw functions hooked: %d", count);
    Log(text);
}

// watching the context's function table while the game renders, to collect the variants it switches to
void* g_seen[4][kVariants];
volatile LONG g_watch_done;

DWORD WINAPI WatchTable(LPVOID argument) {
    auto context = static_cast<ID3D11DeviceContext*>(argument);
    const ULONGLONG end = GetTickCount64() + 500;
    while (GetTickCount64() < end) {
        for (int round = 0; round < 2000; ++round) {
            void* volatile* table = *reinterpret_cast<void* volatile* volatile*>(context);
            MirrorWatch(table);
            for (int kind = 0; kind < 4; ++kind) {
                void* function = table[kSlots[kind]];
                for (int i = 0; i < kVariants; ++i) {
                    if (g_seen[kind][i] == function) break;
                    if (!g_seen[kind][i]) { g_seen[kind][i] = function; break; }
                }
            }
        }
        Sleep(0);
    }
    context->Release();
    InterlockedExchange(&g_watch_done, 1);
    return 0;
}

void StartWatching(ID3D11DeviceContext* immediate) {
    InterlockedExchange(&g_watch_done, 0);
    immediate->AddRef();
    HANDLE thread = CreateThread(nullptr, 0, WatchTable, immediate, 0, nullptr);
    if (thread) CloseHandle(thread);
    else { immediate->Release(); InterlockedExchange(&g_watch_done, 1); }
}

void HookSeen() {
    for (int kind = 0; kind < 4; ++kind) {
        for (int i = 0; i < kVariants && g_seen[kind][i]; ++i) HookDrawVariant(kind, g_seen[kind][i]);
    }
    if (g_mirror_context) HookMirrorsSeen();  // only once the second eye has been asked for
}

// at every frame of first-person play once the game has been running for a while
void HookStep(ID3D11Device* device, ID3D11DeviceContext* context, int steady) {
    static bool watching;
    static int looks;  // a look keeps a processor core busy for half a second
    if (!g_draws_hooked) {
        HookDraws(device, context);
        StartWatching(context);
        watching = true;
    } else if (watching && g_watch_done) {
        watching = false;
        HookSeen();
    } else if (!watching && BothEyes() && !g_mirror_context) {  // the functions the second eye needs on top
        HookMirrors(device, context);
        StartWatching(context);
        watching = true;
    } else if (!watching && looks < 3 && (steady == 180 || steady % 1800 == 0)) {  // another place may bring another one
        ++looks;
        StartWatching(context);
        watching = true;
    }
}

// Parts of the frame that are moved towards the center: left, top, right, bottom of the frame (0 to 1), then the
// direction and the angular width in the headset, degrees. They are cut out of the rest of the layer.
struct Part { float left, top, right, bottom, yaw, pitch, width; };
const Part kParts[3] = {
    {0.66f, 0.00f, 1.00f, 0.22f, 8.0f, 13.0f, 31.0f},    // health and magic bars and the prompt under them
    {0.82f, 0.72f, 1.00f, 1.00f, 17.0f, -16.0f, 14.0f},  // minimap
    {0.00f, 0.72f, 1.00f, 1.00f, 0.0f, -17.0f, 60.0f},   // subtitles
};
// The finished layer goes to the VR thread through shared textures: SteamVR gets it from the mod's own device.
// Handing it over from the game's device lost that device.
struct HudFrame { HANDLE handle; vr::HmdMatrix34_t pose; float fov, aspect, stretch; bool active; unsigned serial, generation; };
SRWLOCK g_out_lock = SRWLOCK_INIT;
HudFrame g_hud_frame;
ID3D11Texture2D* g_shared[kRing];  // on the game's device
int g_shared_at;
unsigned g_shared_generation;

void ReleaseShared() {
    for (auto& texture : g_shared)
        if (texture) { texture->Release(); texture = nullptr; }
}

void HideLayer() {
    AcquireSRWLockExclusive(&g_out_lock);
    g_hud_frame.active = false;
    ++g_hud_frame.serial;
    ReleaseSRWLockExclusive(&g_out_lock);
}

// render thread
bool CopyShared(ID3D11DeviceContext* context, ID3D11Texture2D* source, HANDLE& handle) {
    D3D11_TEXTURE2D_DESC desc, old{};
    source->GetDesc(&desc);
    if (g_shared[0]) g_shared[0]->GetDesc(&old);
    if (!g_shared[0] || old.Width != desc.Width || old.Height != desc.Height || old.Format != desc.Format) {
        ReleaseShared();
        desc.MipLevels = desc.ArraySize = 1;
        desc.SampleDesc.Count = 1;
        desc.SampleDesc.Quality = 0;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.CPUAccessFlags = 0;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        ID3D11Device* device = nullptr;
        source->GetDevice(&device);
        bool created = true;
        for (auto& texture : g_shared) created = created && SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture));
        device->Release();
        ++g_shared_generation;
        if (!created) return false;
    }
    ID3D11Texture2D* target = g_shared[g_shared_at];
    if (!target) return false;
    context->CopyResource(target, source);
    IDXGIResource* resource = nullptr;
    if (FAILED(target->QueryInterface(__uuidof(IDXGIResource), reinterpret_cast<void**>(&resource)))) return false;
    resource->GetSharedHandle(&handle);
    resource->Release();
    return true;
}

// Cutting the layer into pieces, on the mod's device. A screen dimming effect is part of the layer and covers all of
// it, so it is taken into account: the holes keep the dimming, and the moved pieces lose it.
const char* kCutShader = R"(
cbuffer Cut : register(b0) { float4 rect[3]; int4 piece; };  // piece.x: -3 a full screen picture, -2 the check,
                                                        // -1 the whole layer, 0..2 a part
Texture2D layer : register(t0);
// 1x1, the answers of the check: r = something lies across the left edge of the map's area,
// g = most of the screen is covered (a loading screen, a transition), b = and there is something to look at on it
Texture2D answers : register(t1);
float4 VS(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); }
bool inside(float2 at, float4 r) { return at.x >= r.x && at.y >= r.y && at.x < r.z && at.y < r.w; }
float4 PS(float4 position : SV_Position) : SV_Target {
    uint width, height;
    layer.GetDimensions(width, height);
    float4 dim = layer.Load(int3(2, height / 2, 0));  // nothing but the effect is ever drawn there
    if (piece.x == -2) {  // a text on both sides of the edge, such as "Now Loading", must not be cut in two
        float2 side = 0;
        for (int y = int(rect[1].y); y < int(rect[1].w); y += 2)
            for (int x = 0; x < 48; x += 3) {
                if (layer.Load(int3(int(rect[1].x) - 1 - x, y, 0)).a > dim.a + 0.2) side.x = 1;
                if (layer.Load(int3(int(rect[1].x) + x, y, 0)).a > dim.a + 0.2) side.y = 1;
            }
        float covered = 0;
        for (int column = 0; column < 32; ++column)
            for (int row = 0; row < 18; ++row)
                covered += layer.Load(int3((column + 0.5) * width / 32, (row + 0.5) * height / 18, 0)).a > 0.5 ? 1 : 0;
        float3 darkest = 1, brightest = 0;
        for (int i = 0; i < 64; ++i)
            for (int j = 0; j < 36; ++j) {
                float3 sample = layer.Load(int3((i + 0.5) * width / 64, (j + 0.5) * height / 36, 0)).rgb;
                darkest = min(darkest, sample);
                brightest = max(brightest, sample);
            }
        float3 range = brightest - darkest;  // a plain black or white transition has none
        return float4(side.x * side.y, covered > 32 * 18 / 2 ? 1 : 0, max(range.r, max(range.g, range.b)) > 0.2 ? 1 : 0, 0);
    }
    if (piece.x == -3) return float4(layer.Load(int3(int2(position.xy), 0)).rgb, 1);  // over black, no coverage
    float3 answer = answers.Load(int3(0, 0, 0)).rgb;
    if (answer.g > 0.5) {  // a full screen is shown as it is, nothing is moved out of it
        if (piece.x < 0) return layer.Load(int3(int2(position.xy), 0));
        if (piece.x == 0 && answer.b > 0.5) return float4(0, 0, 0, 1);  // black around a picture
        return 0;
    }
    bool whole = answer.r > 0.5;  // then the map's area is left to the bottom strip
    if (whole && piece.x == 1) return 0;
    int2 at = int2(position.xy);
    if (piece.x >= 0) at += int2(rect[piece.x].xy);
    float4 color = layer.Load(int3(at, 0));
    for (int i = 0; i < 3; ++i)
        if (inside(at, rect[i]) && !(whole && i == 1) && (piece.x < 0 || i < piece.x)) return piece.x < 0 ? dim : float4(0, 0, 0, 0);
    if (piece.x < 0 || dim.a > 0.98) return color;
    float alpha = saturate((color.a - dim.a) / (1 - dim.a));
    return float4(max(color.rgb - dim.rgb * (1 - alpha), 0), alpha);
}
)";

struct CutData { float rect[3][4]; int piece[4]; };
struct Cutter {
    ID3D11VertexShader* vertex;
    ID3D11PixelShader* pixel;
    ID3D11Buffer* constants;
    ID3D11Texture2D* full;  // copy of the layer
    ID3D11ShaderResourceView* view;
    ID3D11Texture2D* piece[4];  // [0] the whole layer with holes, then the parts
    ID3D11RenderTargetView* target[4];
    ID3D11Texture2D* check;  // 1x1, the answer of the check
    ID3D11RenderTargetView* check_target;
    ID3D11ShaderResourceView* check_view;
    ID3D11Texture2D* check_read;  // to read the answer
    bool picture;                 // a full screen picture, such as a loading screen
    // such a picture again, in the format of the game's frame: the menu screen shows copies of that frame, and
    // SteamVR shows the colors of the two formats differently
    ID3D11Texture2D* flat;
    ID3D11RenderTargetView* flat_target;
};
Cutter g_cut;

void ReleasePieces() {
    for (int i = 0; i < 4; ++i) {
        if (g_cut.target[i]) { g_cut.target[i]->Release(); g_cut.target[i] = nullptr; }
        if (g_cut.piece[i]) { g_cut.piece[i]->Release(); g_cut.piece[i] = nullptr; }
    }
    if (g_cut.flat_target) { g_cut.flat_target->Release(); g_cut.flat_target = nullptr; }
    if (g_cut.flat) { g_cut.flat->Release(); g_cut.flat = nullptr; }
    if (g_cut.view) { g_cut.view->Release(); g_cut.view = nullptr; }
    if (g_cut.full) { g_cut.full->Release(); g_cut.full = nullptr; }
}

void ReleaseCutter() {
    ReleasePieces();
    if (g_cut.check_view) g_cut.check_view->Release();
    if (g_cut.check_target) g_cut.check_target->Release();
    if (g_cut.check) g_cut.check->Release();
    if (g_cut.check_read) g_cut.check_read->Release();
    if (g_cut.vertex) g_cut.vertex->Release();
    if (g_cut.pixel) g_cut.pixel->Release();
    if (g_cut.constants) g_cut.constants->Release();
    g_cut = {};
}

bool CreateCutter(ID3D11Device* device) {
    HMODULE library = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = library ? reinterpret_cast<pD3DCompile>(GetProcAddress(library, "D3DCompile")) : nullptr;
    if (!compile) return false;
    ID3DBlob *vertex = nullptr, *pixel = nullptr;
    const size_t size = strlen(kCutShader);
    bool ok = SUCCEEDED(compile(kCutShader, size, nullptr, nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vertex, nullptr))
              && SUCCEEDED(compile(kCutShader, size, nullptr, nullptr, nullptr, "PS", "ps_5_0", 0, 0, &pixel, nullptr))
              && SUCCEEDED(device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &g_cut.vertex))
              && SUCCEEDED(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &g_cut.pixel));
    if (vertex) vertex->Release();
    if (pixel) pixel->Release();
    D3D11_TEXTURE2D_DESC one{};
    one.Width = one.Height = one.MipLevels = one.ArraySize = 1;
    one.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    one.SampleDesc.Count = 1;
    one.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    ok = ok && SUCCEEDED(device->CreateTexture2D(&one, nullptr, &g_cut.check))
         && SUCCEEDED(device->CreateRenderTargetView(g_cut.check, nullptr, &g_cut.check_target))
         && SUCCEEDED(device->CreateShaderResourceView(g_cut.check, nullptr, &g_cut.check_view));
    D3D11_TEXTURE2D_DESC read = one;
    read.Usage = D3D11_USAGE_STAGING;
    read.BindFlags = 0;
    read.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ok = ok && SUCCEEDED(device->CreateTexture2D(&read, nullptr, &g_cut.check_read));
    D3D11_BUFFER_DESC desc{sizeof(CutData), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    return ok && SUCCEEDED(device->CreateBuffer(&desc, nullptr, &g_cut.constants));
}

// fills g_cut.piece from the shared layer
bool Cut(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* source) {
    static int ready;  // 0 not tried, 1 works, -1 failed
    if (!ready) {
        ready = CreateCutter(device) ? 1 : -1;
        if (ready < 0) Log("Interface layer: cannot cut it into parts, shown whole");
    }
    D3D11_TEXTURE2D_DESC desc, old{};
    source->GetDesc(&desc);
    desc.MiscFlags = 0;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (g_cut.full) g_cut.full->GetDesc(&old);
    CutData data{};
    for (int i = 0; i < 3; ++i) {
        const Part& part = kParts[i];
        data.rect[i][0] = static_cast<float>(static_cast<int>(part.left * desc.Width));
        data.rect[i][1] = static_cast<float>(static_cast<int>(part.top * desc.Height));
        data.rect[i][2] = static_cast<float>(static_cast<int>(part.right * desc.Width));
        data.rect[i][3] = static_cast<float>(static_cast<int>(part.bottom * desc.Height));
    }
    if (!g_cut.full || old.Width != desc.Width || old.Height != desc.Height || old.Format != desc.Format) {
        ReleasePieces();
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &g_cut.full))
            || FAILED(device->CreateShaderResourceView(g_cut.full, nullptr, &g_cut.view))) {
            ReleasePieces();
            return false;
        }
        for (int i = 0; i < (ready > 0 ? 4 : 1); ++i) {
            D3D11_TEXTURE2D_DESC own = desc;
            if (i) {
                own.Width = static_cast<UINT>(data.rect[i - 1][2] - data.rect[i - 1][0]);
                own.Height = static_cast<UINT>(data.rect[i - 1][3] - data.rect[i - 1][1]);
            }
            if (FAILED(device->CreateTexture2D(&own, nullptr, &g_cut.piece[i]))
                || FAILED(device->CreateRenderTargetView(g_cut.piece[i], nullptr, &g_cut.target[i]))) {
                ReleasePieces();
                return false;
            }
        }
        D3D11_TEXTURE2D_DESC flat = desc;
        flat.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
        if (SUCCEEDED(device->CreateTexture2D(&flat, nullptr, &g_cut.flat)))
            device->CreateRenderTargetView(g_cut.flat, nullptr, &g_cut.flat_target);
    }
    if (ready < 0) {
        context->CopyResource(g_cut.piece[0], source);
        return true;
    }
    context->CopyResource(g_cut.full, source);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(g_cut.vertex, nullptr, 0);
    context->PSSetShader(g_cut.pixel, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &g_cut.constants);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (SUCCEEDED(context->Map(g_cut.check_read, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped))) {
        const uint8_t* answer = static_cast<const uint8_t*>(mapped.pData);
        g_cut.picture = answer[1] > 127 && answer[2] > 127;
        context->Unmap(g_cut.check_read, 0);
    }
    ID3D11ShaderResourceView* none = nullptr;
    context->PSSetShaderResources(1, 1, &none);  // the check's texture is about to be written
    data.piece[0] = -2;
    context->UpdateSubresource(g_cut.constants, 0, nullptr, &data, 0, 0);
    D3D11_VIEWPORT pixel{0, 0, 1, 1, 0, 1};
    context->RSSetViewports(1, &pixel);
    context->OMSetRenderTargets(1, &g_cut.check_target, nullptr);
    context->PSSetShaderResources(0, 1, &g_cut.view);
    context->Draw(3, 0);
    context->CopyResource(g_cut.check_read, g_cut.check);
    for (int i = 0; i < 4; ++i) {
        data.piece[0] = i - 1;
        context->UpdateSubresource(g_cut.constants, 0, nullptr, &data, 0, 0);
        D3D11_TEXTURE2D_DESC own;
        g_cut.piece[i]->GetDesc(&own);
        D3D11_VIEWPORT viewport{0, 0, static_cast<float>(own.Width), static_cast<float>(own.Height), 0, 1};
        context->RSSetViewports(1, &viewport);
        context->OMSetRenderTargets(1, &g_cut.target[i], nullptr);
        context->PSSetShaderResources(0, 1, &g_cut.view);
        context->PSSetShaderResources(1, 1, &g_cut.check_view);
        context->Draw(3, 0);
    }
    if (g_cut.picture && g_cut.flat_target) {
        data.piece[0] = -3;
        context->UpdateSubresource(g_cut.constants, 0, nullptr, &data, 0, 0);
        D3D11_VIEWPORT viewport{0, 0, static_cast<float>(desc.Width), static_cast<float>(desc.Height), 0, 1};
        context->RSSetViewports(1, &viewport);
        context->OMSetRenderTargets(1, &g_cut.flat_target, nullptr);
        context->PSSetShaderResources(0, 1, &g_cut.view);
        context->Draw(3, 0);
    }
    ID3D11RenderTargetView* no_target = nullptr;
    context->OMSetRenderTargets(1, &no_target, nullptr);
    return true;
}

// VR thread
bool ShowLayer(int i, ID3D11Texture2D* texture, const vr::HmdMatrix34_t& at, bool follow_head, float width,
               uint32_t order) {
    if (!g_hud[i]) {
        static const char* keys[4] = {"vr_replicant.world_ui", "vr_replicant.status", "vr_replicant.map",
                                      "vr_replicant.subtitles"};
        if (g_overlay->CreateOverlay(keys[i], "VR Replicant interface", &g_hud[i]) != vr::VROverlayError_None) {
            g_hud[i] = 0;
            return false;
        }
        g_overlay->SetOverlayFlag(g_hud[i], vr::VROverlayFlags_IsPremultiplied, true);
    }
    if (follow_head) g_overlay->SetOverlayTransformTrackedDeviceRelative(g_hud[i], vr::k_unTrackedDeviceIndex_Hmd, &at);
    else g_overlay->SetOverlayTransformAbsolute(g_hud[i], vr::TrackingUniverseStanding, &at);
    g_overlay->SetOverlayWidthInMeters(g_hud[i], width);
    g_overlay->SetOverlaySortOrder(g_hud[i], order);
    float level = g_brightness;
    g_overlay->SetOverlayColor(g_hud[i], level, level, level);
    vr::Texture_t shown{texture, vr::TextureType_DirectX, g_linear ? vr::ColorSpace_Linear : vr::ColorSpace_Gamma};
    vr::EVROverlayError error = g_overlay->SetOverlayTexture(g_hud[i], &shown);
    static bool reported;
    if (error != vr::VROverlayError_None && !reported) {
        char text[64];
        snprintf(text, sizeof(text), "Interface overlay error %d", error);
        Log(text);
        reported = true;
    }
    g_overlay->ShowOverlay(g_hud[i]);
    return true;
}

void ShowHud(ID3D11Device* device, ID3D11DeviceContext* context, bool closing) {
    static ID3D11Texture2D* opened[kRing];
    static HANDLE handles[kRing];
    static int next;
    static unsigned serial, generation;
    static bool standing;  // the screen for a full screen picture is in place
    static vr::HmdMatrix34_t stand;
    AcquireSRWLockShared(&g_out_lock);
    HudFrame frame = g_hud_frame;
    ReleaseSRWLockShared(&g_out_lock);
    if (closing || frame.generation != generation) {
        for (int k = 0; k < kRing; ++k) {
            if (opened[k]) opened[k]->Release();
            opened[k] = nullptr;
            handles[k] = nullptr;
        }
        generation = frame.generation;
    }
    if (closing) {
        ReleaseCutter();
        return;
    }
    if (frame.serial == serial) return;
    serial = frame.serial;
    if (!frame.active) {
        standing = false;
        for (vr::VROverlayHandle_t handle : g_hud)
            if (handle) g_overlay->HideOverlay(handle);
        return;
    }
    if (!frame.handle) return;
    ID3D11Texture2D* source = nullptr;
    for (int k = 0; k < kRing; ++k)
        if (handles[k] == frame.handle) source = opened[k];
    if (!source) {
        if (FAILED(device->OpenSharedResource(frame.handle, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&source))))
            return;
        const int at = next++ % kRing;
        if (opened[at]) opened[at]->Release();
        opened[at] = source;
        handles[at] = frame.handle;
    }
    if (!Cut(device, context, source)) return;
    context->Flush();

    constexpr float kFar = 50.0f, kNear = 1.5f, kRad = 3.14159265f / 180.0f;
    if (g_cut.picture && g_cut.piece[1]) {
        // a loading screen and the like: on the same still screen as the menus, black around it
        if (!standing) {
            const vr::HmdMatrix34_t& head = frame.pose;
            float yaw = atan2f(head.m[0][2], head.m[2][2]), c = cosf(yaw), s = sinf(yaw);
            stand = {{{c, 0, s, head.m[0][3] - kDistance * s}, {0, 1, 0, head.m[1][3]},
                      {-s, 0, c, head.m[2][3] - kDistance * c}}};
            standing = true;
        }
        vr::HmdMatrix34_t behind = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, -kFar}}};
        ShowLayer(1, g_cut.piece[1], behind, true, 8.0f * kFar, 0);
        ShowLayer(0, g_cut.flat_target ? g_cut.flat : g_cut.piece[0], stand, false, 2.0f * kDistance * tanf(kMenuDegrees * kRad / 2.0f), 1);
        if (g_hud[0]) g_overlay->SetOverlayTexelAspect(g_hud[0], 1.0f);
        for (int i = 2; i < 4; ++i)
            if (g_hud[i]) g_overlay->HideOverlay(g_hud[i]);
        return;
    }
    standing = false;

    // enemy bars, the aim mark and the like: exactly over the picture they were drawn for. Far away, so that both
    // eyes see it where the picture is
    vr::HmdMatrix34_t world = frame.pose;
    for (int row = 0; row < 3; ++row) world.m[row][3] -= kFar * frame.pose.m[row][2];
    ShowLayer(0, g_cut.piece[0], world, false, 2.0f * kFar * tanf(frame.fov / 2.0f) * frame.aspect, 1);
    if (g_hud[0]) g_overlay->SetOverlayTexelAspect(g_hud[0], frame.stretch);

    for (int i = 0; i < 3; ++i) {
        if (!g_cut.piece[i + 1]) continue;
        const Part& part = kParts[i];
        float cy = cosf(part.yaw * kRad), sy = sinf(part.yaw * kRad);
        float cp = cosf(part.pitch * kRad), sp = sinf(part.pitch * kRad);
        // in front of the eyes, turned to face them
        vr::HmdMatrix34_t at = {{{cy, -sy * sp, -sy * cp, kNear * sy * cp},
                                 {0, cp, -sp, kNear * sp},
                                 {sy, cy * sp, cy * cp, -kNear * cy * cp}}};
        ShowLayer(i + 1, g_cut.piece[i + 1], at, true, g_hud_size * 2.0f * kNear * tanf(part.width * kRad / 2.0f), 2);
    }
}

void HideHud() {
    g_hud_redirect = false;
    HideLayer();
}

// called at Present, after the game has executed all its draws: show what was collected and empty the layer.
// pose and fov are those the frame was rendered with
void PresentHud(ID3D11DeviceContext* context, bool show, const vr::HmdMatrix34_t& pose, float fov,
                float aspect) {
    D3D11_TEXTURE2D_DESC screen{};
    if (g_layer) g_layer->GetDesc(&screen);
    g_widen = show && aspect > 0 && screen.Height ? static_cast<float>(screen.Width) / screen.Height / aspect : 1.0f;
    ID3D11Texture2D* out = nullptr;  // shown after the lock is released, so recording threads never wait for SteamVR
    AcquireSRWLockExclusive(&g_hud_lock);
    if (g_layer && g_layer_view && g_layer_out) {
        if (show) {
            D3D11_TEXTURE2D_DESC desc;
            g_layer->GetDesc(&desc);
            if (desc.SampleDesc.Count > 1) context->ResolveSubresource(g_layer_out, 0, g_layer, 0, desc.Format);
            else context->CopyResource(g_layer_out, g_layer);
            out = g_layer_out;
            out->AddRef();
        }
        const float empty[4] = {};
        context->ClearRenderTargetView(g_layer_view, empty);
    }
    ReleaseSRWLockExclusive(&g_hud_lock);

    if (!out) {
        HideLayer();
        return;
    }
    HudFrame frame{};
    D3D11_TEXTURE2D_DESC desc;
    out->GetDesc(&desc);
    frame.pose = pose;
    frame.fov = fov;
    const float picture = static_cast<float>(desc.Width) / desc.Height;
    frame.aspect = aspect > 0 ? aspect : picture;
    frame.stretch = frame.aspect / picture;
    frame.active = true;
    g_shared_at = (g_shared_at + 1) % kRing;
    CopyShared(context, out, frame.handle);
    context->Flush();
    AcquireSRWLockExclusive(&g_out_lock);
    frame.serial = g_hud_frame.serial + 1;
    frame.generation = g_shared_generation;
    g_hud_frame = frame;
    ReleaseSRWLockExclusive(&g_out_lock);
    out->Release();
}

void ShutdownHud() {  // after Present is restored
    g_hud_redirect = false;
    if (g_draws_hooked) {
        MH_DisableHook(MH_ALL_HOOKS);
        Sleep(200);  // let recording threads leave our code
        MH_Uninitialize();
        g_draws_hooked = false;
    }
    if (g_overlay)
        for (vr::VROverlayHandle_t& handle : g_hud)
            if (handle) { g_overlay->DestroyOverlay(handle); handle = 0; }
    ReleaseShared();
    g_depth_found = false;
    if (g_scene_depth) { g_scene_depth->Release(); g_scene_depth = nullptr; }
    if (g_layer_view) { g_layer_view->Release(); g_layer_view = nullptr; }
    if (g_layer) { g_layer->Release(); g_layer = nullptr; }
    if (g_layer_out) { g_layer_out->Release(); g_layer_out = nullptr; }
    for (int i = 0; i < g_blend_count; ++i) {
        g_blends[i].layer->Release();
        if (g_blends[i].game) g_blends[i].game->Release();
    }
    g_blend_count = 0;
}
