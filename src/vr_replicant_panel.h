// Settings panel over the game. Included inside vr_replicant.cpp after the list of settings.
// Tilde (`) or hold the right stick: open/close. Arrows or D-pad: select and change.
#pragma once
#pragma comment(lib, "gdi32.lib")

// panel item: section header, setting (by name from kOptions) or action
enum Command { kNone, kRecenter, kMeasure, kReset, kUnload, kClose, kTeleport };
struct Item { const wchar_t* label; const char* option; float step; Command command; };
const Item kItems[] = {
    {L"MAIN", nullptr, 0, kNone},
    {L"First-person view", "first_person", 1, kNone},
    {L"Interface layer (VR)", "hud_layer", 1, kNone},
    {L"Free camera", "free_camera", 1, kNone},
    {L"Teleport character to camera", nullptr, 0, kTeleport},
    {L"Resume game after teleport", "resume_after_teleport", 1, kNone},
    {L"Hide character model", "hide_model", 1, kNone},
    {L"Frame shaped to lenses (VR)", "lens_shape", 1, kNone},
    {L"VR mode", "vr_mode", 1, kNone},
    {L"Depth fix (3D alternating)", "depth_fix", 1, kNone},
    {L"Interface size", "hud_size", 0.1f, kNone},
    {L"Free look in cutscenes (VR)", "cutscene_look", 1, kNone},
    {L"VR controllers", "vr_controllers", 1, kNone},
    {L"Recenter view (VR)", nullptr, 0, kRecenter},
    {L"Re-measure my height (VR)", nullptr, 0, kMeasure},
    {L"VR SETTINGS", nullptr, 0, kNone},
    {L"Near clip, m", "near_clip", 0.005f, kNone},
    {L"Screen brightness", "brightness", 0.05f, kNone},
    {L"Alternative color mode", "linear_color", 1, kNone},
    {L"Screen distance, m", "screen_distance", 0.25f, kNone},
    {L"Menu width, degrees", "menu_width", 5, kNone},
    {L"Head lean limit, m", "head_reach", 0.05f, kNone},
    {L"Pose prediction, s", "predict", 0.005f, kNone},
    {L"Eye distance, m", "eye_distance", 0.004f, kNone},
    {L"Stereo frame delay", "frame_delay", 1, kNone},
    {L"CAMERA VIEW SETTINGS", nullptr, 0, kNone},
    {L"Field of view (flat screen)", "fov_flat", 0.05f, kNone},
    {L"Camera height, m", "height", 0.05f, kNone},
    {L"Forward offset, m", "forward", 0.05f, kNone},
    {L"Ladders: camera back, m", "ladder_back", 0.05f, kNone},
    {L"Near clip, m (flat screen)", "near_clip_flat", 0.01f, kNone},
    {L"SENSITIVITY SETTINGS", nullptr, 0, kNone},
    {L"Look sensitivity (mod multiplier)", "sensitivity", 0.1f, kNone},
    {L"Mouse (multiplier)", "mouse_multiplier", 0.1f, kNone},
    {L"Gamepad stick (multiplier)", "stick_multiplier", 0.1f, kNone},
    {L"Free camera speed, m/s", "free_speed", 0.5f, kNone},
    {L"OTHER", nullptr, 0, kNone},
    {L"Reset all to defaults", nullptr, 0, kReset},
    {L"Unload mod", nullptr, 0, kUnload},
    {L"Close", nullptr, 0, kClose},
};
constexpr int kItemCount = static_cast<int>(sizeof(kItems) / sizeof(kItems[0]));
constexpr int kVisible = 21;  // lines on screen, the rest of the list scrolls
constexpr int kWidth = 760, kLine = 28, kHeight = kLine * (kVisible + 1) + 44;  // extra space for the credit

bool IsHeader(const Item& item) { return !item.option && item.command == kNone; }

const Option* Find(const char* name) {
    for (const Option& option : kOptions)
        if (!strcmp(option.name, name)) return &option;
    return nullptr;
}

enum Action : LONG { kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kEnter = 16 };
volatile LONG g_actions;
int g_row = 1, g_top;
HDC g_dc;
HBITMAP g_bitmap;
HFONT g_font, g_title_font, g_section_font;
uint32_t* g_pixels;
HHOOK g_keys;

LRESULT CALLBACK OnKey(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && g_panel_open && (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN) && GameActive()) {
        LONG action = 0;
        switch (reinterpret_cast<KBDLLHOOKSTRUCT*>(lparam)->vkCode) {
            case VK_UP: action = kUp; break;
            case VK_DOWN: action = kDown; break;
            case VK_LEFT: action = kLeft; break;
            case VK_RIGHT: action = kRight; break;
            case VK_RETURN: action = kEnter; break;
        }
        if (action) {
            InterlockedOr(&g_actions, action);
            return 1;  // while the panel is open these keys don't reach the game
        }
    }
    if (code == HC_ACTION && g_panel_open && (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN) && GameActive()) {
        const auto* info = reinterpret_cast<KBDLLHOOKSTRUCT*>(lparam);
        DWORD vk = info->vkCode;
      // system shortcuts and tilde are left alone
        bool keep = vk == VK_OEM_3 || (info->flags & LLKHF_ALTDOWN) || vk == VK_LMENU || vk == VK_RMENU
                    || vk == VK_LWIN || vk == VK_RWIN || (vk >= VK_F1 && vk <= VK_F24);
        if (!keep) return 1;
    }
    if (code == HC_ACTION) {
        LONG bit = 0;
        switch (reinterpret_cast<KBDLLHOOKSTRUCT*>(lparam)->vkCode) {
            case 'W': bit = kW; break;
            case 'A': bit = kA; break;
            case 'S': bit = kS; break;
            case 'D': bit = kD; break;
            case VK_SPACE: bit = kRise; break;
            case VK_LCONTROL: bit = kSink; break;
            case VK_LSHIFT: bit = kFast; break;
        }
        if (bit) {
            if (wparam == WM_KEYUP || wparam == WM_SYSKEYUP) {
                InterlockedAnd(&g_free_keys, ~bit);  // releases always reach the game
            } else if (g_freecam && g_active && !g_panel_open && GameActive()
                       && Get<uint32_t>(g_base + 0x435AF8C) == 0) {
                InterlockedOr(&g_free_keys, bit);
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

void PanelInit() {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = kWidth;
    info.bmiHeader.biHeight = -kHeight;  // top-down rows
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    g_dc = CreateCompatibleDC(nullptr);
    g_bitmap = CreateDIBSection(g_dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&g_pixels), nullptr, 0);
    SelectObject(g_dc, g_bitmap);
    g_font = CreateFontW(-22, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    g_title_font = CreateFontW(-28, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    g_section_font = CreateFontW(-17, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    SelectObject(g_dc, g_font);
    SetBkMode(g_dc, TRANSPARENT);

    g_keys = SetWindowsHookExW(WH_KEYBOARD_LL, OnKey, g_self, 0);
    vrscreen::g_panel_pixels = g_pixels;
    vrscreen::g_panel_width = kWidth;
    vrscreen::g_panel_height = kHeight;
    Log(g_pixels ? "Panel ready: tilde (`) or hold the right stick" : "Could not create the panel");
}

void Text(int x, int row, const wchar_t* text, COLORREF color) {
    SetTextColor(g_dc, color);
    TextOutW(g_dc, x, row * kLine + 6, text, static_cast<int>(wcslen(text)));
}

void Bar(int left, int top, int right, int bottom, COLORREF color) {
    RECT area{left, top, right, bottom};
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(g_dc, &area, brush);
    DeleteObject(brush);
}

void Draw() {
  // scrolling: keep the selected row visible, and the section header above its first row
    if (g_row - 1 < g_top) g_top = g_row - 1;
    if (g_row >= g_top + kVisible) g_top = g_row - kVisible + 1;
    if (g_top < 0) g_top = 0;
    Bar(0, 0, kWidth, kHeight, RGB(24, 24, 28));
    SelectObject(g_dc, g_title_font);
    SetTextColor(g_dc, RGB(220, 200, 140));
    TextOutW(g_dc, 20, 0, L"VR Replicant", 12);
    SelectObject(g_dc, g_font);
    for (int line = 1; line <= kVisible && g_top + line - 1 < kItemCount; ++line) {
        int index = g_top + line - 1;
        const Item& item = kItems[index];
        if (IsHeader(item)) {
            Bar(20, line * kLine + 10, 710, line * kLine + 12, RGB(160, 160, 170));  // line between sections
            SelectObject(g_dc, g_section_font);
            SetTextColor(g_dc, RGB(130, 180, 230));  // lower than a normal row so the line doesn't cross the letters
            TextOutW(g_dc, 20, line * kLine + 13, item.label, static_cast<int>(wcslen(item.label)));
            SelectObject(g_dc, g_font);
            continue;
        }
        if (index == g_row) Bar(0, line * kLine + 9, 730, (line + 1) * kLine + 9, RGB(70, 66, 50));
        COLORREF color = item.command == kReset || item.command == kUnload ? RGB(255, 170, 150) : RGB(235, 235, 235);
        if (item.command == kTeleport && !g_freecam) color = RGB(120, 120, 125);  // free camera only
        Text(40, line, item.label, color);
        if (!item.option) continue;
        const Option* option = Find(item.option);
        if (!option) continue;
        wchar_t value[32];
        static const wchar_t* const kModes[] = {L"Mono", L"3D alternating", L"3D full"};
        if (option->flag) swprintf(value, 32, L"%ls", *option->flag ? L"On" : L"Off");
        else if (option->integer == &vrscreen::g_mode) swprintf(value, 32, L"%ls", kModes[vrscreen::g_mode]);
        else {
            char number[32];
            snprintf(number, sizeof(number), "%.5g", Value(*option));
            MultiByteToWideChar(CP_UTF8, 0, number, -1, value, 32);
        }
        Text(560, line, value, index == g_row ? RGB(255, 230, 150) : RGB(235, 235, 235));
    }
  // scroll bar: the thumb shows which part of the list is on screen
    const int top = kLine + 3, height = kLine * kVisible;
    Bar(738, top, 746, top + height, RGB(55, 55, 62));
    Bar(738, top + height * g_top / kItemCount, 746, top + height * (g_top + kVisible) / kItemCount,
        RGB(200, 190, 150));
    const COLORREF gold = RGB(220, 200, 140);  // panel frame
    const wchar_t* credit = L"Mod by S_K_DRILLIO, 2027";
    SelectObject(g_dc, g_section_font);
    SetTextColor(g_dc, gold);
    SetTextAlign(g_dc, TA_RIGHT | TA_TOP);
    TextOutW(g_dc, kWidth - 16, kHeight - 25, credit, static_cast<int>(wcslen(credit)));
    SetTextAlign(g_dc, TA_LEFT | TA_TOP);
    SelectObject(g_dc, g_font);
    Bar(0, 0, kWidth, 3, gold);
    Bar(0, kHeight - 3, kWidth, kHeight, gold);
    Bar(0, 0, 3, kHeight, gold);
    Bar(kWidth - 3, 0, kWidth, kHeight, gold);
    GdiFlush();
}

// the game keeps a held key pressed until it sees the release, so send one for every key held right now
void ReleaseKeys() {
    if (!GameActive()) return;
    for (int vk = 0x08; vk <= 0xFE; ++vk) {
        bool skip = vk == VK_OEM_3 || vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LMENU
                    || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN || (vk >= VK_F1 && vk <= VK_F24);
        if (skip || !Down(vk)) continue;
        INPUT input{};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = static_cast<WORD>(vk);
        input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
        input.ki.dwFlags = KEYEVENTF_KEYUP;
        if (vk >= VK_PRIOR && vk <= VK_DOWN) input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        SendInput(1, &input, sizeof(input));
    }
}

void PanelShow(bool open) {
    g_panel_open = open;
    if (open) ReleaseKeys();
    InterlockedExchange(&g_actions, 0);
    InterlockedExchange(&g_free_keys, 0);
    if (!open) vrscreen::g_panel_visible = false;
}

void Change(int direction) {
    const Item& item = kItems[g_row];
    const Option* option = item.option ? Find(item.option) : nullptr;
    if (!option) return;
    if (option->flag) *option->flag = !*option->flag;
    else if (option->integer == &vrscreen::g_mode) vrscreen::g_mode = (vrscreen::g_mode + direction + 3) % 3;  // in a circle
    else Assign(*option, Value(*option) + direction * item.step);
    g_fov = g_fov_flat;
    if (!g_freecam) InterlockedExchange(&g_free_keys, 0);
}

void Move(int direction) {
    do g_row = (g_row + direction + kItemCount) % kItemCount;
    while (IsHeader(kItems[g_row]));
}

void Confirm() {
    switch (kItems[g_row].command) {
        case kTeleport:
            if (g_freecam && g_was_free) { g_teleport = true; PanelShow(false); }
            break;
        case kRecenter: g_recenter = true; vrscreen::g_placed_idle = false; break;
        case kMeasure: g_reheight = true; break;
        case kReset: Defaults(); g_fov = g_fov_flat; break;
        case kUnload: PanelShow(false); g_unload = true; break;

        case kClose: PanelShow(false); break;
        default: {
            const Option* option = kItems[g_row].option ? Find(kItems[g_row].option) : nullptr;
            if (option && (option->flag || option->integer == &vrscreen::g_mode)) Change(1);
            // the interface layer starts as soon as the game is on screen again
            if (option && option->flag == &vrscreen::g_hud_layer && vrscreen::g_hud_layer) PanelShow(false);
        }
    }
}

// called by the worker thread on every iteration
void PanelUpdate() {
    static bool was_toggle, was_open;
    static WORD was_buttons;
    static ULONGLONG next_draw;
    WORD buttons = 0;
    for (DWORD index = 0; g_xinput && index < 4; ++index) {
        XINPUT_STATE state{};
        if (g_xinput(index, &state) == ERROR_SUCCESS) buttons |= state.Gamepad.wButtons;
    }
    if (!GameActive()) buttons = 0;
    WORD fresh = static_cast<WORD>(buttons & ~was_buttons);
    was_buttons = buttons;

    // keyboard: tilde; gamepad: hold the right stick (a short click still belongs to the game)
    static ULONGLONG held_since;
    static bool long_done;
    bool long_press = false;
    if (buttons & XINPUT_GAMEPAD_RIGHT_THUMB) {
        if (!held_since) held_since = GetTickCount64();
        if (!long_done && GetTickCount64() - held_since >= 600) long_press = long_done = true;
    } else {
        held_since = 0;
        long_done = false;
    }
    bool toggle = GameActive() && Down(VK_OEM_3);
    if ((toggle && !was_toggle) || long_press) PanelShow(!g_panel_open);
    was_toggle = toggle;

    bool dirty = false;
    if (g_panel_open) {
        LONG actions = InterlockedExchange(&g_actions, 0);
        if (fresh & XINPUT_GAMEPAD_DPAD_UP) actions |= kUp;
        if (fresh & XINPUT_GAMEPAD_DPAD_DOWN) actions |= kDown;
        if (fresh & XINPUT_GAMEPAD_DPAD_LEFT) actions |= kLeft;
        if (fresh & XINPUT_GAMEPAD_DPAD_RIGHT) actions |= kRight;
        if (fresh & XINPUT_GAMEPAD_A) actions |= kEnter;
        if (actions & kUp) Move(-1);
        if (actions & kDown) Move(1);
        if (actions & kLeft) Change(-1);
        if (actions & kRight) Change(1);
        if (actions & kEnter) Confirm();
        dirty = actions != 0;
    }
    bool opened = g_panel_open && !was_open;
    was_open = g_panel_open;
    if (!g_panel_open) return;

    ULONGLONG now = GetTickCount64();
    if (!opened && !dirty && now < next_draw) return;
    next_draw = now + 300;  // values may have been changed elsewhere
    Draw();
    InterlockedIncrement(&vrscreen::g_panel_version);
    vrscreen::g_panel_visible = true;
}

void PanelShutdown() {
    PanelShow(false);
    if (g_keys) UnhookWindowsHookEx(g_keys);
    Sleep(100);  // the render thread might still be copying the panel
    DeleteDC(g_dc);
    DeleteObject(g_bitmap);
    DeleteObject(g_font);
    DeleteObject(g_title_font);
    DeleteObject(g_section_font);
}
