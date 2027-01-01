// VR controllers as a gamepad: SteamVR reports them as named actions, which are merged into what XInput returns.
// The default buttons can be changed in SteamVR's controller bindings.
#pragma once
#include <string>

namespace vrpad {

volatile bool g_enabled = true;  // setting

enum { kLeftStick, kRightStick, kLeftTrigger, kRightTrigger, kLeftGrip, kRightGrip, kA, kB, kX, kY, kLeftClick,
       kRightClick, kMenu, kCount };
struct Action { const char* name; const char* type; };
const Action kActions[kCount] = {
    {"left_stick", "vector2"}, {"right_stick", "vector2"}, {"left_trigger", "vector1"}, {"right_trigger", "vector1"},
    {"left_grip", "boolean"},  {"right_grip", "boolean"},  {"a", "boolean"},            {"b", "boolean"},
    {"x", "boolean"},          {"y", "boolean"},           {"left_click", "boolean"},   {"right_click", "boolean"},
    {"menu", "boolean"}};

vr::IVRInput* g_input;
vr::VRActionSetHandle_t g_set;
vr::VRActionHandle_t g_handles[kCount];
SRWLOCK g_lock = SRWLOCK_INIT;
XINPUT_GAMEPAD g_pad;
bool g_present;       // controllers are on and in use
DWORD g_packet;

std::string Source(const char* hand, const char* input, const char* mode, const char* from, const char* action) {
    return std::string("{\"path\":\"/user/hand/") + hand + "/input/" + input + "\",\"mode\":\"" + mode
           + "\",\"inputs\":{\"" + from + "\":{\"output\":\"/actions/game/in/" + action + "\"}}}";
}

// bindings for Quest (and other Touch-like) and Index controllers
std::string Bindings(const char* type, const char* stick, bool index) {
    std::string out = std::string("{\"controller_type\":\"") + type + "\",\"name\":\"VR Replicant\",\"bindings\":"
                      "{\"/actions/game\":{\"sources\":[";
    for (const char* hand : {"left", "right"}) {
        const bool left = hand[0] == 'l';
        out += std::string("{\"path\":\"/user/hand/") + hand + "/input/" + stick
               + "\",\"mode\":\"joystick\",\"inputs\":{\"position\":{\"output\":\"/actions/game/in/"
               + (left ? "left_stick" : "right_stick") + "\"},\"click\":{\"output\":\"/actions/game/in/"
               + (left ? "left_click" : "right_click") + "\"}}},";
        out += Source(hand, "trigger", "trigger", "pull", left ? "left_trigger" : "right_trigger") + ",";
        out += Source(hand, "grip", "button", "click", left ? "left_grip" : "right_grip") + ",";
    }
    out += Source("right", "a", "button", "click", "a") + "," + Source("right", "b", "button", "click", "b") + ",";
    out += Source("left", index ? "a" : "x", "button", "click", "x") + ",";
    out += Source("left", index ? "b" : "y", "button", "click", "y") + ",";
    out += Source("left", index ? "trackpad" : "application_menu", "button", "click", "menu");
    return out + "]}}}";
}

// Vive wands and Windows Mixed Reality: no face buttons, so A, B, X and Y are the four sides of the right trackpad
// pressed down. Vive has no sticks either: the trackpads are the sticks by touch, and R3 is the right menu button.
std::string TrackpadBindings(const char* type, bool sticks) {
    const std::string left = "{\"path\":\"/user/hand/left/input/", right = "{\"path\":\"/user/hand/right/input/";
    auto to = [](const char* from, const char* action) {
        return std::string("\"") + from + "\":{\"output\":\"/actions/game/in/" + action + "\"}";
    };
    std::string out = std::string("{\"controller_type\":\"") + type + "\",\"name\":\"VR Replicant\",\"bindings\":"
                      "{\"/actions/game\":{\"sources\":[";
    if (sticks) {
        out += left + "joystick\",\"mode\":\"joystick\",\"inputs\":{" + to("position", "left_stick") + ","
               + to("click", "left_click") + "}},";
        out += right + "joystick\",\"mode\":\"joystick\",\"inputs\":{" + to("position", "right_stick") + ","
               + to("click", "right_click") + "}},";
    } else {
        out += left + "trackpad\",\"mode\":\"trackpad\",\"inputs\":{" + to("position", "left_stick") + ","
               + to("click", "left_click") + "}},";
        out += right + "trackpad\",\"mode\":\"trackpad\",\"inputs\":{" + to("position", "right_stick") + "}},";
        out += Source("right", "application_menu", "button", "click", "right_click") + ",";
    }
    out += right + "trackpad\",\"mode\":\"dpad\",\"parameters\":{\"sub_mode\":\"click\"},\"inputs\":{" + to("south", "a")
           + "," + to("east", "b") + "," + to("west", "x") + "," + to("north", "y") + "}},";
    for (const char* hand : {"left", "right"}) {
        const bool first = hand[0] == 'l';
        out += Source(hand, "trigger", "trigger", "pull", first ? "left_trigger" : "right_trigger") + ",";
        out += Source(hand, "grip", "button", "click", first ? "left_grip" : "right_grip") + ",";
    }
    out += Source("left", "application_menu", "button", "click", "menu");
    return out + "]}}}";
}

bool Save(const std::wstring& path, const std::string& text) {
    FILE* file = _wfopen(path.c_str(), L"wb");
    if (!file) return false;
    fwrite(text.data(), 1, text.size(), file);
    fclose(file);
    return true;
}

void Init(const wchar_t* folder) {
    HMODULE dll = GetModuleHandleW(L"openvr_api.dll");
    if (!dll || !vrscreen::g_system) return;
    using InterfaceFn = void*(__cdecl*)(const char*, vr::EVRInitError*);
    auto get = reinterpret_cast<InterfaceFn>(GetProcAddress(dll, "VR_GetGenericInterface"));
    vr::EVRInitError error = vr::VRInitError_None;
    auto* input = get ? static_cast<vr::IVRInput*>(get(vr::IVRInput_Version, &error)) : nullptr;
    if (!input || error) { Log("VR controllers: SteamVR input is not available"); return; }

    std::string manifest = "{\"default_bindings\":["
        "{\"controller_type\":\"oculus_touch\",\"binding_url\":\"vr_replicant_touch.json\"},"
        "{\"controller_type\":\"knuckles\",\"binding_url\":\"vr_replicant_index.json\"},"
        "{\"controller_type\":\"vive_controller\",\"binding_url\":\"vr_replicant_vive.json\"},"
        "{\"controller_type\":\"holographic_controller\",\"binding_url\":\"vr_replicant_wmr.json\"}],"
        "\"action_sets\":[{\"name\":\"/actions/game\",\"usage\":\"leftright\"}],\"actions\":[";
    for (int i = 0; i < kCount; ++i)
        manifest += std::string(i ? "," : "") + "{\"name\":\"/actions/game/in/" + kActions[i].name + "\",\"type\":\""
                    + kActions[i].type + "\"}";
    manifest += "]}";
    const std::wstring base = folder;
    char path[MAX_PATH * 3];
    if (!Save(base + L"vr_replicant_actions.json", manifest)
        || !Save(base + L"vr_replicant_touch.json", Bindings("oculus_touch", "joystick", false))
        || !Save(base + L"vr_replicant_index.json", Bindings("knuckles", "thumbstick", true))
        || !Save(base + L"vr_replicant_vive.json", TrackpadBindings("vive_controller", false))
        || !Save(base + L"vr_replicant_wmr.json", TrackpadBindings("holographic_controller", true))
        || !WideCharToMultiByte(CP_UTF8, 0, (base + L"vr_replicant_actions.json").c_str(), -1, path, sizeof(path),
                                nullptr, nullptr)) {
        Log("VR controllers: cannot write the binding files");
        return;
    }
    if (input->SetActionManifestPath(path) != vr::VRInputError_None) {
        Log("VR controllers: SteamVR refused the action list");
        return;
    }
    input->GetActionSetHandle("/actions/game", &g_set);
    for (int i = 0; i < kCount; ++i) {
        char name[64];
        snprintf(name, sizeof(name), "/actions/game/in/%s", kActions[i].name);
        input->GetActionHandle(name, &g_handles[i]);
    }
    g_input = input;
    Log("VR controllers ready");
}

SHORT Axis(float value) { return static_cast<SHORT>(fmaxf(-1.0f, fminf(1.0f, value)) * 32767.0f); }

// called by the mod's thread; panel_open: the left stick then moves through the settings
void Poll(bool panel_open, bool free_camera) {
    if (!g_input) return;
    vr::VRActiveActionSet_t active{};
    active.ulActionSet = g_set;
    XINPUT_GAMEPAD pad{};
    bool present = false;
    if (g_enabled && g_input->UpdateActionState(&active, sizeof(active), 1) == vr::VRInputError_None) {
        bool down[kCount] = {};
        float x[4] = {}, y[4] = {};
        for (int i = 0; i < kCount; ++i) {
            if (i <= kRightTrigger) {
                vr::InputAnalogActionData_t data{};
                if (g_input->GetAnalogActionData(g_handles[i], &data, sizeof(data), vr::k_ulInvalidInputValueHandle)
                        == vr::VRInputError_None && data.bActive) {
                    x[i] = data.x;
                    y[i] = data.y;
                    present = true;
                }
            } else {
                vr::InputDigitalActionData_t data{};
                if (g_input->GetDigitalActionData(g_handles[i], &data, sizeof(data), vr::k_ulInvalidInputValueHandle)
                        == vr::VRInputError_None && data.bActive) {
                    down[i] = data.bState;
                    present = true;
                }
            }
        }
        const WORD bits[kCount] = {0, 0, 0, 0, XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER,
                                   XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
                                   XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB, 0};
        for (int i = 0; i < kCount; ++i)
            if (down[i]) pad.wButtons |= bits[i];
        pad.sThumbLX = Axis(x[kLeftStick]);
        pad.sThumbLY = Axis(y[kLeftStick]);
        pad.sThumbRX = Axis(x[kRightStick]);
        pad.sThumbRY = Axis(y[kRightStick]);
        pad.bLeftTrigger = static_cast<BYTE>(x[kLeftTrigger] * 255.0f);
        pad.bRightTrigger = static_cast<BYTE>(x[kRightTrigger] * 255.0f);

        // controllers have no D-pad: the right stick with the left one pressed down, or the left stick in the settings
        const int from = panel_open ? kLeftStick : down[kLeftClick] && !free_camera ? kRightStick : -1;
        if (from >= 0 && (fabsf(x[from]) > 0.5f || fabsf(y[from]) > 0.5f)) {
            if (fabsf(y[from]) >= fabsf(x[from])) pad.wButtons |= y[from] > 0 ? XINPUT_GAMEPAD_DPAD_UP : XINPUT_GAMEPAD_DPAD_DOWN;
            else pad.wButtons |= x[from] > 0 ? XINPUT_GAMEPAD_DPAD_RIGHT : XINPUT_GAMEPAD_DPAD_LEFT;
            if (from == kRightStick) {
                pad.wButtons &= ~XINPUT_GAMEPAD_LEFT_THUMB;
                pad.sThumbRX = pad.sThumbRY = 0;
            }
        }

        // one menu button for two: a tap is Start, holding it is Back
        static ULONGLONG since, start_until;
        const ULONGLONG now = GetTickCount64();
        if (down[kMenu]) {
            if (!since) since = now;
            if (now - since >= 600) pad.wButtons |= XINPUT_GAMEPAD_BACK;
        } else {
            if (since && now - since < 600) start_until = now + 120;
            since = 0;
        }
        if (now < start_until) pad.wButtons |= XINPUT_GAMEPAD_START;
    }
    AcquireSRWLockExclusive(&g_lock);
    if (memcmp(&pad, &g_pad, sizeof(pad)) != 0) ++g_packet;
    g_pad = pad;
    g_present = present;
    ReleaseSRWLockExclusive(&g_lock);
}

// adds the controllers to the first gamepad, which then exists even without a real one
DWORD Merge(DWORD index, DWORD result, XINPUT_STATE* state) {
    if (index != 0) return result;
    AcquireSRWLockShared(&g_lock);
    const XINPUT_GAMEPAD pad = g_pad;
    const bool present = g_present;
    const DWORD packet = g_packet;
    ReleaseSRWLockShared(&g_lock);
    if (!present) return result;
    if (result != ERROR_SUCCESS) *state = XINPUT_STATE{};
    state->dwPacketNumber += packet;
    XINPUT_GAMEPAD& out = state->Gamepad;
    out.wButtons |= pad.wButtons;
    auto stronger = [](SHORT& x, SHORT& y, SHORT other_x, SHORT other_y) {
        if (static_cast<double>(other_x) * other_x + static_cast<double>(other_y) * other_y
            > static_cast<double>(x) * x + static_cast<double>(y) * y) { x = other_x; y = other_y; }
    };
    stronger(out.sThumbLX, out.sThumbLY, pad.sThumbLX, pad.sThumbLY);
    stronger(out.sThumbRX, out.sThumbRY, pad.sThumbRX, pad.sThumbRY);
    if (pad.bLeftTrigger > out.bLeftTrigger) out.bLeftTrigger = pad.bLeftTrigger;
    if (pad.bRightTrigger > out.bRightTrigger) out.bRightTrigger = pad.bRightTrigger;
    return ERROR_SUCCESS;
}

}  // namespace vrpad
