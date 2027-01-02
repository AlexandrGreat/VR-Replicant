// VR Replicant: first-person view and VR for NieR Replicant ver.1.22474487139.
// Build (x64 Native Tools Command Prompt for VS):
//   cl /LD /O2 /MT /EHsc /std:c++17 /utf-8 vr_replicant.cpp user32.lib d3d11.lib
// The only keyboard hotkey is tilde (`), which opens the settings panel. Gamepad: hold the right stick.
// Every function and setting is in the panel; values are stored in vr_replicant.ini next to the DLL.
#include <windows.h>
#include <tlhelp32.h>
#include <xinput.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "vr_replicant_screen.h"
#include "vr_replicant_pad.h"

namespace {
FILE* g_log_file;
}

void Log(const char* text) {
    if (g_log_file) { fprintf(g_log_file, "%s\n", text); fflush(g_log_file); }
}

namespace {

// ---- settings ----
constexpr float kMouseSpeed = 0.0025f;  // radians per pixel
constexpr float kStickSpeed = 2.6f;     // radians per second at full deflection
volatile float kEyeDistance = 0.064f;  // distance between the eyes, meters
volatile bool kCutsceneLook = true;   // look around with your head during cutscenes
volatile float kNearFlat = 0.05f;      // same without a headset: smaller values break distant shadows
volatile float kNearClip = 0.03f;      // near clip plane, meters
volatile float kHeadReach = 0.2f;      // how far the head can move sideways from the character, meters
volatile float kLadderBack = 0.35f;    // on ladders the camera steps back from the character by this much, meters
volatile float kPredict = 0.03f;       // headset pose prediction, seconds

// ---- offsets from the exe base ----
constexpr uintptr_t kViewAt = 0x345C10, kFovAt = 0x345BA3, kNearAt = 0x345BCA;
constexpr uintptr_t kAspectAt = 0x345BD2, kGameAspect = 0x442DE38;  // width to height of the projection
constexpr uintptr_t kRenderCamera = 0x443EDD0, kPlayerPtr = 0x26F9560;
constexpr uintptr_t kEventRunning = 0x3782CA0 + 0x160160, kSideView = 0x435AECF;

const uint8_t kViewOriginal[60] = {
    0x0F,0x10,0x87,0x40,0x02,0x00,0x00, 0x48,0x8D,0x54,0x24,0x30, 0x0F,0x10,0x8F,0x50,0x02,0x00,0x00,
    0x48,0x8D,0x0D,0xA6,0x91,0x0F,0x04, 0x0F,0x29,0x44,0x24,0x30, 0x0F,0x10,0x87,0x60,0x02,0x00,0x00,
    0x0F,0x29,0x4C,0x24,0x40, 0x0F,0x10,0x8F,0x70,0x02,0x00,0x00, 0x0F,0x29,0x44,0x24,0x50,
    0x0F,0x29,0x4C,0x24,0x60};
const uint8_t kFovOriginal[8] = {0xF3,0x0F,0x10,0x87,0xC0,0x02,0x00,0x00};
const uint8_t kNearOriginal[8] = {0xF3,0x0F,0x10,0x97,0xC8,0x02,0x00,0x00};
const uint8_t kAspectOriginal[8] = {0xF3,0x0F,0x10,0x1D,0x5E,0x82,0x0E,0x04};

HMODULE g_self;
uintptr_t g_base;
float* g_near_data;  // [0] FOV, [1] near plane, [2] aspect; must be within 2 GB of the game
uint8_t g_fov_patch[8], g_near_patch[8], g_aspect_patch[8];

volatile LONG g_mouse_x, g_mouse_y;
volatile float g_sensitivity = 1.0f, g_mouse_mult = 1.0f, g_stick_mult = 1.0f, g_free_speed = 3.0f;

// free camera
enum FreeKey : LONG { kW = 1, kA = 2, kS = 4, kD = 8, kRise = 16, kSink = 32, kFast = 64 };
volatile LONG g_free_keys;
volatile bool g_panel_open;
volatile bool g_freecam;
float g_free_pos[3];
bool g_was_free;
volatile bool g_teleport;  // move the character to where the camera is
volatile bool g_resume_after_teleport = true;
int g_teleport_frames;
float g_teleport_to[3];
using XInputFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
XInputFn g_xinput, g_real_xinput;  // g_xinput: what the mod reads, VR controllers included
unsigned g_frame;
// camera position and rotation shared by a stereo frame pair
float g_pair_left[3], g_pair_up[3], g_pair_ahead[3], g_pair_eye[3];
vr::HmdMatrix34_t g_pair_pose;
bool g_pair_tracked;
volatile bool g_unload, g_enabled, g_active, g_recenter, g_reheight, g_quit, g_hide_model = true;
bool g_was_scene;

float g_yaw, g_pitch, g_fov = 0.9f, g_height = 1.5f, g_forward = 0.0f;
float g_head_yaw, g_origin[3];
uintptr_t g_hidden_actor, g_side_owner, g_last_actor;
float g_last_pos[3], g_last_face;
ULONGLONG g_align_until, g_last_tick;
alignas(16) float g_matrix[16];

// reads and writes that don't crash the game on a bad address
bool Read(uintptr_t address, void* out, size_t size) {
    SIZE_T done = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), out, size, &done) && done == size;
}
bool Write(uintptr_t address, const void* data, size_t size) {
    SIZE_T done = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), data, size, &done) && done == size;
}
template <class T> T Get(uintptr_t address, T fallback = T{}) {
    T value;
    return Read(address, &value, sizeof(value)) ? value : fallback;
}
template <class T> void Set(uintptr_t address, T value) { Write(address, &value, sizeof(value)); }

bool WriteCode(uintptr_t offset, const void* data, size_t size) {
    void* target = reinterpret_cast<void*>(g_base + offset);
    DWORD old = 0;
    if (!VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(target, data, size);
    VirtualProtect(target, size, old, &old);
    FlushInstructionCache(GetCurrentProcess(), target, size);
    return true;
}

void Deactivate() {
    if (g_hidden_actor) {
        Set<float>(g_hidden_actor + 0x6BB78, 1.0f);
        Set<float>(g_hidden_actor + 0x6BB70, 1.0f);
        g_hidden_actor = 0;
    }
    if (g_side_owner) {
        if (Get<uintptr_t>(g_base + kPlayerPtr) == g_side_owner) Set<uint8_t>(g_base + kSideView, 1);
        g_side_owner = 0;
    }
    if (g_active) {
        WriteCode(kFovAt, kFovOriginal, sizeof(kFovOriginal));
        WriteCode(kNearAt, kNearOriginal, sizeof(kNearOriginal));
        WriteCode(kAspectAt, kAspectOriginal, sizeof(kAspectOriginal));
        g_active = false;
    }
}

void HideModel(uintptr_t actor) {
    if (g_hidden_actor && (actor != g_hidden_actor || !g_hide_model)) {
        Set<float>(g_hidden_actor + 0x6BB78, 1.0f);
        Set<float>(g_hidden_actor + 0x6BB70, 1.0f);
        g_hidden_actor = 0;
    }
    if (!g_hide_model) return;
    float value = Get<float>(actor + 0x6BB70, -1.0f), goal = Get<float>(actor + 0x6BB78, -1.0f);
    if ((value != 0.0f && value != 1.0f) || (goal != 0.0f && goal != 1.0f)) return;
    Set<float>(actor + 0x6BB78, 0.0f);
    Set<float>(actor + 0x6BB70, 0.0f);
    g_hidden_actor = actor;
}

bool Down(int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; }

bool GameActive();

// right stick of the most deflected controller, -1 to 1
void RightStick(float& x, float& y) {
    x = y = 0;
    if (!g_xinput || g_panel_open || !GameActive()) return;
    float best = 0;
    for (DWORD index = 0; index < 4; ++index) {
        XINPUT_STATE state{};
        if (g_xinput(index, &state) != ERROR_SUCCESS) continue;
        float sx = state.Gamepad.sThumbRX / 32767.0f, sy = state.Gamepad.sThumbRY / 32767.0f;
        float length = sqrtf(sx * sx + sy * sy), dead = 0.26f;
        if (length <= dead || length <= best) continue;
        best = length;
        float scale = fminf(1.0f, (length - dead) / (1 - dead)) / length;
        x = sx * scale;
        y = sy * scale;
    }
}

void Turn(const float in[3], float angle, float out[3]) {
    float c = cosf(angle), s = sinf(angle);
    out[0] = c * in[0] + s * in[2];
    out[1] = in[1];
    out[2] = -s * in[0] + c * in[2];
}

// left stick and triggers (right is up, left is down) for the free camera
void MoveStick(float& x, float& y, float& vertical, bool& fast) {
    x = y = vertical = 0;
    fast = false;
    if (!g_xinput || g_panel_open || !GameActive()) return;
    for (DWORD index = 0; index < 4; ++index) {
        XINPUT_STATE state{};
        if (g_xinput(index, &state) != ERROR_SUCCESS) continue;
        float sx = state.Gamepad.sThumbLX / 32767.0f, sy = state.Gamepad.sThumbLY / 32767.0f;
        if (sqrtf(sx * sx + sy * sy) > 0.26f) { x = sx; y = sy; }
        if (state.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_THUMB) fast = true;
        float triggers = (state.Gamepad.bRightTrigger - state.Gamepad.bLeftTrigger) / 255.0f;
        if (fabsf(triggers) > 0.1f) vertical = triggers;
    }
}

// headset axes in game space; also stores the center and height when requested
void HeadAxes(const vr::HmdMatrix34_t& pose, float l[3], float u[3], float f[3], float p[3]) {
  // OpenVR columns are right, up, back; the game world is rotated 180 degrees around the vertical axis
    l[0] = pose.m[0][0];  l[1] = -pose.m[1][0]; l[2] = pose.m[2][0];
    u[0] = -pose.m[0][1]; u[1] = pose.m[1][1];  u[2] = -pose.m[2][1];
    f[0] = pose.m[0][2];  f[1] = -pose.m[1][2]; f[2] = pose.m[2][2];
    p[0] = -pose.m[0][3]; p[1] = pose.m[1][3];  p[2] = -pose.m[2][3];
    if (g_recenter) {
        g_head_yaw = atan2f(f[0], f[2]);
        memcpy(g_origin, p, 3 * sizeof(float));
        g_recenter = false;
    }
    if (g_reheight) {  // the player stood up or sat down: update height only, keep the direction
        g_origin[1] = p[1];
        g_reheight = false;
    }
}

// with direct-to-eyes output the headset lenses decide the FOV and, if asked to, the shape of the frame
bool LensShape() { return vrscreen::g_compositor && vrscreen::g_lens_shape; }
float Fov() { return !vrscreen::g_compositor ? g_fov : LensShape() ? vrscreen::g_shaped_fov : vrscreen::g_direct_fov; }
void SetLens() {
    g_near_data[0] = Fov();
    g_near_data[1] = vrscreen::g_system ? kNearClip : kNearFlat;
    g_near_data[2] = LensShape() ? vrscreen::g_shaped_aspect : Get<float>(g_base + kGameAspect, 16.0f / 9.0f);
}

// builds the matrix for the renderer, shifting the camera to the current eye in stereo
void Output(float left[3], float up[3], float ahead[3], float eye[3], vr::HmdMatrix34_t pose, bool tracked,
            bool restarted) {
  // alternate-frame stereo: even frames for the left eye, odd for the right
    // both eyes every frame: the game draws the left one, the mod repeats it for the right one
    const bool both = vrscreen::BothEyes() && vrscreen::g_compositor;
    vrscreen::g_eye_shift = kEyeDistance;
    int view_eye = both ? 0 : static_cast<int>(++g_frame & 1);
    if (view_eye == 0) {  // the left frame sets the camera for the whole pair
        memcpy(g_pair_left, left, sizeof(g_pair_left));
        memcpy(g_pair_up, up, sizeof(g_pair_up));
        memcpy(g_pair_ahead, ahead, sizeof(g_pair_ahead));
        memcpy(g_pair_eye, eye, sizeof(g_pair_eye));
        g_pair_pose = pose;
        g_pair_tracked = tracked;
    // with the depth fix every frame has its own camera
    } else if (vrscreen::Alternating() && !restarted && !(vrscreen::g_depth_fix && vrscreen::g_depth_found)) {
        memcpy(left, g_pair_left, sizeof(g_pair_left));
        memcpy(up, g_pair_up, sizeof(g_pair_up));
        memcpy(ahead, g_pair_ahead, sizeof(g_pair_ahead));
        memcpy(eye, g_pair_eye, sizeof(g_pair_eye));
        pose = g_pair_pose;
        tracked = g_pair_tracked;
    }
    vrscreen::Camera camera{};
    for (int row = 0; row < 3; ++row) {
        camera.right[row] = -left[row];
        camera.up[row] = up[row];
        camera.ahead[row] = ahead[row];
        camera.center[row] = eye[row];
    }
    camera.near_clip = g_near_data[1];
    camera.eye_distance = kEyeDistance;
    camera.aspect = LensShape() ? g_near_data[2] : 0.0f;  // 0: the shape of the game picture
    vrscreen::Frame(tracked ? &pose : nullptr, true, Fov(), view_eye, &camera);
    float side = both || vrscreen::Alternating() ? (view_eye == 0 ? 0.5f : -0.5f) * kEyeDistance : 0.0f;
    for (int row = 0; row < 3; ++row) {
        g_matrix[row * 4 + 0] = left[row];
        g_matrix[row * 4 + 1] = up[row];
        g_matrix[row * 4 + 2] = ahead[row];
        g_matrix[row * 4 + 3] = eye[row] + left[row] * side;
    }
}

void ShowModelAndSideView() {
    if (g_hidden_actor) {
        Set<float>(g_hidden_actor + 0x6BB78, 1.0f);
        Set<float>(g_hidden_actor + 0x6BB70, 1.0f);
        g_hidden_actor = 0;
    }
    if (g_side_owner) {
        if (Get<uintptr_t>(g_base + kPlayerPtr) == g_side_owner) Set<uint8_t>(g_base + kSideView, 1);
        g_side_owner = 0;
    }
}

void Activate() {
    SetLens();
    WriteCode(kFovAt, g_fov_patch, sizeof(g_fov_patch));
    WriteCode(kNearAt, g_near_patch, sizeof(g_near_patch));
    WriteCode(kAspectAt, g_aspect_patch, sizeof(g_aspect_patch));
    g_active = true;
}

// On a ladder the player's current state is StateActionLadder (class known from github.com/Martymoose98/CapgrasDelusion,
// checked in the game's code). Ordinary jumps are other states. Only the current state counts: the slot 0x10 further on
// holds a state that was merely asked for, and a ladder can stay there long after.
constexpr uintptr_t kLadderState = 0xC94180;  // vtable
constexpr uintptr_t kCurrentState = 0x16200;  // from the player pointer

bool OnLadder(uintptr_t actor) {
    static bool was;
    const uintptr_t state = Get<uintptr_t>(actor + kCurrentState);
    const bool on = state && Get<uintptr_t>(state) == g_base + kLadderState;
    if (on != was) Log(on ? "Ladder: on" : "Ladder: off");
    was = on;
    return on;
}

// Called by the game once per frame instead of its matrix copy. Returns the matrix to render with.
extern "C" float* OnCamera(uint8_t* manager) {
    memcpy(g_matrix, manager + 0x240, sizeof(g_matrix));

    ULONGLONG tick = GetTickCount64();
    bool resumed = tick - g_last_tick > 200;  // the camera wasn't updated: pause, menu or loading
    float dt = fminf((tick - g_last_tick) / 1000.0f, 0.05f);
    g_last_tick = tick;
    float mouse_x = static_cast<float>(InterlockedExchange(&g_mouse_x, 0));
    float mouse_y = static_cast<float>(InterlockedExchange(&g_mouse_y, 0));

  // mouse movement made in a pause or menu must not turn the camera
    bool menu = Get<uint32_t>(g_base + 0x435AF8C) != 0 && Get<uint8_t>(g_base + kEventRunning) != 1;
    if (resumed || menu || g_panel_open) mouse_x = mouse_y = 0;

    uintptr_t actor = Get<uintptr_t>(g_base + kPlayerPtr);
    float player[3];
    bool have_player = actor && Read(actor + 0x9C, &player[0], 4) && Read(actor + 0xAC, &player[1], 4)
                       && Read(actor + 0xBC, &player[2], 4);
    if (g_teleport_frames > 0 && have_player) {  // position column of the character matrix
        --g_teleport_frames;
        Set<float>(actor + 0x9C, g_teleport_to[0]);
        Set<float>(actor + 0xAC, g_teleport_to[1]);
        Set<float>(actor + 0xBC, g_teleport_to[2]);
        memcpy(player, g_teleport_to, sizeof(player));
        memcpy(g_last_pos, g_teleport_to, sizeof(g_last_pos));  // our own teleport doesn't count as an area transition
    }
    vr::HmdMatrix34_t pose{};
    bool tracked = vrscreen::Pose(pose, kPredict);
    bool scene = Get<uint8_t>(g_base + kEventRunning) == 1;
  // without a headset cutscenes are left untouched
    if (!(g_enabled || g_freecam) || g_quit || (scene ? !(kCutsceneLook && tracked) : !have_player)) {
        Deactivate();
        g_was_free = false;
        vrscreen::Frame(nullptr, false, g_fov, 0);
        return g_matrix;
    }

    bool restarted = !g_active;
    if (restarted) Activate();

    if (scene) {  // the cutscene camera drives; the head only turns the view relative to it
        if (!g_was_scene) g_recenter = true;  // scene start: wherever the head points now is "forward"
        g_was_scene = true;
        ShowModelAndSideView();
        SetLens();
        float l[3], u[3], f[3], p[3], left[3], up[3], ahead[3];
        HeadAxes(pose, l, u, f, p);
        const float* head[3] = {l, u, f};
        float* out[3] = {left, up, ahead};
        for (int axis = 0; axis < 3; ++axis) {
            float local[3];
            Turn(head[axis], -g_head_yaw, local);
            for (int row = 0; row < 3; ++row)
                out[axis][row] = g_matrix[row * 4] * local[0] + g_matrix[row * 4 + 1] * local[1]
                                 + g_matrix[row * 4 + 2] * local[2];
        }
        float eye[3] = {g_matrix[3], g_matrix[7], g_matrix[11]};
        Output(left, up, ahead, eye, pose, true, restarted);
        return g_matrix;  // the game camera is not touched
    }
    if (g_was_scene) {  // after a cutscene, look where the character looks again
        g_was_scene = false;
        restarted = true;
    }
    float dx = player[0] - g_last_pos[0], dy = player[1] - g_last_pos[1], dz = player[2] - g_last_pos[2];
    float moved2 = dx * dx + dy * dy + dz * dz;
    float facing = atan2f(Get<float>(actor + 0x98), Get<float>(actor + 0xB8));
  // a pause neither moves nor turns the character; loading a save changes at least one of the two
    bool reloaded = resumed && (moved2 > 0.0025f || fabsf(remainderf(facing - g_last_face, 6.2831853f)) > 0.05f);
    if (restarted || reloaded || actor != g_last_actor || moved2 > 4.0f) g_align_until = tick + 500;
    g_last_face = facing;
    g_last_actor = actor;
    memcpy(g_last_pos, player, sizeof(player));

    float stick_x, stick_y;
    RightStick(stick_x, stick_y);
    float mouse_speed = kMouseSpeed * g_mouse_mult, stick_speed = kStickSpeed * g_stick_mult * dt;
    g_yaw -= (mouse_x * mouse_speed + stick_x * stick_speed) * g_sensitivity;
    g_pitch += (mouse_y * mouse_speed - stick_y * stick_speed) * g_sensitivity;
    g_pitch = fmaxf(-1.5f, fminf(1.5f, g_pitch));
    if (tick < g_align_until) {  // after a transition, look where the character looks
        float x = Get<float>(actor + 0x98), z = Get<float>(actor + 0xB8);
        float length = sqrtf(x * x + z * z);
        if (length > 0.5f && length < 1.5f) {
            g_yaw = atan2f(x, z);
            g_pitch = 0.0f;
            g_recenter = true;
        }
    }
    SetLens();

    float left[3], up[3], ahead[3], moved[3] = {0, 0, 0};
    if (tracked) {
        float l[3], u[3], f[3], p[3];
        HeadAxes(pose, l, u, f, p);
        float angle = g_yaw - g_head_yaw;
        float offset[3] = {p[0] - g_origin[0], p[1] - g_origin[1], p[2] - g_origin[2]};
        Turn(l, angle, left);
        Turn(u, angle, up);
        Turn(f, angle, ahead);
        float reach = sqrtf(offset[0] * offset[0] + offset[2] * offset[2]);
        if (reach > kHeadReach) {  // don't let the head peek through walls
            offset[0] *= kHeadReach / reach;
            offset[2] *= kHeadReach / reach;
        }
        Turn(offset, angle, moved);
    } else {  // no headset: mouse
        float cy = cosf(g_yaw), sy = sinf(g_yaw), cp = cosf(g_pitch), sp = sinf(g_pitch);
        left[0] = cy;      left[1] = 0;   left[2] = -sy;
        up[0] = sy * sp;   up[1] = cp;    up[2] = cy * sp;
        ahead[0] = sy * cp; ahead[1] = -sp; ahead[2] = cy * cp;
    }

    float eye[3] = {player[0] + sinf(g_yaw) * g_forward + moved[0], player[1] + g_height + moved[1],
                    player[2] + cosf(g_yaw) * g_forward + moved[2]};
    {   // step back from a ladder: away from where the character faces, so that looking around changes nothing
        static float back;  // eased, no jump
        const bool ladder = kLadderBack > 0.0f && OnLadder(actor);
        back += ((ladder ? kLadderBack : 0.0f) - back) * fminf(1.0f, dt * 8.0f);
        const float x = Get<float>(actor + 0x98), z = Get<float>(actor + 0xB8);
        const float length = sqrtf(x * x + z * z);
        if (length > 0.5f && length < 1.5f) {
            eye[0] -= x / length * back;
            eye[2] -= z / length * back;
        }
    }
    if (g_freecam) {
        if (!g_was_free) {  // start flying from where the eyes were
            memcpy(g_free_pos, eye, sizeof(eye));
            g_was_free = true;
        }
        if (tick < g_align_until) memcpy(g_free_pos, eye, sizeof(eye));  // transition or loading: back to the character
        float stick_side, stick_ahead, stick_up;
        bool stick_fast;
        MoveStick(stick_side, stick_ahead, stick_up, stick_fast);
        LONG keys = g_free_keys;
        auto key = [keys](FreeKey k) { return (keys & k) ? 1.0f : 0.0f; };
        float step = g_free_speed * (((keys & kFast) || stick_fast) ? 4.0f : 1.0f) * dt;
        float forward = (key(kW) - key(kS) + stick_ahead) * step;
        float right = (key(kD) - key(kA) + stick_side) * step;
        float rise = (key(kRise) - key(kSink) + stick_up) * step;
        for (int i = 0; i < 3; ++i) g_free_pos[i] += ahead[i] * forward - left[i] * right;
        g_free_pos[1] += rise;
        for (int i = 0; i < 3; ++i) eye[i] = g_free_pos[i] + moved[i];
        ShowModelAndSideView();
        if (g_teleport) {
            g_teleport = false;
            memcpy(g_teleport_to, g_free_pos, sizeof(g_teleport_to));
            g_teleport_frames = 5;
            if (g_resume_after_teleport) g_freecam = false;  // the view returns to the character from the next frame
        }
        Output(left, up, ahead, eye, pose, tracked, restarted);
        return g_matrix;  // the camera the character walks by is not touched
    }
    if (g_was_free) {  // back from free camera: look where the character looks
        g_was_free = false;
        g_align_until = tick + 500;
    }
    Output(left, up, ahead, eye, pose, tracked, restarted);
    memcpy(manager + 0x240, g_matrix, 48);  // the character walks where you look

    HideModel(actor);
    if (Get<uint8_t>(g_base + kSideView) == 1) {
        g_side_owner = actor;
        Set<uint8_t>(g_base + kSideView, 0);
    }
    return g_matrix;
}

bool GameActive() {
    DWORD owner = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &owner);
    return owner == GetCurrentProcessId();
}

LRESULT CALLBACK OnMouse(int code, WPARAM wparam, LPARAM lparam) {
  // while the panel is open, the mouse doesn't reach the game (it reads movement from the cursor position)
    if (code == HC_ACTION && g_panel_open && GameActive()
        && (wparam == WM_LBUTTONDOWN || wparam == WM_RBUTTONDOWN || wparam == WM_MBUTTONDOWN
            || wparam == WM_XBUTTONDOWN || wparam == WM_MOUSEWHEEL || wparam == WM_MOUSEMOVE))
        return 1;
    if (code == HC_ACTION && wparam == WM_MOUSEMOVE && g_active && GameActive()) {
        const auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lparam);
        POINT now;
        GetCursorPos(&now);
        InterlockedExchangeAdd(&g_mouse_x, info->pt.x - now.x);
        InterlockedExchangeAdd(&g_mouse_y, info->pt.y - now.y);
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

// cursor: with a headset the game window always gets an empty cursor, otherwise it behaves as usual
HWND g_window;
WNDPROC g_window_proc;
volatile bool g_closing, g_left;  // the game is closing; the mod has finished its cleanup

DWORD WINAPI ExitWatchdog(LPVOID) {
    Sleep(8000);
    TerminateProcess(GetCurrentProcess(), 0);  // the game is still running without a window: end it
    return 0;
}

LRESULT CALLBACK OnWindow(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_SETCURSOR && vrscreen::g_system && LOWORD(lparam) == HTCLIENT) {
        SetCursor(nullptr);
        return TRUE;
    }
    if (message == WM_DESTROY && !g_closing) {
        // leave SteamVR before the game starts exiting, otherwise the process can stay behind
        g_closing = true;
        g_unload = true;
        for (int i = 0; i < 300 && !g_left; ++i) Sleep(10);
        if (HANDLE thread = CreateThread(nullptr, 0, ExitWatchdog, nullptr, 0, nullptr)) CloseHandle(thread);
    }
    return CallWindowProcW(g_window_proc, window, message, wparam, lparam);
}

BOOL CALLBACK FindGameWindow(HWND window, LPARAM) {
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    RECT area{};
    GetClientRect(window, &area);
    if (owner != GetCurrentProcessId() || !IsWindowVisible(window) || area.right < 320) return TRUE;
    g_window = window;
    return FALSE;
}

void HookCursor() {
    EnumWindows(FindGameWindow, 0);
    if (g_window)
        g_window_proc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&OnWindow)));
}

void UnhookCursor() {
    if (g_window && g_window_proc)
        SetWindowLongPtrW(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_window_proc));
}

DWORD WINAPI ReadPad(DWORD index, XINPUT_STATE* state) {
    return vrpad::Merge(index, g_real_xinput(index, state), state);
}

// gamepad: the game gets the VR controllers too, and an idle state while the panel is open (XInput imports of the exe
// are replaced)
XInputFn g_game_xinput;
void** g_xinput_slot;

using CapabilitiesFn = DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);
CapabilitiesFn g_game_capabilities;
void** g_capabilities_slot;

DWORD WINAPI OnCapabilities(DWORD index, DWORD flags, XINPUT_CAPABILITIES* capabilities) {
    DWORD result = g_game_capabilities(index, flags, capabilities);
    XINPUT_STATE state{};
    if (result == ERROR_SUCCESS || vrpad::Merge(index, ERROR_DEVICE_NOT_CONNECTED, &state) != ERROR_SUCCESS) return result;
    *capabilities = XINPUT_CAPABILITIES{};
    capabilities->Type = XINPUT_DEVTYPE_GAMEPAD;
    capabilities->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
    capabilities->Gamepad = XINPUT_GAMEPAD{0xF3FF, 255, 255, -1, -1, -1, -1};
    return ERROR_SUCCESS;
}

DWORD WINAPI OnGameXInput(DWORD index, XINPUT_STATE* state) {
    DWORD result = vrpad::Merge(index, g_game_xinput(index, state), state);
    if (result != ERROR_SUCCESS) return result;
    if (g_panel_open) {
        state->Gamepad = XINPUT_GAMEPAD{};
    } else if (g_freecam && g_active && Get<uint32_t>(g_base + 0x435AF8C) == 0) {
        // free camera: sticks and triggers fly the camera (left stick click = faster), other buttons still reach the game
        state->Gamepad.wButtons &= ~XINPUT_GAMEPAD_LEFT_THUMB;
        state->Gamepad.sThumbLX = state->Gamepad.sThumbLY = 0;
        state->Gamepad.sThumbRX = state->Gamepad.sThumbRY = 0;
        state->Gamepad.bLeftTrigger = state->Gamepad.bRightTrigger = 0;
    }
    return result;
}

bool WriteSlot(void** slot, void* value) {
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    InterlockedExchangePointer(slot, value);
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

// replaces one XInput function the exe imports, by name or ordinal
void** HookImport(const char* wanted, int ordinal, void* replacement, void** original) {
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(g_base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(g_base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    auto* module = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(g_base + imports.VirtualAddress);
    for (; imports.VirtualAddress && module->Name; ++module) {
        const char* name = reinterpret_cast<const char*>(g_base + module->Name);
        if (_strnicmp(name, "xinput", 6) != 0 || !module->OriginalFirstThunk) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(g_base + module->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(g_base + module->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            bool match = IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)
                ? IMAGE_ORDINAL(names->u1.Ordinal) == static_cast<ULONGLONG>(ordinal)
                : !strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(g_base + names->u1.AddressOfData)->Name, wanted);
            if (!match) continue;
            void** slot = reinterpret_cast<void**>(&slots->u1.Function);
            *original = *slot;
            return WriteSlot(slot, replacement) ? slot : nullptr;
        }
    }
    return nullptr;
}

void HookGamepad() {
    g_xinput_slot = HookImport("XInputGetState", 2, reinterpret_cast<void*>(&OnGameXInput),
                               reinterpret_cast<void**>(&g_game_xinput));
    g_capabilities_slot = HookImport("XInputGetCapabilities", 4, reinterpret_cast<void*>(&OnCapabilities),
                                     reinterpret_cast<void**>(&g_game_capabilities));
    Log(g_xinput_slot ? "Gamepad is blocked while the panel is open" : "XInput import not found: gamepad is not blocked");
}

void UnhookGamepad() {
    if (g_xinput_slot) WriteSlot(g_xinput_slot, reinterpret_cast<void*>(g_game_xinput));
    if (g_capabilities_slot) WriteSlot(g_capabilities_slot, reinterpret_cast<void*>(g_game_capabilities));
    g_xinput_slot = g_capabilities_slot = nullptr;
}

// installs or removes the OnCamera call with all other threads suspended
bool PatchSuspended(uintptr_t at, const void* code, size_t size) {
    HANDLE threads[512];
    int count = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{sizeof(entry)};
    for (BOOL ok = Thread32First(snapshot, &entry); ok && count < 512; ok = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == GetCurrentThreadId()) continue;
        HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID);
        if (thread) { SuspendThread(thread); threads[count++] = thread; }
    }
    CloseHandle(snapshot);
    bool done = WriteCode(at, code, size);
    while (count) { ResumeThread(threads[--count]); CloseHandle(threads[count]); }
    return done;
}

bool PatchView(const void* code) { return PatchSuspended(kViewAt, code, sizeof(kViewOriginal)); }

void BuildViewPatch(uint8_t* code) {
    memset(code, 0x90, sizeof(kViewOriginal));
    uint8_t* p = code;
    auto add = [&p](const void* data, size_t size) { memcpy(p, data, size); p += size; };
    void* function = reinterpret_cast<void*>(&OnCamera);
    add("\x48\x8B\xCF", 3);           // mov rcx, rdi
    add("\x48\xB8", 2);               // mov rax, OnCamera
    add(&function, 8);
    add("\xFF\xD0\x48\x89\xC2", 5);   // call rax; mov rdx, rax
    add("\x48\x8D\x0D", 3);           // lea rcx, [render camera]
    int32_t offset = static_cast<int32_t>(g_base + kRenderCamera - (g_base + kViewAt + (p - code) + 4));
    add(&offset, 4);
}

float* AllocNear() {
    for (uintptr_t step = 1; step < 0x7000; ++step) {
        void* memory = VirtualAlloc(reinterpret_cast<void*>(g_base - step * 0x10000), 0x1000,
                                    MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (memory) return static_cast<float*>(memory);
    }
    return nullptr;
}

void MakeLoad(uint8_t* code, uint8_t modrm, uintptr_t at, const float* value) {  // movss xmm, [value]
    const uint8_t head[4] = {0xF3, 0x0F, 0x10, modrm};
    int32_t offset = static_cast<int32_t>(reinterpret_cast<uintptr_t>(value) - (g_base + at + 8));
    memcpy(code, head, 4);
    memcpy(code + 4, &offset, 4);
}

// ---- settings in vr_replicant.ini ----
float g_fov_flat = 0.9f;  // without a headset; in the headset the lenses decide

struct Option {
    const char* name;
    volatile float* number;
    volatile bool* flag;
    volatile int* integer;
    float fallback, low, high;
    const char* help;
    bool session;  // not saved between runs
};
Option Number(const char* n, volatile float* v, float d, float lo, float hi, const char* help) {
    return {n, v, nullptr, nullptr, d, lo, hi, help};
}
Option Flag(const char* n, volatile bool* v, bool d, const char* help) {
    return {n, nullptr, v, nullptr, d ? 1.0f : 0.0f, 0, 1, help};
}
Option Integer(const char* n, volatile int* v, int d, int hi, const char* help) {
    return {n, nullptr, nullptr, v, static_cast<float>(d), 0, static_cast<float>(hi), help};
}

Option Session(Option option) {
    option.session = true;
    return option;
}

const Option kOptions[] = {
    // main
    Flag("first_person", &g_enabled, false, "first-person view"),
    Session(Flag("free_camera", &g_freecam, false, "free camera (not saved)")),
    Flag("resume_after_teleport", &g_resume_after_teleport, true, "leave free camera after teleport"),
    Flag("hide_model", &g_hide_model, true, "hide character model"),
    Integer("vr_mode", &vrscreen::g_mode, vrscreen::kMono, vrscreen::kBothEyes,
            "VR mode: 0 mono, 1 3D with alternating eyes, 2 full 3D (both eyes every frame)"),
    Flag("lens_shape", &vrscreen::g_lens_shape, true, "shape the frame to the headset lenses: sharper"),
    Flag("depth_fix", &vrscreen::g_depth_fix, true, "alternating 3D: update both eyes every frame using depth"),
    Session(Flag("hud_layer", &vrscreen::g_hud_layer, true, "interface layer in the headset (on at every start)")),
    Number("hud_size", &vrscreen::g_hud_size, 1.0f, 0.5f, 2.0f, "size of the interface layer"),
    Flag("cutscene_look", &kCutsceneLook, true, "free look in cutscenes (VR)"),
    Flag("vr_controllers", &vrpad::g_enabled, true, "VR controllers work as a gamepad"),
    // VR
    Number("near_clip", &kNearClip, 0.03f, 0.005f, 0.5f, "near clip plane in headset, meters"),
    Number("brightness", &vrscreen::g_brightness, 0.8f, 0.3f, 1.0f, "headset screen brightness"),
    Flag("linear_color", &vrscreen::g_linear, false, "alternative color mode"),
    Number("screen_distance", &vrscreen::kDistance, 2.0f, 0.5f, 10.0f, "distance to headset screen, meters"),
    Number("menu_width", &vrscreen::kMenuDegrees, 65.0f, 30.0f, 120.0f, "menu screen width, degrees"),
    Number("head_reach", &kHeadReach, 0.2f, 0.0f, 2.0f, "how far head can lean sideways, meters"),
    Number("predict", &kPredict, 0.03f, 0.0f, 0.1f, "headset pose prediction, seconds"),
    Number("eye_distance", &kEyeDistance, 0.064f, 0.0f, 0.2f, "eye distance, meters"),
    Integer("frame_delay", &vrscreen::g_delay, 2, 2, "render delay in frames: 0, 1 or 2"),
    // camera view
    Number("fov_flat", &g_fov_flat, 0.9f, 0.2f, 2.0f, "field of view without headset"),
    Number("height", &g_height, 1.5f, 0.0f, 3.0f, "eye height above character, meters"),
    Number("forward", &g_forward, 0.0f, -1.0f, 1.0f, "camera forward offset, meters"),
    Number("ladder_back", &kLadderBack, 0.35f, 0.0f, 1.0f, "camera steps back on ladders, meters (0: off)"),
    Number("near_clip_flat", &kNearFlat, 0.05f, 0.005f, 0.5f, "near clip plane without headset, meters"),
    // sensitivity
    Number("sensitivity", &g_sensitivity, 1.0f, 0.2f, 4.0f, "mod look sensitivity, multiplies mouse and stick"),
    Number("mouse_multiplier", &g_mouse_mult, 1.0f, 0.1f, 8.0f, "mouse sensitivity multiplier"),
    Number("stick_multiplier", &g_stick_mult, 1.0f, 0.1f, 4.0f, "gamepad stick sensitivity multiplier"),
    Number("free_speed", &g_free_speed, 3.0f, 0.2f, 40.0f, "free camera speed, meters per second"),
};

wchar_t g_ini[MAX_PATH];

float Value(const Option& o) {
    if (o.number) return *o.number;
    if (o.flag) return *o.flag ? 1.0f : 0.0f;
    return static_cast<float>(*o.integer);
}

void Assign(const Option& o, float value) {
    value = roundf(value * 10000.0f) / 10000.0f;  // steps add up errors: 0 must not become 7e-09
    value = fmaxf(o.low, fminf(o.high, value));
    if (o.number) *o.number = value;
    else if (o.flag) *o.flag = value >= 0.5f;
    else *o.integer = static_cast<int>(value + 0.5f);
}

void Defaults() {
    for (const Option& o : kOptions) Assign(o, o.fallback);
}

ULONGLONG FileTime() {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(g_ini, GetFileExInfoStandard, &data)) return 0;
    return (static_cast<ULONGLONG>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
}

void SaveSettings() {
    FILE* file = _wfopen(g_ini, L"w");
    if (!file) return;
    fprintf(file, "# vr_replicant settings. Save the file and they apply at once.\n");
    fprintf(file, "# Reset: delete this file or use the in-game panel (` key).\n\n");
    for (const Option& o : kOptions)
        if (!o.session) fprintf(file, "# %s (default %g)\n%s = %g\n\n", o.help, o.fallback, o.name, Value(o));
    fclose(file);
}

void LoadSettings() {
    FILE* file = _wfopen(g_ini, L"r");
    if (!file) return;
    char line[256];
    while (fgets(line, sizeof(line), file)) {
        for (char* c = line; *c; ++c)
            if (*c == ',') *c = '.';  // a decimal comma works too
        char name[64];
        float value;
        if (line[0] == '#' || sscanf(line, " %63[a-z_] = %f", name, &value) != 2) continue;
        for (const Option& o : kOptions)
            if (!o.session && !strcmp(o.name, name)) Assign(o, value);
    }
    fclose(file);
}

// twice a second: pick up edits of the file, or save changes made in the game
void SyncSettings() {
    static ULONGLONG next, stamp;
    static float saved[sizeof(kOptions) / sizeof(kOptions[0])];
    ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 500;
    ULONGLONG current = FileTime();
    if (current == 0) {  // no file (first run or deleted): defaults
        Defaults();
        g_fov = g_fov_flat;
        SaveSettings();
    } else if (current != stamp) {
        LoadSettings();
        g_fov = g_fov_flat;
    } else {
        g_fov_flat = g_fov;
        bool changed = false;
        for (size_t i = 0; i < sizeof(saved) / sizeof(saved[0]); ++i) changed |= saved[i] != Value(kOptions[i]);
        if (!changed) return;
        SaveSettings();
    }
    stamp = FileTime();
    for (size_t i = 0; i < sizeof(saved) / sizeof(saved[0]); ++i) saved[i] = Value(kOptions[i]);
}

#include "vr_replicant_panel.h"

DWORD WINAPI Worker(LPVOID) {
    wchar_t folder[MAX_PATH], path[MAX_PATH];
    GetModuleFileNameW(g_self, folder, MAX_PATH);
    if (wchar_t* slash = wcsrchr(folder, L'\\')) slash[1] = 0;
    swprintf(path, MAX_PATH, L"%lsvr_replicant.log", folder);
    g_log_file = _wfopen(path, L"w");

    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    // Loaded by an ASI loader we start together with the game: its code is not unpacked yet and there is no window.
    // Wait for both (when injected into a running game this passes at once).
    uint8_t view[60], fov[8], near_clip[8], aspect[8];
    auto code_ready = [&] {
        return Read(g_base + kViewAt, view, 60) && !memcmp(view, kViewOriginal, 60);
    };
    for (int i = 0; i < 1800 && !code_ready(); ++i) Sleep(100);
    g_window = nullptr;
    EnumWindows(FindGameWindow, 0);
    if (!g_window) {
        for (int i = 0; i < 600 && !g_window; ++i) {
            Sleep(100);
            EnumWindows(FindGameWindow, 0);
        }
        Sleep(5000);  // let the game finish creating its renderer
    }
    bool matches = Read(g_base + kViewAt, view, 60) && !memcmp(view, kViewOriginal, 60)
                   && Read(g_base + kFovAt, fov, 8) && !memcmp(fov, kFovOriginal, 8)
                   && Read(g_base + kNearAt, near_clip, 8) && !memcmp(near_clip, kNearOriginal, 8)
                   && Read(g_base + kAspectAt, aspect, 8) && !memcmp(aspect, kAspectOriginal, 8);
    g_near_data = matches ? AllocNear() : nullptr;
    if (g_near_data) {
        MakeLoad(g_fov_patch, 0x05, kFovAt, &g_near_data[0]);    // xmm0
        MakeLoad(g_near_patch, 0x15, kNearAt, &g_near_data[1]);  // xmm2
        MakeLoad(g_aspect_patch, 0x1D, kAspectAt, &g_near_data[2]);  // xmm3
        vrscreen::g_menu = reinterpret_cast<const volatile uint32_t*>(g_base + 0x435AF8C);
        vrscreen::g_scene = reinterpret_cast<const volatile uint8_t*>(g_base + kEventRunning);
        vrscreen::Init(folder);
        if (!vrscreen::g_present_slot) vrscreen::HookPresent();  // without a headset the panel is still drawn into the frame
        swprintf(g_ini, MAX_PATH, L"%lsvr_replicant.ini", folder);
        SyncSettings();
        g_recenter = true;  // the center is taken from the first pose, even during a cutscene
        HMODULE pad = LoadLibraryW(L"xinput1_4.dll");
        if (pad) g_real_xinput = reinterpret_cast<XInputFn>(GetProcAddress(pad, "XInputGetState"));
        if (g_real_xinput) g_xinput = ReadPad;
        vrpad::Init(folder);
        uint8_t patch[60];
        BuildViewPatch(patch);
        if (PatchView(patch)) {
            Log("Ready");
            HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, OnMouse, g_self, 0);
            HookCursor();
            PanelInit();
            HookGamepad();
            while (!g_unload) {
                MSG message;
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {}
                vrpad::Poll(g_panel_open, g_freecam);
                PanelUpdate();
                vrscreen::g_direct_brightness = vrscreen::g_brightness;
              // the window only asks for a cursor on mouse movement, and the game shows one with a gamepad too
                static ULONGLONG cursor_checked;
                if (vrscreen::g_system && g_window && GetTickCount64() - cursor_checked > 100) {
                    cursor_checked = GetTickCount64();
                    PostMessageW(g_window, WM_SETCURSOR, reinterpret_cast<WPARAM>(g_window),
                                 MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
                }
                SyncSettings();
                Sleep(2);
            }
            g_quit = true;
            Sleep(200);  // let the game restore everything from its own thread
            UnhookWindowsHookEx(hook);
            PanelShutdown();
            UnhookGamepad();
            UnhookCursor();
            PatchView(kViewOriginal);
            vrscreen::Shutdown();
            Sleep(200);
            Deactivate();
            Log("Unloaded");
        }
    } else {
        Log("Game code does not match (other version or a Python script is running), nothing changed");
    }
    if (g_log_file) fclose(g_log_file);
    g_left = true;
    if (g_closing) ExitThread(0);  // the window thread may still be inside this DLL: don't unload it
  // openvr_api.dll stays loaded until the game exits
    FreeLibraryAndExitThread(g_self, 0);
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = module;
        DisableThreadLibraryCalls(module);
        if (HANDLE thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr)) CloseHandle(thread);
    }
    return TRUE;
}
