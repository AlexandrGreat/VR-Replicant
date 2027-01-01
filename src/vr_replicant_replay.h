// Stereo with both eyes in every frame. The game draws with the camera of the left eye; each draw, dispatch, clear and
// copy that belongs to the picture is issued a second time into copies of its targets ("twins"), with the camera
// constant buffers moved to the right eye. Included inside namespace vrscreen before the interface layer.
#pragma once
#include "vr_replicant_shift.h"

extern volatile UINT g_screen_width, g_screen_height;  // defined with the interface layer
bool Detour(void* target, void* replacement, void** original);

volatile float g_eye_shift = 0.064f;  // distance between the eyes, set by the camera code
bool g_replay;                         // the commands recorded now are to be repeated (render thread only)

ID3D11DeviceContext* g_mirror_context;  // the game draws on this one only
ID3D11Device* g_mirror_device;
UINT g_epoch = 1;  // twins made in an earlier epoch are out of date
thread_local bool t_mirroring;  // our own commands pass through the hooks untouched

// twins are attached to the game's own objects, so they live exactly as long as those do
const GUID kTwin = {0x7d1a4b10, 0x52c1, 0x4c6e, {0x9b, 0x31, 0x6a, 0x0e, 0x11, 0x47, 0x90, 0x01}};
const GUID kTwinView = {0x7d1a4b10, 0x52c1, 0x4c6e, {0x9b, 0x31, 0x6a, 0x0e, 0x11, 0x47, 0x90, 0x02}};
const GUID kTwinEpoch = {0x7d1a4b10, 0x52c1, 0x4c6e, {0x9b, 0x31, 0x6a, 0x0e, 0x11, 0x47, 0x90, 0x03}};
const GUID kTwinValid = {0x7d1a4b10, 0x52c1, 0x4c6e, {0x9b, 0x31, 0x6a, 0x0e, 0x11, 0x47, 0x90, 0x04}};
constexpr UINT kEffectBytes = 256, kShortCameraBytes = 480;  // the smaller camera buffers of effects

// not owning: the original object keeps the attached one alive
template <class T> T* Attached(ID3D11DeviceChild* from, const GUID& id) {
    T* found = nullptr;
    UINT size = sizeof(found);
    if (!from || FAILED(from->GetPrivateData(id, &size, &found)) || !found) return nullptr;
    found->Release();
    return found;
}

ID3D11Resource* FreshTwin(ID3D11Resource* resource) {  // a twin holding this epoch's picture, or nothing
    ID3D11Resource* twin = Attached<ID3D11Resource>(resource, kTwin);
    if (!twin) return nullptr;
    UINT epoch = 0, size = sizeof(epoch);
    return SUCCEEDED(resource->GetPrivateData(kTwinEpoch, &size, &epoch)) && epoch == g_epoch ? twin : nullptr;
}

// what a twin may be made of: textures the graphics card writes, except the square shadow maps
bool Eligible(ID3D11Resource* resource, D3D11_TEXTURE2D_DESC& desc) {
    D3D11_RESOURCE_DIMENSION kind;
    resource->GetType(&kind);
    if (kind != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return false;
    static_cast<ID3D11Texture2D*>(resource)->GetDesc(&desc);
    return desc.Usage == D3D11_USAGE_DEFAULT && desc.ArraySize == 1 && !(desc.Width == desc.Height && desc.Width >= 1024)
           && (desc.BindFlags & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS));
}

// the twin of a target, made and filled if needed. To be called before the original is written
ID3D11Resource* EnsureTwin(ID3D11Resource* resource) {
    if (ID3D11Resource* ready = FreshTwin(resource)) return ready;
    D3D11_TEXTURE2D_DESC desc;
    if (!Eligible(resource, desc)) return nullptr;
    ID3D11Resource* twin = Attached<ID3D11Resource>(resource, kTwin);
    if (!twin) {
        desc.MiscFlags &= D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ID3D11Texture2D* made = nullptr;
        if (FAILED(g_mirror_device->CreateTexture2D(&desc, nullptr, &made))) return nullptr;
        resource->SetPrivateDataInterface(kTwin, made);
        made->Release();
        twin = made;
    }
    g_mirror_context->CopyResource(twin, resource);
    resource->SetPrivateData(kTwinEpoch, sizeof(g_epoch), &g_epoch);
    return twin;
}

HRESULT MakeView(ID3D11Resource* r, const D3D11_RENDER_TARGET_VIEW_DESC* d, ID3D11RenderTargetView** out) {
    return g_mirror_device->CreateRenderTargetView(r, d, out);
}
HRESULT MakeView(ID3D11Resource* r, const D3D11_DEPTH_STENCIL_VIEW_DESC* d, ID3D11DepthStencilView** out) {
    return g_mirror_device->CreateDepthStencilView(r, d, out);
}
HRESULT MakeView(ID3D11Resource* r, const D3D11_SHADER_RESOURCE_VIEW_DESC* d, ID3D11ShaderResourceView** out) {
    return g_mirror_device->CreateShaderResourceView(r, d, out);
}
HRESULT MakeView(ID3D11Resource* r, const D3D11_UNORDERED_ACCESS_VIEW_DESC* d, ID3D11UnorderedAccessView** out) {
    return g_mirror_device->CreateUnorderedAccessView(r, d, out);
}

// the same view of the twin. create: a target (the twin is made if needed); otherwise only an existing fresh twin
template <class View, class Desc> View* TwinView(View* view, bool create) {
    if (!view) return nullptr;
    ID3D11Resource* resource = nullptr;
    view->GetResource(&resource);
    if (!resource) return nullptr;
    ID3D11Resource* twin = create ? EnsureTwin(resource) : FreshTwin(resource);
    resource->Release();  // the view still holds it
    if (!twin) return nullptr;
    if (View* ready = Attached<View>(view, kTwinView)) return ready;
    Desc desc;
    view->GetDesc(&desc);
    View* made = nullptr;
    if (FAILED(MakeView(twin, &desc, &made))) return nullptr;
    view->SetPrivateDataInterface(kTwinView, made);
    made->Release();
    return made;
}

// the buffer for the right eye, if the game's buffer has been given a camera since the replay was turned on
ID3D11Buffer* CameraTwin(ID3D11Buffer* buffer) {
    if (!buffer) return nullptr;
    ID3D11Buffer* twin = Attached<ID3D11Buffer>(buffer, kTwin);
    UINT epoch = 0, size = sizeof(epoch);
    return twin && SUCCEEDED(buffer->GetPrivateData(kTwinValid, &size, &epoch)) && epoch == g_epoch ? twin : nullptr;
}

// the size of a constant buffer that may carry a camera, 0 for anything else
UINT CameraSize(ID3D11Resource* resource) {
    D3D11_RESOURCE_DIMENSION kind;
    resource->GetType(&kind);
    if (kind != D3D11_RESOURCE_DIMENSION_BUFFER) return 0;
    D3D11_BUFFER_DESC desc;
    static_cast<ID3D11Buffer*>(resource)->GetDesc(&desc);
    if (!(desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) return 0;
    const UINT bytes = desc.ByteWidth;
    return bytes == kCameraBytes || bytes == kEffectBytes || bytes == kShortCameraBytes ? bytes : 0;
}

// contents: a copy of what the game has just written, changed here into the right eye's version
void WriteCameraTwin(ID3D11Resource* original, float* contents, UINT bytes) {
    UINT valid = 1;
    if (bytes == kCameraBytes) ShiftCamera(contents, g_eye_shift);
    else if (bytes == kShortCameraBytes) valid = ShiftShortCamera(contents, g_eye_shift);
    else valid = ShiftViewProjection(contents, g_eye_shift);
    ID3D11Buffer* twin = Attached<ID3D11Buffer>(static_cast<ID3D11Buffer*>(original), kTwin);
    const UINT never = 0;
    if (!valid) {  // the buffer now holds something else: both eyes use the game's own
        if (twin) original->SetPrivateData(kTwinValid, sizeof(never), &never);
        return;
    }
    t_mirroring = true;
    if (!twin) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = bytes;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ID3D11Buffer* made = nullptr;
        if (SUCCEEDED(g_mirror_device->CreateBuffer(&desc, nullptr, &made))) {
            original->SetPrivateDataInterface(kTwin, made);
            made->Release();
            twin = made;
        }
    }
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (twin && SUCCEEDED(g_mirror_context->Map(twin, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        memcpy(mapped.pData, contents, bytes);
        g_mirror_context->Unmap(twin, 0);
        original->SetPrivateData(kTwinValid, sizeof(g_epoch), &g_epoch);
    }
    t_mirroring = false;
}

// reads what the game wrote; most small buffers hold no camera, so their start decides whether to read the rest
void TakeContents(float* to, const void* from, UINT bytes) {
    const UINT start = 64;
    memcpy(to, from, start);
    if (bytes == kEffectBytes && !IsViewProjection(to)) memset(to + start / 4, 0, bytes - start);
    else memcpy(to + start / 4, static_cast<const char*>(from) + start, bytes - start);
}

bool Mirrors(ID3D11DeviceContext* context) { return g_replay && !t_mirroring && context == g_mirror_context; }

template <class T, int N> void ReleaseAll(T* (&items)[N]) {
    for (T*& item : items)
        if (item) { item->Release(); item = nullptr; }
}

// shader inputs that differ for the right eye: found[i] is the twin to bind in slot i, or nothing
template <int N> bool TwinInputs(ID3D11ShaderResourceView* (&own)[N], ID3D11ShaderResourceView* (&found)[N]) {
    bool any = false;
    for (int i = 0; i < N; ++i) {
        found[i] = TwinView<ID3D11ShaderResourceView, D3D11_SHADER_RESOURCE_VIEW_DESC>(own[i], false);
        any |= found[i] != nullptr;
    }
    return any;
}

// issue() draws with the current state of the context; it is called once for each eye that needs it
template <class Call> void Mirrored(ID3D11DeviceContext* context, Call issue) {
    if (!Mirrors(context)) return issue();
    t_mirroring = true;
    ID3D11RenderTargetView* targets[8] = {};
    ID3D11DepthStencilView* depth = nullptr;
    ID3D11UnorderedAccessView* unordered[8] = {};
    context->OMGetRenderTargetsAndUnorderedAccessViews(8, targets, &depth, 0, 8, unordered);
    ID3D11ShaderResourceView *vs[8] = {}, *ps[24] = {}, *vs_twin[8], *ps_twin[24];
    ID3D11Buffer *vs_camera = nullptr, *ps_camera = nullptr, *vs_moved = nullptr, *ps_moved = nullptr;
    ID3D11RenderTargetView* targets_twin[8] = {};
    ID3D11DepthStencilView* depth_twin = nullptr;

    // every output has to be something a twin can be made of, and plain buffer outputs must not be written twice
    bool twice = false, refused = false, written_twin = false;
    auto look = [&](ID3D11View* view) {
        if (!view) return;
        twice = true;
        ID3D11Resource* resource = nullptr;
        view->GetResource(&resource);
        D3D11_TEXTURE2D_DESC desc;
        if (!Eligible(resource, desc)) refused = true;
        else if (FreshTwin(resource)) written_twin = true;
        resource->Release();
    };
    for (ID3D11RenderTargetView* view : targets) look(view);
    look(depth);
    for (ID3D11UnorderedAccessView* view : unordered)
        if (view) refused = true;
    twice &= !refused;

    if (twice) {
        context->VSGetShaderResources(0, 8, vs);
        context->PSGetShaderResources(0, 24, ps);
        context->VSGetConstantBuffers(0, 1, &vs_camera);
        context->PSGetConstantBuffers(0, 1, &ps_camera);
        vs_moved = CameraTwin(vs_camera);
        ps_moved = CameraTwin(ps_camera);
        const bool vs_reads = TwinInputs(vs, vs_twin), ps_reads = TwinInputs(ps, ps_twin);
        twice = vs_moved || ps_moved || vs_reads || ps_reads || written_twin;
    }
    if (twice) {  // the twins are filled before the original is drawn
        for (int i = 0; i < 8; ++i) {
            targets_twin[i] = TwinView<ID3D11RenderTargetView, D3D11_RENDER_TARGET_VIEW_DESC>(targets[i], true);
            if (targets[i] && !targets_twin[i]) twice = false;
        }
        depth_twin = TwinView<ID3D11DepthStencilView, D3D11_DEPTH_STENCIL_VIEW_DESC>(depth, true);
        if (depth && !depth_twin) twice = false;
    }

    issue();

    if (twice) {
        context->OMSetRenderTargets(8, targets_twin, depth_twin);
        for (int i = 0; i < 8; ++i)
            if (vs_twin[i]) context->VSSetShaderResources(i, 1, &vs_twin[i]);
        for (int i = 0; i < 24; ++i)
            if (ps_twin[i]) context->PSSetShaderResources(i, 1, &ps_twin[i]);
        if (vs_moved) context->VSSetConstantBuffers(0, 1, &vs_moved);
        if (ps_moved) context->PSSetConstantBuffers(0, 1, &ps_moved);
        issue();
        context->OMSetRenderTargets(8, targets, depth);
        for (int i = 0; i < 8; ++i)
            if (vs_twin[i]) context->VSSetShaderResources(i, 1, &vs[i]);
        for (int i = 0; i < 24; ++i)
            if (ps_twin[i]) context->PSSetShaderResources(i, 1, &ps[i]);
        if (vs_moved) context->VSSetConstantBuffers(0, 1, &vs_camera);
        if (ps_moved) context->PSSetConstantBuffers(0, 1, &ps_camera);
    }
    ReleaseAll(targets);
    ReleaseAll(unordered);
    ReleaseAll(vs);
    ReleaseAll(ps);
    if (depth) depth->Release();
    if (vs_camera) vs_camera->Release();
    if (ps_camera) ps_camera->Release();
    t_mirroring = false;
}

template <class Call> void MirroredDispatch(ID3D11DeviceContext* context, Call issue) {
    if (!Mirrors(context)) return issue();
    t_mirroring = true;
    ID3D11UnorderedAccessView *out[8] = {}, *out_twin[8] = {};
    ID3D11ShaderResourceView *in[16] = {}, *in_twin[16] = {};
    ID3D11Buffer *camera = nullptr, *moved = nullptr;
    context->CSGetUnorderedAccessViews(0, 8, out);
    bool twice = false, written_twin = false;
    bool refused = false;
    for (ID3D11UnorderedAccessView* view : out) {  // results in plain buffers must not be computed twice
        if (!view) continue;
        twice = true;
        ID3D11Resource* resource = nullptr;
        view->GetResource(&resource);
        D3D11_TEXTURE2D_DESC desc;
        if (!Eligible(resource, desc)) refused = true;
        else if (FreshTwin(resource)) written_twin = true;
        resource->Release();
    }
    twice &= !refused;
    if (twice) {
        context->CSGetShaderResources(0, 16, in);
        context->CSGetConstantBuffers(0, 1, &camera);
        moved = CameraTwin(camera);
        const bool reads = TwinInputs(in, in_twin);
        twice = moved || reads || written_twin;
    }
    if (twice)
        for (int i = 0; i < 8; ++i) {
            out_twin[i] = TwinView<ID3D11UnorderedAccessView, D3D11_UNORDERED_ACCESS_VIEW_DESC>(out[i], true);
            if (out[i] && !out_twin[i]) twice = false;
        }

    issue();

    if (twice) {
        context->CSSetUnorderedAccessViews(0, 8, out_twin, nullptr);
        for (int i = 0; i < 16; ++i)
            if (in_twin[i]) context->CSSetShaderResources(i, 1, &in_twin[i]);
        if (moved) context->CSSetConstantBuffers(0, 1, &moved);
        issue();
        context->CSSetUnorderedAccessViews(0, 8, out, nullptr);
        for (int i = 0; i < 16; ++i)
            if (in_twin[i]) context->CSSetShaderResources(i, 1, &in[i]);
        if (moved) context->CSSetConstantBuffers(0, 1, &camera);
    }
    ReleaseAll(out);
    ReleaseAll(in);
    if (camera) camera->Release();
    t_mirroring = false;
}

// ---- the other functions of the context that matter, hooked like the draw functions: every variant ----

using Context = ID3D11DeviceContext;
template <class... A> using Fn = void(__stdcall*)(Context*, A...);

void OnDrawAuto(Fn<> next, Context* c) { Mirrored(c, [&] { next(c); }); }
void OnIndirect(Fn<ID3D11Buffer*, UINT> next, Context* c, ID3D11Buffer* b, UINT at) {
    Mirrored(c, [&] { next(c, b, at); });
}
void OnDispatch(Fn<UINT, UINT, UINT> next, Context* c, UINT x, UINT y, UINT z) {
    MirroredDispatch(c, [&] { next(c, x, y, z); });
}
void OnDispatchIndirect(Fn<ID3D11Buffer*, UINT> next, Context* c, ID3D11Buffer* b, UINT at) {
    MirroredDispatch(c, [&] { next(c, b, at); });
}

// a copy is repeated if its source differs for the right eye, or its destination has a twin of its own
template <class Copy> void MirrorCopy(Context* c, ID3D11Resource* to, ID3D11Resource* from, Copy copy) {
    if (!Mirrors(c) || !to || !from) return copy(to, from);
    t_mirroring = true;
    ID3D11Resource* source = FreshTwin(from);
    ID3D11Resource* target = source ? EnsureTwin(to) : FreshTwin(to);
    copy(to, from);
    if (target) copy(target, source ? source : from);
    t_mirroring = false;
}
void OnCopyRegion(Fn<ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*> next, Context* c,
                  ID3D11Resource* to, UINT to_part, UINT x, UINT y, UINT z, ID3D11Resource* from, UINT part,
                  const D3D11_BOX* box) {
    MirrorCopy(c, to, from, [&](ID3D11Resource* t, ID3D11Resource* f) { next(c, t, to_part, x, y, z, f, part, box); });
}
void OnCopy(Fn<ID3D11Resource*, ID3D11Resource*> next, Context* c, ID3D11Resource* to, ID3D11Resource* from) {
    MirrorCopy(c, to, from, [&](ID3D11Resource* t, ID3D11Resource* f) { next(c, t, f); });
}
void OnResolve(Fn<ID3D11Resource*, UINT, ID3D11Resource*, UINT, DXGI_FORMAT> next, Context* c, ID3D11Resource* to,
               UINT to_part, ID3D11Resource* from, UINT part, DXGI_FORMAT format) {
    MirrorCopy(c, to, from, [&](ID3D11Resource* t, ID3D11Resource* f) { next(c, t, to_part, f, part, format); });
}

void OnUpdate(Fn<ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT> next, Context* c, ID3D11Resource* to,
              UINT part, const D3D11_BOX* box, const void* data, UINT row, UINT slice) {
    if (!Mirrors(c) || !to || !data) return next(c, to, part, box, data, row, slice);
    if (const UINT bytes = box ? 0 : CameraSize(to)) {
        float contents[kCameraBytes / 4];
        TakeContents(contents, data, bytes);
        next(c, to, part, box, data, row, slice);
        return WriteCameraTwin(to, contents, bytes);
    }
    next(c, to, part, box, data, row, slice);
    if (ID3D11Resource* twin = FreshTwin(to)) next(c, twin, part, box, data, row, slice);
}

// views: a clear or mip generation reaches the twin too
template <class View, class Desc, class Call> void MirrorView(Context* c, View* view, Call call) {
    call(view);
    if (!Mirrors(c) || !view) return;
    t_mirroring = true;
    if (View* twin = TwinView<View, Desc>(view, false)) call(twin);
    t_mirroring = false;
}
void OnClearTarget(Fn<ID3D11RenderTargetView*, const FLOAT*> next, Context* c, ID3D11RenderTargetView* v, const FLOAT* color) {
    MirrorView<ID3D11RenderTargetView, D3D11_RENDER_TARGET_VIEW_DESC>(c, v, [&](ID3D11RenderTargetView* t) { next(c, t, color); });
}
void OnClearDepth(Fn<ID3D11DepthStencilView*, UINT, FLOAT, UINT8> next, Context* c, ID3D11DepthStencilView* v, UINT flags,
                  FLOAT depth, UINT8 stencil) {
    MirrorView<ID3D11DepthStencilView, D3D11_DEPTH_STENCIL_VIEW_DESC>(
        c, v, [&](ID3D11DepthStencilView* t) { next(c, t, flags, depth, stencil); });
}
void OnClearUint(Fn<ID3D11UnorderedAccessView*, const UINT*> next, Context* c, ID3D11UnorderedAccessView* v, const UINT* value) {
    MirrorView<ID3D11UnorderedAccessView, D3D11_UNORDERED_ACCESS_VIEW_DESC>(
        c, v, [&](ID3D11UnorderedAccessView* t) { next(c, t, value); });
}
void OnClearFloat(Fn<ID3D11UnorderedAccessView*, const FLOAT*> next, Context* c, ID3D11UnorderedAccessView* v,
                  const FLOAT* value) {
    MirrorView<ID3D11UnorderedAccessView, D3D11_UNORDERED_ACCESS_VIEW_DESC>(
        c, v, [&](ID3D11UnorderedAccessView* t) { next(c, t, value); });
}
void OnMips(Fn<ID3D11ShaderResourceView*> next, Context* c, ID3D11ShaderResourceView* v) {
    MirrorView<ID3D11ShaderResourceView, D3D11_SHADER_RESOURCE_VIEW_DESC>(c, v, [&](ID3D11ShaderResourceView* t) { next(c, t); });
}

// the camera buffer on its way to the graphics card
ID3D11Resource* g_mapped;
const void* g_mapped_data;
UINT g_mapped_bytes;
using MapFn = HRESULT(__stdcall*)(Context*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
HRESULT OnMap(MapFn next, Context* c, ID3D11Resource* resource, UINT part, D3D11_MAP type, UINT flags,
              D3D11_MAPPED_SUBRESOURCE* out) {
    const HRESULT result = next(c, resource, part, type, flags, out);
    if (Mirrors(c) && SUCCEEDED(result) && out && resource && type != D3D11_MAP_READ) {
        if (const UINT bytes = CameraSize(resource)) {
            g_mapped = resource;
            g_mapped_data = out->pData;
            g_mapped_bytes = bytes;
        }
    }
    return result;
}
void OnUnmap(Fn<ID3D11Resource*, UINT> next, Context* c, ID3D11Resource* resource, UINT part) {
    float contents[kCameraBytes / 4];
    const bool camera = !t_mirroring && c == g_mirror_context && resource && resource == g_mapped;
    const UINT bytes = g_mapped_bytes;
    if (camera) {
        TakeContents(contents, g_mapped_data, bytes);
        g_mapped = nullptr;
    }
    next(c, resource, part);
    if (camera) WriteCameraTwin(resource, contents, bytes);
}

constexpr int kMirrorVariants = 6;
constexpr int kMirrorKinds = 17;
const int kMirrorSlots[kMirrorKinds] = {14, 15, 38, 39, 40, 41, 42, 46, 47, 48, 50, 51, 52, 53, 54, 57, 49};

int g_mirror_hooked;

template <class F, F Handler> struct Thunks;
template <class R, class... A, R (*Handler)(R(__stdcall*)(Context*, A...), Context*, A...)>
struct Thunks<R (*)(R(__stdcall*)(Context*, A...), Context*, A...), Handler> {
    using Original = R(__stdcall*)(Context*, A...);
    static inline Original original[kMirrorVariants] = {};
    static inline void* hooked[kMirrorVariants] = {};
    template <int V> static R __stdcall Thunk(Context* c, A... a) { return Handler(original[V], c, a...); }
    static void Hook(void* target) {
        static void* replacement[kMirrorVariants] = {
            reinterpret_cast<void*>(&Thunk<0>), reinterpret_cast<void*>(&Thunk<1>), reinterpret_cast<void*>(&Thunk<2>),
            reinterpret_cast<void*>(&Thunk<3>), reinterpret_cast<void*>(&Thunk<4>), reinterpret_cast<void*>(&Thunk<5>)};
        for (int i = 0; i < kMirrorVariants; ++i) {
            if (hooked[i] == target) return;
            if (hooked[i]) continue;
            if (Detour(target, replacement[i], reinterpret_cast<void**>(&original[i]))) { hooked[i] = target; ++g_mirror_hooked; }
            return;
        }
    }
};
#define HOOK(handler) &Thunks<decltype(&handler), &handler>::Hook
// CopyStructureCount (49) writes only buffers: nothing to repeat
void (*const kMirrorHooks[kMirrorKinds])(void*) = {
    HOOK(OnMap), HOOK(OnUnmap), HOOK(OnDrawAuto), HOOK(OnIndirect), nullptr, HOOK(OnDispatch), HOOK(OnDispatchIndirect),
    HOOK(OnCopyRegion), HOOK(OnCopy), HOOK(OnUpdate), HOOK(OnClearTarget), HOOK(OnClearUint), HOOK(OnClearFloat),
    HOOK(OnClearDepth), HOOK(OnMips), HOOK(OnResolve), nullptr};
#undef HOOK

// DrawInstancedIndirect (40) has the shape of DrawIndexedInstancedIndirect (39) but needs detours of its own
void OnPlainIndirect(Fn<ID3D11Buffer*, UINT> next, Context* c, ID3D11Buffer* b, UINT at) {
    Mirrored(c, [&] { next(c, b, at); });
}

// variants seen in the function table: filled by the watching thread of the interface layer
void* g_mirror_seen[kMirrorKinds][kMirrorVariants];

void MirrorWatch(void* volatile* table) {
    for (int kind = 0; kind < kMirrorKinds; ++kind) {
        void* function = table[kMirrorSlots[kind]];
        for (int i = 0; i < kMirrorVariants; ++i) {
            if (g_mirror_seen[kind][i] == function) break;
            if (!g_mirror_seen[kind][i]) { g_mirror_seen[kind][i] = function; break; }
        }
    }
}

void HookMirror(int kind, void* target) {
    if (kMirrorSlots[kind] == 40) return Thunks<decltype(&OnPlainIndirect), &OnPlainIndirect>::Hook(target);
    if (kMirrorHooks[kind]) kMirrorHooks[kind](target);
}

// once, when drawing is hooked
void HookMirrors(ID3D11Device* device, Context* immediate) {
    g_mirror_device = device;  // the game keeps both for as long as it runs
    g_mirror_context = immediate;
    void** table = *reinterpret_cast<void***>(immediate);
    for (int kind = 0; kind < kMirrorKinds; ++kind) HookMirror(kind, table[kMirrorSlots[kind]]);
    char text[64];
    snprintf(text, sizeof(text), "Both eyes: functions hooked: %d", g_mirror_hooked);
    Log(text);
}

void HookMirrorsSeen() {
    for (int kind = 0; kind < kMirrorKinds; ++kind)
        for (int i = 0; i < kMirrorVariants && g_mirror_seen[kind][i]; ++i) HookMirror(kind, g_mirror_seen[kind][i]);
}

// at every Present of first-person play; returns the right eye's picture of this frame, if there is one
ID3D11Texture2D* RightPicture(ID3D11Texture2D* back) {
    return g_replay ? static_cast<ID3D11Texture2D*>(FreshTwin(back)) : nullptr;
}

// decides whether the frame the game records next is repeated
void SetReplay(bool on) {
    if (on && !g_replay) ++g_epoch;  // whatever was drawn meanwhile went into one eye only
    g_replay = on;
}
