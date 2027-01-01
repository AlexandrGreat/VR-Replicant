// SteamVR connection: headset pose, the game picture in the headset and a flat screen for menus.
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <tlhelp32.h>
#include <dxgi.h>
#include <cstdio>
#include "openvr.h"
#include "minhook/include/MinHook.h"

void Log(const char* text);

namespace vrscreen {

volatile float kDistance = 2.0f;  // meters to the screen
volatile float kMenuDegrees = 65.0f;  // width of the menu screen, degrees
const volatile uint32_t* g_menu;       // in the game: non-zero while a menu is open
volatile bool g_panel_visible;         // the settings panel is open
volatile LONG g_presents;              // presented frames since the last camera update
const volatile uint8_t* g_scene;       // in the game: 1 while a cutscene is playing

vr::IVRSystem* g_system;
vr::IVROverlay* g_overlay;
vr::VROverlayHandle_t g_handle;
ID3D11Texture2D* g_copy;
volatile bool g_linear;
enum Mode { kMono, kAlternating, kBothEyes };
volatile int g_mode = kMono;  // setting: how the two eyes are rendered
bool Alternating() { return g_mode == kAlternating; }
bool BothEyes() { return g_mode == kBothEyes; }
volatile float g_brightness = 0.8f;
volatile int g_delay = 2;               // g_delay: how many frames the renderer lags behind the camera
SRWLOCK g_lock = SRWLOCK_INIT;
bool g_active, g_placed_idle;

using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
PresentFn g_present;
void** g_present_slot;

#include "vr_replicant_eyes.h"

struct Shot { vr::HmdMatrix34_t pose; int eye; bool have_pose; float fov; Camera camera; };
Shot g_shots[3];  // [0] is the latest camera frame, then older ones
#include "vr_replicant_replay.h"
#include "vr_replicant_hud.h"

bool Pose(vr::HmdMatrix34_t& out, float predict) {
    if (!g_system) return false;
    vr::TrackedDevicePose_t pose{};
    g_system->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, predict, &pose, 1);
    if (!pose.bPoseIsValid) return false;
    out = pose.mDeviceToAbsoluteTracking;
    return true;
}

// reports the pose the camera builds the current frame with
void Frame(const vr::HmdMatrix34_t* pose, bool active, float fov, int eye, const Camera* camera = nullptr) {
    AcquireSRWLockExclusive(&g_lock);
    g_shots[2] = g_shots[1];
    g_shots[1] = g_shots[0];
    g_shots[0].eye = eye;
    g_shots[0].fov = fov;
    g_shots[0].have_pose = pose != nullptr;
    g_shots[0].camera = camera ? *camera : Camera{};
    if (pose) g_shots[0].pose = *pose;
    g_active = active;
    InterlockedExchange(&g_presents, 0);
    ReleaseSRWLockExclusive(&g_lock);
}

// puts the screen in front of a pose, kDistance away along the view direction
void Place(const vr::HmdMatrix34_t& head) {
    vr::HmdMatrix34_t screen = head;
    for (int row = 0; row < 3; ++row) screen.m[row][3] -= kDistance * head.m[row][2];
    g_overlay->SetOverlayTransformAbsolute(g_handle, vr::TrackingUniverseStanding, &screen);
}

void Submit(IDXGISwapChain* swapchain) {
    ID3D11Texture2D* back = nullptr;
    if (FAILED(swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) return;
    ID3D11Device* device = nullptr;
    back->GetDevice(&device);
    ID3D11DeviceContext* context = nullptr;
    device->GetImmediateContext(&context);

    static int steady;  // frames of first-person play in a row
    const bool replayed = g_replay;
    g_replay = false;  // our own commands here are not the game's
    // the first-person view goes straight to the eyes; everything else is shown on a flat screen
    if (g_compositor) {
        D3D11_TEXTURE2D_DESC screen;
        back->GetDesc(&screen);
        g_screen_width = screen.Width;
        g_screen_height = screen.Height;
        AcquireSRWLockShared(&g_lock);
        Shot latest = g_shots[g_delay];
        bool in_view = g_active;
        ReleaseSRWLockShared(&g_lock);
        bool scene = g_scene && *g_scene == 1;
        bool menu = g_panel_visible || InterlockedCompareExchange(&g_presents, 0, 0) > 6
                    || (g_menu && *g_menu != 0 && !scene);
        if (in_view && !menu && latest.have_pose) {
            InterlockedIncrement(&g_presents);
            g_placed_idle = false;
            g_overlay->HideOverlay(g_handle);
            g_replay = replayed;
            ID3D11Texture2D* right = RightPicture(back);
            g_replay = false;
            AcquireSRWLockShared(&g_scene_depth_lock);
            Publish(device, context, back, latest.pose, latest.fov, latest.eye, Alternating(), latest.camera, g_scene_depth, right);
            ReleaseSRWLockShared(&g_scene_depth_lock);
            g_look_for_depth = g_depth_fix && Alternating();  // once a frame
            // half a second of play first, so that the hooks do not go in during a loading screen
            if ((g_hud_layer || BothEyes()) && ++steady > 30) HookStep(device, context, steady);
            PresentHud(context, g_hud_redirect, latest.pose, latest.fov, latest.camera.aspect);
            g_hud_redirect = g_hud_layer;  // for the frame the game records next
            g_replay = replayed;
            SetReplay(BothEyes() && g_mirror_context);
            context->Release();
            device->Release();
            back->Release();
            return;
        }
        steady = 0;
        SetReplay(false);
        Idle();
        PresentHud(context, false, latest.pose, latest.fov, 0.0f);
        HideHud();
        g_overlay->ShowOverlay(g_handle);
    }

    D3D11_TEXTURE2D_DESC desc, old{};
    back->GetDesc(&desc);
    if (g_copy) g_copy->GetDesc(&old);
    if (!g_copy || old.Width != desc.Width || old.Height != desc.Height || old.Format != desc.Format) {
        if (g_copy) { g_copy->Release(); g_copy = nullptr; }
        D3D11_TEXTURE2D_DESC copy = desc;
        copy.SampleDesc.Count = 1;
        copy.SampleDesc.Quality = 0;
        copy.Usage = D3D11_USAGE_DEFAULT;
        copy.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        copy.CPUAccessFlags = 0;
        copy.MiscFlags = 0;
        device->CreateTexture2D(&copy, nullptr, &g_copy);
    }
    if (g_copy) {
        if (desc.SampleDesc.Count > 1) context->ResolveSubresource(g_copy, 0, back, 0, desc.Format);
        else context->CopyResource(g_copy, back);

        InterlockedIncrement(&g_presents);
        g_overlay->SetOverlayWidthInMeters(g_handle, 2.0f * kDistance * tanf(kMenuDegrees * 3.14159265f / 360.0f));
        if (!g_placed_idle) {
            vr::HmdMatrix34_t head;
            if (Pose(head, 0.0f)) {
                float yaw = atan2f(head.m[0][2], head.m[2][2]), c = cosf(yaw), s = sinf(yaw);
                vr::HmdMatrix34_t level = {{{c, 0, s, head.m[0][3]}, {0, 1, 0, head.m[1][3]}, {-s, 0, c, head.m[2][3]}}};
                Place(level);
                g_placed_idle = true;
            }
        }
        float level = g_brightness;
        g_overlay->SetOverlayColor(g_handle, level, level, level);
        vr::Texture_t texture{g_copy, vr::TextureType_DirectX, g_linear ? vr::ColorSpace_Linear : vr::ColorSpace_Gamma};
        vr::EVROverlayError error = g_overlay->SetOverlayTexture(g_handle, &texture);
        static bool reported = false;
        if (error != vr::VROverlayError_None && !reported) {
            char text[96];
            snprintf(text, sizeof(text), "SetOverlayTexture error %d, format %d", error, desc.Format);
            Log(text);
            reported = true;
        }
    }
    context->Release();
    device->Release();
    back->Release();
}

// the settings panel is copied straight into the game frame: visible on the monitor and in the headset
const uint32_t* g_panel_pixels;  // BGRA from GDI
int g_panel_width, g_panel_height;
volatile LONG g_panel_version;
ID3D11Texture2D* g_panel_texture;

void DrawPanel(IDXGISwapChain* swapchain) {
    ID3D11Texture2D* back = nullptr;
    if (FAILED(swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) return;
    D3D11_TEXTURE2D_DESC desc, old{};
    back->GetDesc(&desc);
    const DXGI_FORMAT format = desc.Format;
    const bool ten = format == DXGI_FORMAT_R10G10B10A2_UNORM;
    const bool bgr = format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    const bool rgb = format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    const UINT width = g_panel_width, height = g_panel_height;
    if ((ten || bgr || rgb) && desc.SampleDesc.Count == 1 && width <= desc.Width && height <= desc.Height) {
        ID3D11Device* device = nullptr;
        back->GetDevice(&device);
        ID3D11DeviceContext* context = nullptr;
        device->GetImmediateContext(&context);
        static LONG uploaded = -1;
        if (g_panel_texture) g_panel_texture->GetDesc(&old);
        if (!g_panel_texture || old.Format != format) {
            if (g_panel_texture) { g_panel_texture->Release(); g_panel_texture = nullptr; }
            D3D11_TEXTURE2D_DESC own{};
            own.Width = width;
            own.Height = height;
            own.MipLevels = own.ArraySize = 1;
            own.Format = format;
            own.SampleDesc.Count = 1;
            own.Usage = D3D11_USAGE_DEFAULT;
            own.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            device->CreateTexture2D(&own, nullptr, &g_panel_texture);
            uploaded = -1;
        }
        if (g_panel_texture) {
            if (uploaded != g_panel_version) {  // convert to the format of the game frame
                uploaded = g_panel_version;
                static uint32_t converted[1024 * 1024];
                for (UINT i = 0; i < width * height; ++i) {
                    uint32_t p = g_panel_pixels[i], r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                    converted[i] = ten ? (r * 1023 / 255) | (g * 1023 / 255) << 10 | (b * 1023 / 255) << 20 | 3u << 30
                                 : bgr ? p | 0xFF000000u
                                       : r | g << 8 | b << 16 | 0xFF000000u;
                }
                context->UpdateSubresource(g_panel_texture, 0, nullptr, converted, width * 4, 0);
            }
            context->CopySubresourceRegion(back, 0, (desc.Width - width) / 2, (desc.Height - height) / 2, 0,
                                           g_panel_texture, 0, nullptr);
        }
        context->Release();
        device->Release();
    } else {
        static bool reported = false;
        if (!reported) {
            char text[96];
            snprintf(text, sizeof(text), "Cannot draw the panel: frame %ux%u, format %d", desc.Width, desc.Height, format);
            Log(text);
            reported = true;
        }
    }
    back->Release();
}

HRESULT __stdcall OnPresent(IDXGISwapChain* swapchain, UINT sync, UINT flags) {
    if (!(flags & DXGI_PRESENT_TEST)) {
        if (g_panel_visible) DrawPanel(swapchain);
        if (g_overlay) Submit(swapchain);
    }
    return g_present(swapchain, sync, flags);
}

bool WriteSlot(void* value) {
    DWORD old = 0;
    if (!VirtualProtect(g_present_slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    InterlockedExchangePointer(g_present_slot, value);
    VirtualProtect(g_present_slot, sizeof(void*), old, &old);
    return true;
}

// all swap chains share the method table, so take it from a temporary one
bool HookPresent() {
    HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, nullptr, nullptr);
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 1;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    IDXGISwapChain* swapchain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    HRESULT result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                                   D3D11_SDK_VERSION, &desc, &swapchain, &device, nullptr, &context);
    if (SUCCEEDED(result)) {
        void** table = *reinterpret_cast<void***>(swapchain);
        g_present_slot = &table[8];  // IDXGISwapChain::Present
        g_present = reinterpret_cast<PresentFn>(*g_present_slot);
        WriteSlot(reinterpret_cast<void*>(&OnPresent));
        swapchain->Release();
        context->Release();
        device->Release();
    }
    DestroyWindow(window);
    return SUCCEEDED(result);
}

void Init(const wchar_t* folder) {
    wchar_t path[MAX_PATH];
    swprintf(path, MAX_PATH, L"%lsopenvr_api.dll", folder);
    HMODULE dll = LoadLibraryW(path);
    if (!dll) { Log("openvr_api.dll not found next to the DLL: running without a headset"); return; }
    using InitFn = uint32_t(__cdecl*)(vr::EVRInitError*, vr::EVRApplicationType, const char*);
    using InterfaceFn = void*(__cdecl*)(const char*, vr::EVRInitError*);
    auto init = reinterpret_cast<InitFn>(GetProcAddress(dll, "VR_InitInternal2"));
    auto get = reinterpret_cast<InterfaceFn>(GetProcAddress(dll, "VR_GetGenericInterface"));
    if (!init || !get) { Log("Unsuitable openvr_api.dll"); return; }
    vr::EVRInitError error = vr::VRInitError_None;
    // a scene application would start SteamVR by itself, so only connect when it is already running
    if (!SteamVrRunning()) { Log("SteamVR is not running: running without a headset"); return; }
    init(&error, vr::VRApplication_Scene, nullptr);
    if (error) { Log("SteamVR is not responding: running without a headset"); return; }
    g_system = static_cast<vr::IVRSystem*>(get(vr::IVRSystem_Version, &error));
    if (error) g_system = nullptr;
    if (!g_system) { Log("SteamVR is too old (IVRSystem): update it"); return; }
    Log("Headset connected");

    g_overlay = static_cast<vr::IVROverlay*>(get(vr::IVROverlay_Version, &error));
    if (error || !g_overlay || g_overlay->CreateOverlay("vr_replicant.screen", "VR Replicant", &g_handle) != vr::VROverlayError_None) {
        g_overlay = nullptr;
        Log("Could not create the headset screen: use Desktop+");
        return;
    }
    g_overlay->SetOverlayFlag(g_handle, vr::VROverlayFlags_IgnoreTextureAlpha, true);
    g_overlay->ShowOverlay(g_handle);
    g_compositor = static_cast<vr::IVRCompositor*>(get(vr::IVRCompositor_Version, &error));
    if (error) g_compositor = nullptr;
    if (g_compositor) StartDirect();
    else Log("No compositor interface: the headset shows a flat screen only");
    Log(HookPresent() ? "Headset screen enabled" : "Could not hook Present");
}

void Shutdown() {
    if (g_present_slot) {
        WriteSlot(reinterpret_cast<void*>(g_present));
        Sleep(200);  // let the render thread leave our code
        SetReplay(false);
    }
    StopDirect();
    ShutdownHud();
    g_compositor = nullptr;
    if (g_panel_texture) { g_panel_texture->Release(); g_panel_texture = nullptr; }
    if (g_overlay) g_overlay->DestroyOverlay(g_handle);
    if (g_copy) { g_copy->Release(); g_copy = nullptr; }
    if (HMODULE dll = GetModuleHandleW(L"openvr_api.dll")) {
        if (g_system) {
            if (auto stop = reinterpret_cast<void(__cdecl*)()>(GetProcAddress(dll, "VR_ShutdownInternal"))) stop();
        }
    }
    g_system = nullptr;
    g_overlay = nullptr;
}

}  // namespace vrscreen
