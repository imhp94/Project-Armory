// Guided Hunt - a ReShade add-on with five live overlays for theHunter: Call of the Wild
//  1. Rangefinder           range + Drop / Time / Energy (toggleable)
//  2. Shot prediction       where the shot will land (green dot, latch key)
//  3. Animal silhouette     heart / lungs (/ brain for crocodilians) outlines
//  4. Hit readback          what the game itself registered for your hit
//  5. Scope zoom indicator  current scope magnification (e.g. X8)
//
// Everything is configured in the "Guided Hunt" tab of the ReShade overlay and stored
// in GuidedHunt.ini next to the add-on. Key bindings accept keyboard keys and
// controller buttons.
#define ImTextureID ImU64
#include <imgui.h>
#include <reshade.hpp>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <windows.h>
#include <xinput.h>
#include "organ_table.h"
#include "organ_binds_extra.h"
#include "organ_mesh_skin.h"
#include "organ_props.h"
#include "organ_names.h"
#include "organ_vital.h"
#include "organ_brain.h"
#include "ballistics_tables.h"

static uintptr_t g_base = 0;
static char      g_dir[MAX_PATH] = "";
static FILE     *g_log = nullptr;

static void logf_(const char *fmt, ...)
{
    if (!g_log) {
        char p[MAX_PATH + 32];
        snprintf(p, sizeof(p), "%sGuidedHunt.log", g_dir);
        g_log = fopen(p, "a");
    }
    if (!g_log) return;
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(g_log, "%02u:%02u:%02u.%03u ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap; va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

static bool try_read(uintptr_t addr, void *buf, size_t n)
{
    if (!addr || addr < 0x10000) return false;
    __try { memcpy(buf, (const void *)addr, n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static uint64_t rd64(uintptr_t a) { uint64_t v = 0; try_read(a, &v, 8); return v; }
static uint32_t rd32(uintptr_t a) { uint32_t v = 0; try_read(a, &v, 4); return v; }
static uint8_t  rd8 (uintptr_t a) { uint8_t  v = 0; try_read(a, &v, 1); return v; }
static uint16_t rd16(uintptr_t a) { uint16_t v = 0; try_read(a, &v, 2); return v; }
static bool rdstr(uintptr_t a, char *out, int n)
{
    if (n < 1 || !a) return false;
    if (!try_read(a, out, (size_t)n)) return false;
    out[n - 1] = 0;
    return true;
}

static uint32_t rotl32(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }
static uint32_t hashlittle(const char *s)
{
    const uint8_t *k = (const uint8_t *)s;
    size_t L = strlen(s);
    uint32_t a, b, c;
    a = b = c = 0xdeadbeefu + (uint32_t)L;
    while (L > 12) {
        a += (uint32_t)k[0] | ((uint32_t)k[1] << 8) | ((uint32_t)k[2] << 16) | ((uint32_t)k[3] << 24);
        b += (uint32_t)k[4] | ((uint32_t)k[5] << 8) | ((uint32_t)k[6] << 16) | ((uint32_t)k[7] << 24);
        c += (uint32_t)k[8] | ((uint32_t)k[9] << 8) | ((uint32_t)k[10] << 16) | ((uint32_t)k[11] << 24);
        a -= c; a ^= rotl32(c, 4);  c += b;
        b -= a; b ^= rotl32(a, 6);  a += c;
        c -= b; c ^= rotl32(b, 8);  b += a;
        a -= c; a ^= rotl32(c, 16); c += b;
        b -= a; b ^= rotl32(a, 19); a += c;
        c -= b; c ^= rotl32(b, 4);  b += a;
        k += 12; L -= 12;
    }
    if (L == 12) c += (uint32_t)k[11] << 24;
    if (L >= 11) c += (uint32_t)k[10] << 16;
    if (L >= 10) c += (uint32_t)k[9] << 8;
    if (L >= 9)  c += k[8];
    if (L >= 8)  b += (uint32_t)k[7] << 24;
    if (L >= 7)  b += (uint32_t)k[6] << 16;
    if (L >= 6)  b += (uint32_t)k[5] << 8;
    if (L >= 5)  b += k[4];
    if (L >= 4)  a += (uint32_t)k[3] << 24;
    if (L >= 3)  a += (uint32_t)k[2] << 16;
    if (L >= 2)  a += (uint32_t)k[1] << 8;
    if (L >= 1)  a += k[0];
    if (L == 0) return c;
    c ^= b; c -= rotl32(b, 14);
    a ^= c; a -= rotl32(c, 11);
    b ^= a; b -= rotl32(a, 25);
    c ^= b; c -= rotl32(b, 16);
    a ^= c; a -= rotl32(c, 4);
    b ^= a; b -= rotl32(a, 14);
    c ^= b; c -= rotl32(b, 24);
    return c;
}

// ============================================================================
// settings + key bindings (GuidedHunt.ini next to the add-on)
// ============================================================================
struct GhSettings {
    bool rf_on = true, pred_on = true, xray_on = true, rb_on = true, zoom_on = true;
    bool imperial = false;
    // rangefinder
    bool rf_drop = true, rf_time = true, rf_energy = true;
    float rf_x = -10.0f, rf_y = 0.0f;            // block anchor offset from screen centre
    float rf_size_big = 50.0f, rf_size_small = 26.0f;
    float rf_col[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    // shot prediction
    float pred_radius = 3.5f;
    float pred_col[4] = { 0.24f, 1.0f, 0.35f, 0.92f };
    // silhouette: light blue heart, white lungs, pink brain (user picks the colours)
    float xray_heart[4] = { 0.529f, 0.808f, 0.980f, 1.0f };   // light blue #87CEFA
    float xray_lung[4]  = { 1.0f, 1.0f, 1.0f, 1.0f };
    float xray_brain[4] = { 1.0f, 0.60f, 0.75f, 1.0f };       // pink #FF99BF
    float xray_thick = 2.0f;
    // hit readback: emerald / orange / white
    float rb_x = 0.0f, rb_y = 0.0f;
    float rb_size = 25.0f;
    float rb_vital[4] = { 0.3137f, 0.7843f, 0.4706f, 1.0f };   // emerald #50C878
    float rb_hit[4]   = { 1.0f, 0.6471f, 0.0f, 1.0f };         // orange #FFA500
    float rb_none[4]  = { 1.0f, 1.0f, 1.0f, 1.0f };
    // scope zoom indicator
    float zoom_x = -20.0f, zoom_y = -400.0f;
    float zoom_size = 40.0f;
    float zoom_col[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
};
static GhSettings g_s;

enum GhBindId { KB_XRAY = 0, KB_PRED, KB_LATCH, KB_RB, KB_ZOOM, KB_COUNT };
static const char *kBindIni[KB_COUNT] = { "kb_xray", "kb_pred", "kb_latch", "kb_rb", "kb_zoom" };
static const char *kBindLabel[KB_COUNT] = { "Animal silhouette", "Shot prediction",
                                           "Latch range (shot prediction)", "Hit readback",
                                           "Scope zoom indicator" };
static struct { uint32_t vk; uint32_t pad; } g_kb[KB_COUNT];

static void settings_defaults()
{
    g_s = GhSettings();
    for (int i = 0; i < KB_COUNT; i++) { g_kb[i].vk = 0; g_kb[i].pad = 0; }
    g_kb[KB_LATCH].vk = VK_F10;
}

static void ini_set(const char *key, const char *val)
{
    auto b = [&](bool &v) { if (!strcmp(val, "1")) v = true; else if (!strcmp(val, "0")) v = false; };
    auto f4 = [&](float *v) {
        const char *p = val;
        for (int i = 0; i < 4; i++) { v[i] = (float)atof(p); const char *c = strchr(p, ','); if (!c) break; p = c + 1; }
    };
    if (!strcmp(key, "rf_on")) b(g_s.rf_on);
    else if (!strcmp(key, "pred_on")) b(g_s.pred_on);
    else if (!strcmp(key, "xray_on")) b(g_s.xray_on);
    else if (!strcmp(key, "rb_on")) b(g_s.rb_on);
    else if (!strcmp(key, "zoom_on")) b(g_s.zoom_on);
    else if (!strcmp(key, "imperial")) b(g_s.imperial);
    else if (!strcmp(key, "rf_drop")) b(g_s.rf_drop);
    else if (!strcmp(key, "rf_time")) b(g_s.rf_time);
    else if (!strcmp(key, "rf_energy")) b(g_s.rf_energy);
    else if (!strcmp(key, "rf_x")) g_s.rf_x = (float)atof(val);
    else if (!strcmp(key, "rf_y")) g_s.rf_y = (float)atof(val);
    else if (!strcmp(key, "rf_size_big")) g_s.rf_size_big = (float)atof(val);
    else if (!strcmp(key, "rf_size_small")) g_s.rf_size_small = (float)atof(val);
    else if (!strcmp(key, "rf_col")) f4(g_s.rf_col);
    else if (!strcmp(key, "pred_radius")) g_s.pred_radius = (float)atof(val);
    else if (!strcmp(key, "pred_col")) f4(g_s.pred_col);
    else if (!strcmp(key, "xray_heart")) f4(g_s.xray_heart);
    else if (!strcmp(key, "xray_lung")) f4(g_s.xray_lung);
    else if (!strcmp(key, "xray_brain")) f4(g_s.xray_brain);
    else if (!strcmp(key, "xray_thick")) g_s.xray_thick = (float)atof(val);
    else if (!strcmp(key, "rb_x")) g_s.rb_x = (float)atof(val);
    else if (!strcmp(key, "rb_y")) g_s.rb_y = (float)atof(val);
    else if (!strcmp(key, "rb_size")) g_s.rb_size = (float)atof(val);
    else if (!strcmp(key, "rb_vital")) f4(g_s.rb_vital);
    else if (!strcmp(key, "rb_hit")) f4(g_s.rb_hit);
    else if (!strcmp(key, "rb_none")) f4(g_s.rb_none);
    else if (!strcmp(key, "zoom_x")) g_s.zoom_x = (float)atof(val);
    else if (!strcmp(key, "zoom_y")) g_s.zoom_y = (float)atof(val);
    else if (!strcmp(key, "zoom_size")) g_s.zoom_size = (float)atof(val);
    else if (!strcmp(key, "zoom_col")) f4(g_s.zoom_col);
    else for (int i = 0; i < KB_COUNT; i++) {
        char k1[24], k2[24];
        snprintf(k1, sizeof(k1), "%s", kBindIni[i]);
        snprintf(k2, sizeof(k2), "%s_pad", kBindIni[i]);
        if (!strcmp(key, k1)) g_kb[i].vk = (uint32_t)strtoul(val, nullptr, 0);
        if (!strcmp(key, k2)) g_kb[i].pad = (uint32_t)strtoul(val, nullptr, 0);
    }
}

static void settings_load()
{
    settings_defaults();
    char p[MAX_PATH + 32];
    snprintf(p, sizeof(p), "%sGuidedHunt.ini", g_dir);
    FILE *f = fopen(p, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n"); if (nl) *nl = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = line; while (*k == ' ' || *k == '\t') k++;
        char *v = eq + 1; while (*v == ' ' || *v == '\t') v++;
        ini_set(k, v);
    }
    fclose(f);
}

static void settings_save()
{
    char p[MAX_PATH + 32];
    snprintf(p, sizeof(p), "%sGuidedHunt.ini", g_dir);
    FILE *f = fopen(p, "w");
    if (!f) return;
    auto pw = [&](const char *k, float v) { fprintf(f, "%s=%g\n", k, (double)v); };
    auto pc = [&](const char *k, const float *v) {
        fprintf(f, "%s=%g,%g,%g,%g\n", k, (double)v[0], (double)v[1], (double)v[2], (double)v[3]);
    };
    fprintf(f, "rf_on=%d\npred_on=%d\nxray_on=%d\nrb_on=%d\nzoom_on=%d\nimperial=%d\n",
            (int)g_s.rf_on, (int)g_s.pred_on, (int)g_s.xray_on, (int)g_s.rb_on, (int)g_s.zoom_on,
            (int)g_s.imperial);
    fprintf(f, "rf_drop=%d\nrf_time=%d\nrf_energy=%d\n", (int)g_s.rf_drop, (int)g_s.rf_time, (int)g_s.rf_energy);
    pw("rf_x", g_s.rf_x); pw("rf_y", g_s.rf_y);
    pw("rf_size_big", g_s.rf_size_big); pw("rf_size_small", g_s.rf_size_small);
    pc("rf_col", g_s.rf_col);
    pw("pred_radius", g_s.pred_radius); pc("pred_col", g_s.pred_col);
    pc("xray_heart", g_s.xray_heart); pc("xray_lung", g_s.xray_lung); pc("xray_brain", g_s.xray_brain);
    pw("xray_thick", g_s.xray_thick);
    pw("rb_x", g_s.rb_x); pw("rb_y", g_s.rb_y); pw("rb_size", g_s.rb_size);
    pc("rb_vital", g_s.rb_vital); pc("rb_hit", g_s.rb_hit); pc("rb_none", g_s.rb_none);
    pw("zoom_x", g_s.zoom_x); pw("zoom_y", g_s.zoom_y); pw("zoom_size", g_s.zoom_size);
    pc("zoom_col", g_s.zoom_col);
    for (int i = 0; i < KB_COUNT; i++)
        fprintf(f, "%s=0x%X\n%s_pad=0x%X\n", kBindIni[i], g_kb[i].vk, kBindIni[i], g_kb[i].pad);
    fclose(f);
}

// ============================================================================
// input: keyboard + controller (XInput)
// ============================================================================
typedef DWORD (WINAPI *XInputGetStateFn)(DWORD, XINPUT_STATE *);
static XInputGetStateFn g_xi_get = nullptr;
static bool     g_xi_tried = false;
static uint32_t g_pad_now = 0, g_pad_hit = 0;
static DWORD    g_pad_hit_t = 0;
static uint8_t  g_key_down[256] = { 0 }, g_key_hit[256] = { 0 };
static DWORD    g_key_hit_t[256] = { 0 };
static const DWORD kHitFreshMs = 500;    // a latched press stays valid this long

static const uint32_t kPadBits[16] = {
    XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT,
    XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB,
    XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER,
    XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y, 0, 0
};
static const char *kPadNames[16] = {
    "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right",
    "Start", "Back", "Left Stick", "Right Stick",
    "LB", "RB", "A", "B", "X", "Y", "LT", "RT"
};

// Presses are latched ("sticky") here until a consumer takes them, so it does
// not matter whether the game loop, the settings panel or both sample input in
// a frame (the ReShade settings window runs in its own UI pass). The low
// "pressed since last call" bit of GetAsyncKeyState is shared with other
// callers, so only the down state is read and the edges are made here.
static void input_sample()
{
    if (!g_xi_tried) {
        g_xi_tried = true;
        HMODULE m = LoadLibraryA("xinput1_4.dll");
        if (!m) m = LoadLibraryA("xinput1_3.dll");
        if (m) g_xi_get = (XInputGetStateFn)GetProcAddress(m, "XInputGetState");
    }
    uint32_t bits = 0;
    if (g_xi_get) {
        XINPUT_STATE st;
        for (DWORD i = 0; i < 4; i++) {
            memset(&st, 0, sizeof(st));
            if (g_xi_get(i, &st) == ERROR_SUCCESS) {
                for (int b = 0; b < 16; b++)
                    if (kPadBits[b] && (st.Gamepad.wButtons & kPadBits[b])) bits |= (1u << b);
                if (st.Gamepad.bLeftTrigger > 127) bits |= (1u << 14);
                if (st.Gamepad.bRightTrigger > 127) bits |= (1u << 15);
                break;
            }
        }
    }
    const DWORD now = GetTickCount();
    const uint32_t pb = bits & ~g_pad_now;
    if (pb) { g_pad_hit |= pb; g_pad_hit_t = now; }
    g_pad_now = bits;
    for (int vk = 0; vk < 256; vk++) {
        const uint8_t d = (GetAsyncKeyState(vk) & 0x8000) ? 1 : 0;
        if (d && !g_key_down[vk]) { g_key_hit[vk] = 1; g_key_hit_t[vk] = now; }
        g_key_down[vk] = d;
    }
}

static bool key_take(int vk)
{
    if (vk <= 0 || vk >= 256 || !g_key_hit[vk]) return false;
    const bool fresh = (GetTickCount() - g_key_hit_t[vk]) < kHitFreshMs;
    g_key_hit[vk] = 0;
    return fresh;
}

static bool pad_take(uint32_t mask)
{
    if (!(g_pad_hit & mask)) return false;
    const bool fresh = (GetTickCount() - g_pad_hit_t) < kHitFreshMs;
    g_pad_hit &= ~mask;
    return fresh;
}

static void input_clear_hits()
{
    memset(g_key_hit, 0, sizeof(g_key_hit));
    g_pad_hit = 0;
}

static bool bind_pressed(int i)
{
    if (g_kb[i].vk && key_take((int)g_kb[i].vk)) return true;
    if (g_kb[i].pad && pad_take(g_kb[i].pad)) return true;
    return false;
}

static void key_name(uint32_t vk, char *out, int n)
{
    if (vk >= 'A' && vk <= 'Z') { snprintf(out, n, "%c", (char)vk); return; }
    if (vk >= '0' && vk <= '9') { snprintf(out, n, "%c", (char)vk); return; }
    if (vk >= VK_F1 && vk <= VK_F12) { snprintf(out, n, "F%u", vk - VK_F1 + 1); return; }
    switch (vk) {
    case VK_SPACE: snprintf(out, n, "Space"); return;
    case VK_ESCAPE: snprintf(out, n, "Esc"); return;
    case VK_TAB: snprintf(out, n, "Tab"); return;
    case VK_SHIFT: snprintf(out, n, "Shift"); return;
    case VK_CONTROL: snprintf(out, n, "Ctrl"); return;
    case VK_MENU: snprintf(out, n, "Alt"); return;
    case VK_INSERT: snprintf(out, n, "Insert"); return;
    case VK_DELETE: snprintf(out, n, "Delete"); return;
    case VK_HOME: snprintf(out, n, "Home"); return;
    case VK_END: snprintf(out, n, "End"); return;
    case VK_PRIOR: snprintf(out, n, "PgUp"); return;
    case VK_NEXT: snprintf(out, n, "PgDn"); return;
    case VK_LEFT: snprintf(out, n, "Left"); return;
    case VK_RIGHT: snprintf(out, n, "Right"); return;
    case VK_UP: snprintf(out, n, "Up"); return;
    case VK_DOWN: snprintf(out, n, "Down"); return;
    case VK_OEM_3: snprintf(out, n, "`"); return;
    case VK_OEM_MINUS: snprintf(out, n, "-"); return;
    case VK_OEM_PLUS: snprintf(out, n, "="); return;
    case VK_OEM_4: snprintf(out, n, "["); return;
    case VK_OEM_6: snprintf(out, n, "]"); return;
    case VK_OEM_5: snprintf(out, n, "\\"); return;
    case VK_OEM_1: snprintf(out, n, ";"); return;
    case VK_OEM_7: snprintf(out, n, "'"); return;
    case VK_OEM_COMMA: snprintf(out, n, ","); return;
    case VK_OEM_PERIOD: snprintf(out, n, "."); return;
    case VK_OEM_2: snprintf(out, n, "/"); return;
    case VK_MULTIPLY: snprintf(out, n, "Num*"); return;
    case VK_ADD: snprintf(out, n, "Num+"); return;
    case VK_SUBTRACT: snprintf(out, n, "Num-"); return;
    case VK_DIVIDE: snprintf(out, n, "Num/"); return;
    case VK_DECIMAL: snprintf(out, n, "Num."); return;
    case VK_NUMPAD0: snprintf(out, n, "Num0"); return;
    default: break;
    }
    if (vk >= VK_NUMPAD1 && vk <= VK_NUMPAD9) { snprintf(out, n, "Num%u", vk - VK_NUMPAD0); return; }
    snprintf(out, n, "0x%02X", vk);
}

static void bind_name(int i, char *out, int n)
{
    if (g_kb[i].vk) { key_name(g_kb[i].vk, out, n); return; }
    if (g_kb[i].pad) {
        for (int b = 0; b < 16; b++) if (g_kb[i].pad == (1u << b)) { snprintf(out, n, "%s", kPadNames[b]); return; }
        snprintf(out, n, "Pad%u", g_kb[i].pad);
        return;
    }
    snprintf(out, n, "unassigned");
}

// ImGuiKey -> Win32 virtual key. Binds are stored as VK codes (the in-game
// hotkeys poll GetAsyncKeyState), but the capture reads the ImGui key state of
// the settings window, which is fed from the window messages and therefore
// always sees the keys pressed while the panel is open.
static int imgui_key_to_vk(ImGuiKey k)
{
    if (k >= ImGuiKey_A && k <= ImGuiKey_Z)            return 'A' + (k - ImGuiKey_A);
    if (k >= ImGuiKey_0 && k <= ImGuiKey_9)            return '0' + (k - ImGuiKey_0);
    if (k >= ImGuiKey_F1 && k <= ImGuiKey_F12)         return VK_F1 + (k - ImGuiKey_F1);
    if (k >= ImGuiKey_F13 && k <= ImGuiKey_F24)        return VK_F13 + (k - ImGuiKey_F13);
    if (k >= ImGuiKey_Keypad0 && k <= ImGuiKey_Keypad9) return VK_NUMPAD0 + (k - ImGuiKey_Keypad0);
    switch (k) {
    case ImGuiKey_Tab: return VK_TAB;
    case ImGuiKey_LeftArrow: return VK_LEFT;
    case ImGuiKey_RightArrow: return VK_RIGHT;
    case ImGuiKey_UpArrow: return VK_UP;
    case ImGuiKey_DownArrow: return VK_DOWN;
    case ImGuiKey_PageUp: return VK_PRIOR;
    case ImGuiKey_PageDown: return VK_NEXT;
    case ImGuiKey_Home: return VK_HOME;
    case ImGuiKey_End: return VK_END;
    case ImGuiKey_Insert: return VK_INSERT;
    case ImGuiKey_Delete: return VK_DELETE;
    case ImGuiKey_Backspace: return VK_BACK;
    case ImGuiKey_Space: return VK_SPACE;
    case ImGuiKey_Enter: return VK_RETURN;
    case ImGuiKey_Escape: return VK_ESCAPE;
    case ImGuiKey_LeftCtrl: return VK_LCONTROL;
    case ImGuiKey_LeftShift: return VK_LSHIFT;
    case ImGuiKey_LeftAlt: return VK_LMENU;
    case ImGuiKey_LeftSuper: return VK_LWIN;
    case ImGuiKey_RightCtrl: return VK_RCONTROL;
    case ImGuiKey_RightShift: return VK_RSHIFT;
    case ImGuiKey_RightAlt: return VK_RMENU;
    case ImGuiKey_RightSuper: return VK_RWIN;
    case ImGuiKey_Menu: return VK_APPS;
    case ImGuiKey_Apostrophe: return VK_OEM_7;
    case ImGuiKey_Comma: return VK_OEM_COMMA;
    case ImGuiKey_Minus: return VK_OEM_MINUS;
    case ImGuiKey_Period: return VK_OEM_PERIOD;
    case ImGuiKey_Slash: return VK_OEM_2;
    case ImGuiKey_Semicolon: return VK_OEM_1;
    case ImGuiKey_Equal: return VK_OEM_PLUS;
    case ImGuiKey_LeftBracket: return VK_OEM_4;
    case ImGuiKey_Backslash: return VK_OEM_5;
    case ImGuiKey_RightBracket: return VK_OEM_6;
    case ImGuiKey_GraveAccent: return VK_OEM_3;
    case ImGuiKey_CapsLock: return VK_CAPITAL;
    case ImGuiKey_ScrollLock: return VK_SCROLL;
    case ImGuiKey_NumLock: return VK_NUMLOCK;
    case ImGuiKey_PrintScreen: return VK_SNAPSHOT;
    case ImGuiKey_Pause: return VK_PAUSE;
    case ImGuiKey_KeypadDecimal: return VK_DECIMAL;
    case ImGuiKey_KeypadDivide: return VK_DIVIDE;
    case ImGuiKey_KeypadMultiply: return VK_MULTIPLY;
    case ImGuiKey_KeypadSubtract: return VK_SUBTRACT;
    case ImGuiKey_KeypadAdd: return VK_ADD;
    case ImGuiKey_Oem102: return VK_OEM_102;
    default: return 0;                      // gamepad / mouse / modifiers handled elsewhere
    }
}

// ============================================================================
// game state helpers
// ============================================================================
#define RVA_WORLD           0x27CEEE8u
#define RVA_CAMMGR          0x271CAB8u
#define RVA_PLAYER_MGR      0x27FA548u
#define RVA_GET_CUR_AMMO    0x799450u
#define RVA_GET_BONE_LOCAL  0x4A02D0u
#define RVA_GET_BONE_COUNT  0x4A0280u
#define RVA_RENDERER        0x266A500u

// ============================================================================
// game build guard
// Everything above is tied to one game build. The exe's PE TimeDateStamp and
// image size identify that build; if a game update changes them every feature
// pauses (nothing is read or called) until the add-on is updated - instead of
// working with stale offsets.
// ============================================================================
#define GH_GAME_STAMP       0x6B1A863Au      // PE TimeDateStamp of theHunterCotW_F.exe
#define GH_GAME_SIZEIMAGE   0x2A17000u       // PE SizeOfImage of that build
static bool     g_build_checked = false;
static bool     g_supported = false;
static uint32_t g_build_stamp = 0, g_build_sizeimg = 0;

static void build_check()
{
    if (g_build_checked) return;
    g_build_checked = true;
    const uint32_t pe = rd32(g_base + 0x3C);
    if (pe && pe < 0x100000u) {
        g_build_stamp   = rd32(g_base + pe + 0x08);       // COFF TimeDateStamp
        g_build_sizeimg = rd32(g_base + pe + 0x50);       // OptionalHeader.SizeOfImage
    }
    g_supported = (g_build_stamp == GH_GAME_STAMP && g_build_sizeimg == GH_GAME_SIZEIMAGE);
    logf_("[gh] game build stamp=0x%08X sizeOfImage=0x%X %s", g_build_stamp, g_build_sizeimg,
          g_supported ? "(supported)" : "(NOT supported - features paused)");
}

typedef void (*GetBoneLocalFn)(uint64_t ctx, uint32_t bone, float *out16);
typedef uint32_t (*GetBoneCountFn)(uint64_t ctx);
typedef void (*GetCurAmmoFn)(uint64_t weapon, uint64_t *out2);

static bool call_bone_local(uint64_t ctx, uint32_t bone, float *out16)
{
    __try { ((GetBoneLocalFn)(g_base + RVA_GET_BONE_LOCAL))(ctx, bone, out16); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static uint32_t call_bone_count(uint64_t ctx)
{
    uint32_t n = 0;
    __try { n = ((GetBoneCountFn)(g_base + RVA_GET_BONE_COUNT))(ctx); }
    __except (EXCEPTION_EXECUTE_HANDLER) { n = 0; }
    return n;
}

static const OrganSpeciesRow *find_species(const char *name)
{
    for (int i = 0; i < kOrganSpeciesCount; i++)
        if (strcmp(kOrganSpecies[i].name, name) == 0) return &kOrganSpecies[i];
    for (int i = 0; i < kOrganSpeciesExtraCount; i++)
        if (strcmp(kOrganSpeciesExtra[i].name, name) == 0) return &kOrganSpeciesExtra[i];
    return nullptr;
}
static bool species_is_extra(const OrganSpeciesRow *sr)
{
    const void *p = (const void *)sr;
    return !(p >= (const void *)kOrganSpecies && p < (const void *)(kOrganSpecies + kOrganSpeciesCount));
}
static const OrganBind *species_binds(const OrganSpeciesRow *sr)
{
    return species_is_extra(sr) ? (kOrganBindsExtra + sr->first) : (kOrganBinds + sr->first);
}
static const OrganMeshRow *find_organ_mesh(const char *name)
{
    for (int i = 0; i < kOrganMeshRowCount; i++)
        if (strcmp(kOrganMeshRows[i].species, name) == 0) return &kOrganMeshRows[i];
    return nullptr;
}
static const OrganBrainRow *find_brain(const char *species)
{
    for (int i = 0; i < kOrganBrainCount; i++)
        if (strcmp(kOrganBrain[i].species, species) == 0) return &kOrganBrain[i];
    return nullptr;
}

static void norm_species(const char *in, char *out, int n)
{
    int j = 0;
    for (int i = 0; in[i] && j < n - 1; i++) {
        char c = in[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c == ' ' || c == '-') c = '_';
        if (c == '\r' || c == '\n' || c == '\t') break;
        out[j++] = c;
    }
    out[j] = 0;
}

// live bone index for a bone name via the game's own hash table
static int bone_index_by_name(uint64_t ch, const char *name)
{
    const uint32_t h = hashlittle(name);
    const uint64_t buckets = rd64(ch + 0x1BB0);
    const uint64_t entries = rd64(ch + 0x1BB8);
    const uint16_t size = rd16(ch + 0x1BC0);
    if (!buckets || !entries || !size) return -1;
    uint16_t i = rd16(buckets + (uint64_t)(h % size) * 2);
    for (int guard = 0; guard < 512 && i != 0xFFFF; guard++) {
        const uint64_t e = entries + (uint64_t)i * 12;
        if (rd32(e) == h) return (int)rd32(e + 8);
        i = rd16(e + 4);
    }
    return -1;
}

// organ anchor in world space (organ 0 heart, 1 left lung, 2 right lung)
static bool organ_world(uint64_t ch, const OrganSpeciesRow *sr, int organ, int bone_delta, float out[3])
{
    const uint64_t ctx = ch + 0x920;
    const uint32_t boneCount = call_bone_count(ctx);
    if (!boneCount || boneCount > 1024) return false;
    float root[16];
    if (!try_read(ch + 0x2264, root, sizeof(root))) return false;
    float sx = 0, sy = 0, sz = 0, wsum = 0;
    uint32_t cbIdx[16]; float cbW[16][16]; int nc = 0;
    const OrganBind *binds = species_binds(sr);
    for (int k = 0; k < sr->count; k++) {
        const OrganBind &bd = binds[k];
        if (bd.organ != organ) continue;
        int live = bone_index_by_name(ch, bd.name);
        if (live < 0) live = bd.bone;
        live += 1 + bone_delta;                      // pose index = named index + 1
        if (live < 0 || (uint32_t)live >= boneCount) continue;
        const float *M = nullptr;
        for (int c = 0; c < nc; c++) if (cbIdx[c] == (uint32_t)live) { M = cbW[c]; break; }
        if (!M) {
            if (nc >= 16) continue;
            float local[16];
            if (!call_bone_local(ctx, (uint32_t)live, local)) continue;
            float *Wm = cbW[nc];
            for (int rr = 0; rr < 4; rr++)
                for (int cc = 0; cc < 4; cc++) {
                    float s = 0;
                    for (int kk = 0; kk < 4; kk++) s += local[rr * 4 + kk] * root[kk * 4 + cc];
                    Wm[rr * 4 + cc] = s;
                }
            cbIdx[nc] = (uint32_t)live; nc++;
            M = Wm;
        }
        const float wx = bd.ox * M[0] + bd.oy * M[4] + bd.oz * M[8]  + M[12];
        const float wy = bd.ox * M[1] + bd.oy * M[5] + bd.oz * M[9]  + M[13];
        const float wz = bd.ox * M[2] + bd.oy * M[6] + bd.oz * M[10] + M[14];
        sx += wx * bd.w; sy += wy * bd.w; sz += wz * bd.w; wsum += bd.w;
    }
    if (wsum <= 0.0f) return false;
    out[0] = sx / wsum; out[1] = sy / wsum; out[2] = sz / wsum;
    return true;
}

static bool project_point(const float *vp, float W, float H, const float p[3], float *sx, float *sy)
{
    const float cxv = p[0] * vp[0] + p[1] * vp[4] + p[2] * vp[8]  + vp[12];
    const float cyv = p[0] * vp[1] + p[1] * vp[5] + p[2] * vp[9]  + vp[13];
    const float cwv = p[0] * vp[3] + p[1] * vp[7] + p[2] * vp[11] + vp[15];
    if (cwv <= 0.01f) return false;
    const float nx = cxv / cwv, ny = cyv / cwv;
    if (nx < -1.05f || nx > 1.05f || ny < -1.05f || ny > 1.05f) return false;
    *sx = (nx * 0.5f + 0.5f) * W;
    *sy = (1.0f - (ny * 0.5f + 0.5f)) * H;
    return true;
}

static float cross2(const ImVec2 &o, const ImVec2 &a, const ImVec2 &b)
{
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}
static int hull_gift(const ImVec2 *p, int n, ImVec2 *out, int maxout)
{
    if (n < 3) return 0;
    int start = 0;
    for (int i = 1; i < n; i++)
        if (p[i].x < p[start].x || (p[i].x == p[start].x && p[i].y < p[start].y)) start = i;
    int m = 0, cur = start;
    for (int guard = 0; guard < n + 2; guard++) {
        if (m >= maxout) break;
        out[m++] = p[cur];
        int next = -1;
        for (int i = 0; i < n; i++) {
            if (i == cur) continue;
            if (next < 0) { next = i; continue; }
            const float c = cross2(p[cur], p[next], p[i]);
            if (c > 0.0f) next = i;
            else if (c == 0.0f) {
                const float d1 = (p[i].x - p[cur].x) * (p[i].x - p[cur].x) + (p[i].y - p[cur].y) * (p[i].y - p[cur].y);
                const float d2 = (p[next].x - p[cur].x) * (p[next].x - p[cur].x) + (p[next].y - p[cur].y) * (p[next].y - p[cur].y);
                if (d1 > d2) next = i;
            }
        }
        if (next < 0 || next == start) break;
        cur = next;
    }
    return m;
}

static void root_anchor(const float *root, const float c[3], float out[3])
{
    out[0] = c[0] * root[0] + c[1] * root[4] + c[2] * root[8]  + root[12];
    out[1] = c[0] * root[1] + c[1] * root[5] + c[2] * root[9]  + root[13];
    out[2] = c[0] * root[2] + c[1] * root[6] + c[2] * root[10] + root[14];
}

// skin organ hull verts with the live skin palette -> world positions
static int skin_organ(const OrganVert *verts, int nv, const float *root, uint64_t pal, float (*out)[3], int maxn)
{
    int n = 0;
    uint32_t cidx[96]; float cm[96][12]; int nc = 0;
    for (int i = 0; i < nv && n < maxn; i++) {
        const OrganVert &v = verts[i];
        float px = v.x, py = v.y, pz = v.z;
        if (pal) {
            float wsum = 0.0f, sx = 0.0f, sy = 0.0f, sz = 0.0f;
            for (int s = 0; s < 4; s++) {
                const float w = (float)v.bw[s];
                if (w <= 0.0f) continue;
                const uint32_t bidx = v.bi[s];
                int ci = -1;
                for (int c = 0; c < nc; c++) if (cidx[c] == bidx) { ci = c; break; }
                if (ci < 0) {
                    if (nc >= 96) continue;
                    if (!try_read(pal + (uint64_t)bidx * 48, cm[nc], 48)) continue;
                    cidx[nc] = bidx; ci = nc; nc++;
                }
                const float *M = cm[ci];
                sx += w * (M[0] * v.x + M[1] * v.y + M[2] * v.z + M[3]);
                sy += w * (M[4] * v.x + M[5] * v.y + M[6] * v.z + M[7]);
                sz += w * (M[8] * v.x + M[9] * v.y + M[10] * v.z + M[11]);
                wsum += w;
            }
            if (wsum > 0.0f) { px = sx / wsum; py = sy / wsum; pz = sz / wsum; }
        }
        out[n][0] = px * root[0] + py * root[4] + pz * root[8]  + root[12];
        out[n][1] = px * root[1] + py * root[5] + pz * root[9]  + root[13];
        out[n][2] = px * root[2] + py * root[6] + pz * root[10] + root[14];
        n++;
    }
    return n;
}

static void draw_outline_world(ImDrawList *dl, const float *vp, float W, float H,
                               const float (*wv)[3], int nv, ImU32 col, float thick)
{
    if (nv < 3) return;
    ImVec2 pts[420], hull[420];
    int m = 0;
    for (int i = 0; i < nv && m < 420; i++) {
        const float cxv = wv[i][0] * vp[0] + wv[i][1] * vp[4] + wv[i][2] * vp[8]  + vp[12];
        const float cyv = wv[i][0] * vp[1] + wv[i][1] * vp[5] + wv[i][2] * vp[9]  + vp[13];
        const float cwv = wv[i][0] * vp[3] + wv[i][1] * vp[7] + wv[i][2] * vp[11] + vp[15];
        if (cwv <= 0.01f) continue;
        pts[m].x = (cxv / cwv * 0.5f + 0.5f) * W;
        pts[m].y = (1.0f - (cyv / cwv * 0.5f + 0.5f)) * H;
        m++;
    }
    if (m < 3) return;
    const int hn = hull_gift(pts, m, hull, 420);
    if (hn >= 3) dl->AddPolyline(hull, hn, col, ImDrawFlags_Closed, thick);
}

static ImU32 rgba(const float c[4])
{
    return IM_COL32((int)(c[0] * 255.0f + 0.5f), (int)(c[1] * 255.0f + 0.5f),
                    (int)(c[2] * 255.0f + 0.5f), (int)(c[3] * 255.0f + 0.5f));
}

// ============================================================================
// hit readback: the game's wound records tell which organs the shot hit
// ============================================================================
// Each animal record keeps a wound list (record+0x160, entries 0x30 bytes). The game
// adds a wound per tissue its bullet crossed, dead or alive; one of the entry's dwords
// is the organ name hash. Wounds that are not plain flesh are collected into one line:
//   VITAL: ...   if any of those organs is a vital organ of the species
//   HIT: ...     if they are only damage organs
//   NO ORGANS HIT if only flesh (or nothing) was wounded
static const OrganNameRow *organ_name_by_hash(unsigned h, int *idx)
{
    for (int i = 0; i < kOrganNamesCount; i++)
        if (kOrganNames[i].hash == h) { if (idx) *idx = i; return &kOrganNames[i]; }
    return nullptr;
}

static unsigned long long vital_mask_for(const char *species)
{
    for (int i = 0; i < kOrganVitalCount; i++)
        if (strcmp(kOrganVital[i].species, species) == 0) return kOrganVital[i].mask;
    return 0ULL;
}

struct WoundWatch { uint64_t rec; int nw; };
static WoundWatch g_ww[4000];
static char  g_rb_text[160] = "";
static int   g_rb_kind = 0;          // 0 = none, 1 = hit, 2 = vital
static DWORD g_rb_time = 0;
static const DWORD kReadbackMs = 8000;

static void wound_watch(uint64_t ptr, int n, DWORD now)
{
    for (int i = 0; i < n && i < 4000; i++) {
        const uint64_t r = rd64(ptr + (uint64_t)i * 8);
        WoundWatch &w = g_ww[i];
        if (!r || (r & 7)) { w.rec = 0; continue; }
        const uint64_t wb = rd64(r + 0x160), we = rd64(r + 0x168);
        int nw = 0;
        if (wb && we > wb && ((we - wb) % 0x30) == 0 && (we - wb) / 0x30 <= 64)
            nw = (int)((we - wb) / 0x30);
        if (w.rec != r) { w.rec = r; w.nw = nw; continue; }     // first sighting
        if (nw > w.nw) {
            // species of this record -> its vital organ mask
            char key[64] = "";
            const uint64_t sp = rd64(r + 0x28);
            if (sp) {
                char raw[64] = "";
                if (!rdstr(rd64(sp + 0x68), raw, sizeof(raw)) || !raw[0])
                    rdstr(rd64(sp + 0x88), raw, sizeof(raw));
                if (raw[0]) norm_species(raw, key, sizeof(key));
            }
            const unsigned long long vmask = key[0] ? vital_mask_for(key) : 0ULL;

            char names[120]; names[0] = 0;
            bool vital = false;
            for (int j = w.nw; j < nw && j < 64; j++) {
                unsigned dw[12] = { 0 };
                if (!try_read(wb + (uint64_t)j * 0x30, dw, sizeof(dw))) continue;
                const OrganNameRow *on = nullptr;
                int idx = -1;
                for (int k = 0; k < 12 && !on; k++) on = organ_name_by_hash(dw[k], &idx);
                if (!on) continue;
                if (on->hash == 0x808FE648u) continue;                // plain flesh entry
                if (idx >= 0 && ((vmask >> idx) & 1ULL)) vital = true;
                if (names[0]) strncat(names, " + ", sizeof(names) - strlen(names) - 1);
                strncat(names, on->name, sizeof(names) - strlen(names) - 1);
            }
            if (names[0]) {
                if (vital) { snprintf(g_rb_text, sizeof(g_rb_text), "VITAL: %s", names); g_rb_kind = 2; }
                else       { snprintf(g_rb_text, sizeof(g_rb_text), "HIT: %s", names);   g_rb_kind = 1; }
            } else {
                snprintf(g_rb_text, sizeof(g_rb_text), "NO ORGANS HIT");
                g_rb_kind = 0;
            }
            g_rb_time = now;
            logf_("[hit] %s w=%d->%d vd=\"%s\"", key[0] ? key : "?", w.nw, nw, g_rb_text);
        }
        w.nw = nw;
    }
}

// ============================================================================
// ballistics: trajectory model shared by the rangefinder and the shot prediction
// ============================================================================
static const AmmoRow *find_ammo(uint32_t h)
{
    for (int i = 0; i < kAmmoCount; i++) if (kAmmo[i].hash == h) return &kAmmo[i];
    return nullptr;
}
static const WeaponRow *find_weapon(uint32_t h)
{
    for (int i = 0; i < kWeaponCount; i++) if (kWeapon[i].hash == h) return &kWeapon[i];
    return nullptr;
}

struct ShotCtx {
    uint64_t weapon = 0;
    int att_count = 0;
    uint32_t att_hash[8] = { 0 };
    float ppos[3] = { 0, 0, 0 };
    float aim[3] = { 0, 0, 0 };
    float d_aim = -1.0f;
    float u[3] = { 0, 0, 0 };        // aim direction (unit)
    float e[3] = { 0, 0, 0 };        // launch direction (zeroing pitch applied)
    float v0 = 0.0f;
    float mass = 0.0f, dia = 0.0f, cd = 0.0f;
    bool ok = false;
};
static uint32_t g_ammo_hash = 0;
static uint64_t g_ammo_item = 0;
static DWORD    g_ammo_stamp = 0;

static void shot_collect(ShotCtx &c, uint64_t ch)
{
    c = ShotCtx();
    if (!ch) return;
    if (!try_read(ch + 0x2294, c.ppos, sizeof(c.ppos))) return;
    const uint64_t holder = rd64(ch + 0x19D0);
    const int32_t slot = (int32_t)rd32(ch + 0x21D8);
    if (!holder || slot < 0 || slot >= 40) return;
    const uint64_t weapon = rd64(holder + (uint64_t)(slot + 1) * 0x28);
    if (!weapon) return;
    c.weapon = weapon;
    {
        const uint64_t b = rd64(weapon + 0x198), e = rd64(weapon + 0x1A0);
        c.att_count = (e > b) ? (int)((e - b) / 0x10) : 0;
        if (c.att_count > 8) c.att_count = 8;
        for (int i = 0; i < c.att_count; i++) {
            const uint64_t p = rd64(b + (uint64_t)i * 0x10);
            if (p) c.att_hash[i] = rd32(p + 0x194);
        }
    }
    if (!try_read(weapon + 0x250, c.aim, sizeof(c.aim))) return;
    {
        const float dx = c.aim[0] - c.ppos[0], dy = c.aim[1] - c.ppos[1], dz = c.aim[2] - c.ppos[2];
        c.d_aim = sqrtf(dx * dx + dy * dy + dz * dz);
    }
    if (c.d_aim <= 1.0f || c.d_aim > 4000.0f) return;

    // ammo: live tuning of the loaded round (so ammo mods work), table fallback
    const DWORD now = GetTickCount();
    if (now - g_ammo_stamp > 500 || !g_ammo_item) {
        uint64_t out[2] = { 0, 0 };
        __try { ((GetCurAmmoFn)(g_base + RVA_GET_CUR_AMMO))((uint64_t)weapon, out); }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; }
        g_ammo_stamp = now;
        if (out[0]) { g_ammo_item = out[0]; g_ammo_hash = rd32((uintptr_t)out[0] + 0x194); }
    }
    const AmmoRow *ar = find_ammo(g_ammo_hash);
    const WeaponRow *wr = find_weapon(rd32(weapon + 0x194));
    float am_mass = ar ? ar->mass : 0.0f, am_ke = ar ? ar->ke : 0.0f;
    float am_cd = ar ? ar->cd : 0.0f, am_dia = ar ? ar->diameter : 0.0f;
    if (g_ammo_item) {
        uint64_t at = rd64(g_ammo_item + 0x208);
        if (!at) at = rd64(g_ammo_item + 0x1E0);
        if (at) {
            float lm = 0, lk = 0, lc = 0, ld = 0;
            try_read(at + 0x24, &lm, 4);
            try_read(at + 0x20, &lk, 4);
            try_read(at + 0x1C, &lc, 4);
            try_read(at + 0x14, &ld, 4);
            if (lm > 1e-5f && lm < 5.0f && ld > 0.0005f && ld < 0.2f && lc > 0.01f && lc < 20.0f) {
                am_mass = lm; am_ke = lk; am_cd = lc; am_dia = ld;
            }
        }
    }
    if (am_mass <= 0.0f || am_dia <= 0.0f) return;
    c.mass = am_mass; c.dia = am_dia; c.cd = am_cd;

    // weapon tuning: per-ammo array entry (hash match) else the base tuning
    uint64_t tun = 0;
    {
        const uint64_t arr = rd64(weapon + 0x2e0), arre = rd64(weapon + 0x2e8);
        if (arr && arre > arr) {
            const uint64_t idx = rd64(weapon + 0x2f8);
            if (idx < (arre - arr) / 8) {
                const uint64_t e = rd64(arr + idx * 8);
                if (e) {
                    const uint32_t h = rd32(e + 0xb0);
                    tun = (h != 0xDEADBEEFu && h == g_ammo_hash) ? rd64(e + 0xe0) : rd64(e + 0xd0);
                }
            }
        }
        if (!tun) tun = rd64(weapon + 0x280);
    }
    float wke = wr ? wr->ke_mod : 0.0f;
    if (tun) { float t = 0.0f; if (try_read(tun + 0x10, &t, 4)) wke = t; }
    c.v0 = sqrtf(2.0f * (am_ke + wke) / am_mass);
    if (!(c.v0 > 20.0f && c.v0 < 3000.0f)) return;

    const float dx = c.aim[0] - c.ppos[0], dy = c.aim[1] - c.ppos[1], dz = c.aim[2] - c.ppos[2];
    const float dl = sqrtf(dx * dx + dy * dy + dz * dz);
    if (dl < 0.5f) return;
    c.u[0] = dx / dl; c.u[1] = dy / dl; c.u[2] = dz / dl;

    // zeroing: pitch of the selected zero-table entry (a matching ammo override
    // replaces it, a matching scope modifier adds to it)
    float pitch_rad = 0.0f;
    if (tun) {
        const uint64_t tbl = rd64(tun + 0x28);
        const uint32_t cnt = rd32(tun + 0x30);
        const int32_t g = (int32_t)rd32(g_base + 0x25BC098);
        const int32_t N = (int32_t)rd32(g_base + 0x25BC09C);
        const uint8_t nozero = rd8(tun + 0x24);
        if (tbl && cnt > 0) {
            int sel = -1;
            if (!(g == -1 || g == 0x7FFFFFFF || nozero == 0xFF))
                sel = (g % (int)cnt) % (N ? N : 1);
            if (sel < 0) sel = (int)(cnt >> 1);
            const uint64_t ep = tbl + (uint64_t)sel * 0x30;
            float pd = 0.0f;
            if (try_read(ep + 4, &pd, 4)) {
                const uint64_t ovp = rd64(ep + 0x10), ovc = rd64(ep + 0x18);
                if (ovp && ovc && ovc <= 64) {
                    for (uint64_t j = 0; j < ovc; j++) {
                        if (rd32(ovp + j * 12) == g_ammo_hash) {
                            float a = 0.0f;
                            if (try_read(ovp + j * 12 + 4, &a, 4)) pd = a;
                            break;
                        }
                    }
                }
                if (rd8(weapon + 0x26D) & 1) {
                    const uint64_t smp = rd64(ep + 0x20), smc = rd64(ep + 0x28);
                    if (smp && smc && smc <= 64) {
                        bool done = false;
                        for (int k = 0; k < c.att_count && !done; k++) {
                            if (!c.att_hash[k]) continue;
                            for (uint64_t j = 0; j < smc; j++) {
                                if (rd32(smp + j * 12) == c.att_hash[k]) {
                                    float a = 0.0f;
                                    if (try_read(smp + j * 12 + 4, &a, 4)) { pd += a; done = true; }
                                    break;
                                }
                            }
                        }
                    }
                }
                pitch_rad = pd * 3.14159265f / 180.0f;
            }
        }
    }
    {
        float upx = -c.u[0] * c.u[1], upy = 1.0f - c.u[1] * c.u[1], upz = -c.u[2] * c.u[1];
        const float ul = sqrtf(upx * upx + upy * upy + upz * upz);
        if (ul > 1e-6f) { upx /= ul; upy /= ul; upz /= ul; }
        const float cp = cosf(pitch_rad), sp = sinf(pitch_rad);
        float ex = c.u[0] * cp + upx * sp, ey = c.u[1] * cp + upy * sp, ez = c.u[2] * cp + upz * sp;
        const float el = sqrtf(ex * ex + ey * ey + ez * ez);
        c.e[0] = ex / el; c.e[1] = ey / el; c.e[2] = ez / el;
    }
    c.ok = true;
}

struct ShotResult { int ok = 0; float drop = 0, tof = 0, v = 0, e = 0; float px = 0, py = 0, pz = 0; };

static const float kDropK = 0.985f;      // drop calibration (0.968 -> 0.980 -> 1.000 -> 0.990 -> 0.985)

// integrate to range d (metres along the aim line); drop is the fall from the aim
// line at the crossing, scaled by kDropK
static ShotResult shot_sim(const ShotCtx &c, float d)
{
    ShotResult r;
    if (!c.ok || d <= 1.0f || d > 3900.0f) return r;
    const float ux = c.u[0], uy = c.u[1], uz = c.u[2];
    float vx = c.e[0] * c.v0, vy = c.e[1] * c.v0, vz = c.e[2] * c.v0;
    const float dt = 1.0f / 30.0f, rho = 1.2f, grav = 9.81f;
    const float af = 3.14159265f / 4.0f * c.dia * c.dia;
    float px = 0, py = 0, pz = 0;
    float s_prev = 0, py_prev = 0, v_prev = c.v0;
    for (int i = 0; i < 250; i++) {
        const float v = sqrtf(vx * vx + vy * vy + vz * vz);
        if (v < 1e-3f) break;
        const float drag = -0.5f * rho * c.cd * af * v * v / c.mass;
        const float ax = (vx / v) * drag, ay = (vy / v) * drag - grav, az = (vz / v) * drag;
        vx += ax * dt; vy += ay * dt; vz += az * dt;
        px += vx * dt + 0.5f * ax * dt * dt;
        py += vy * dt + 0.5f * ay * dt * dt;
        pz += vz * dt + 0.5f * az * dt * dt;
        const float s_now = px * ux + py * uy + pz * uz;
        if (s_now >= d) {
            const float f = (s_now > s_prev) ? (d - s_prev) / (s_now - s_prev) : 0.0f;
            const float pyi = py_prev + f * (py - py_prev);
            const float v2 = sqrtf(vx * vx + vy * vy + vz * vz);
            const float vi = v_prev + f * (v2 - v_prev);     // speed at the crossing
            r.drop = (uy * d - pyi) * kDropK;
            r.tof = (i + f) * dt;
            r.v = vi;
            r.e = 0.5f * c.mass * vi * vi;
            r.px = c.ppos[0] + ux * d;
            r.py = c.ppos[1] + uy * d - r.drop;
            r.pz = c.ppos[2] + uz * d;
            r.ok = 1;
            break;
        }
        s_prev = s_now; py_prev = py;
        v_prev = sqrtf(vx * vx + vy * vy + vz * vz);
    }
    return r;
}

// ============================================================================
// scope zoom: the camera FOV (tan of half the vertical FOV) gives the magnification
// ============================================================================
// cam+0x5A0 = tan(vfov/2). The engine applies its zoom multiplier on the tangent
// (sight tune ladder 4-8x42 = 4, 5, 6, 7, 8) against a WorldFOV of 40 degrees; the
// plain 40/vfov value still carries a small (<2 %) offset against the nominal step
// (16x measured 16.2, 32x measured 32.4), so the displayed step is snapped below.
static float zoom_magnification(uint64_t cam, float *tan_out)
{
    if (tan_out) *tan_out = 0.0f;
    float t = 0.0f;
    if (!cam || !try_read(cam + 0x5A0, &t, 4) || !(t > 1e-4f && t < 10.0f)) return 0.0f;
    if (tan_out) *tan_out = t;
    const float vfov = 2.0f * atanf(t) * 57.29577951f;
    if (vfov < 0.5f) return 0.0f;
    return 40.0f / vfov;
}

// ============================================================================
// animal scan: the animal nearest the reticle (silhouette + hybrid range)
// ============================================================================
static const float kMaxAnimalDist = 1000.0f;      // m (camera to animal)

static bool animal_vec(uint64_t am, uint64_t *ptr, int *n)
{
    *ptr = 0; *n = 0;
    if (!am) return false;
    const uint64_t b = rd64(am + 0x1B0), e = rd64(am + 0x1B8);
    if (b && e > b && ((e - b) & 7) == 0 && (e - b) / 8 <= 10000) { *ptr = b; *n = (int)((e - b) / 8); return true; }
    const uint64_t p = rd64(am + 0x1B8); const uint32_t c = rd32(am + 0x228);
    if (p && c > 0 && c <= 10000) { *ptr = p; *n = (int)c; return true; }
    return false;
}

struct TargetAnimal {
    bool found = false;
    uint64_t rec = 0, ch = 0;
    const OrganSpeciesRow *sr = nullptr;
    const OrganMeshRow *mr = nullptr;
    char key[64] = "";
    float anchor[3] = { 0, 0, 0 };
    float sx = 0, sy = 0;
    float d_cam = 0, d_player = 0;
};

static TargetAnimal scan_target(uint64_t am, const float *vp, const float *cpos, const float *ppos, float W, float H)
{
    TargetAnimal t;
    uint64_t ptr = 0; int n = 0;
    if (!vp || !animal_vec(am, &ptr, &n)) return t;
    float best = 1e30f;
    for (int i = 0; i < n && i < 4000; i++) {
        const uint64_t r = rd64(ptr + (uint64_t)i * 8);
        if (!r || (r & 7)) continue;
        const uint64_t ch = rd64(r + 0x00);
        if (!ch) continue;
        const uint8_t state = rd8(r + 0xE0);
        if (state >= 7 && state <= 9) continue;              // dead / harvested / removed
        if (rd64(r + 0x20) != 0) continue;                   // decorative flock bird
        const uint64_t sp = rd64(r + 0x28);
        if (!sp) continue;
        char raw[64] = "", key[64] = "";
        if (!rdstr(rd64(sp + 0x68), raw, sizeof(raw)) || !raw[0]) rdstr(rd64(sp + 0x88), raw, sizeof(raw));
        if (!raw[0]) continue;
        norm_species(raw, key, sizeof(key));
        const OrganSpeciesRow *sr = find_species(key);
        const OrganMeshRow *mr = find_organ_mesh(key);
        if (!mr && sr) mr = find_organ_mesh(sr->name);
        if (!sr && !mr) continue;
        float cp[3];
        if (!try_read(ch + 0x2294, cp, sizeof(cp))) continue;
        const float ddx = cp[0] - cpos[0], ddy = cp[1] - cpos[1], ddz = cp[2] - cpos[2];
        const float dch = sqrtf(ddx * ddx + ddy * ddy + ddz * ddz);
        if (dch > kMaxAnimalDist) continue;
        float hp[3];
        if (sr) {
            const int bdelta = species_is_extra(sr) ? -1 : 0;
            if (!organ_world(ch, sr, 0, bdelta, hp)) continue;
        } else {
            float root0[16];
            if (!try_read(ch + 0x2264, root0, sizeof(root0))) continue;
            root_anchor(root0, mr->heartC, hp);
        }
        float sx, sy;
        if (!project_point(vp, W, H, hp, &sx, &sy)) continue;
        const float cdx = sx - W * 0.5f, cdy = sy - H * 0.5f;
        const float cd = cdx * cdx + cdy * cdy;
        if (cd < best) {
            best = cd;
            t.found = true; t.rec = r; t.ch = ch; t.sr = sr; t.mr = mr;
            t.anchor[0] = hp[0]; t.anchor[1] = hp[1]; t.anchor[2] = hp[2];
            t.sx = sx; t.sy = sy;
            snprintf(t.key, sizeof(t.key), "%s", key);
            const float px = hp[0] - ppos[0], py = hp[1] - ppos[1], pz = hp[2] - ppos[2];
            t.d_player = sqrtf(px * px + py * py + pz * pz);
            const float qx = hp[0] - cpos[0], qy = hp[1] - cpos[1], qz = hp[2] - cpos[2];
            t.d_cam = sqrtf(qx * qx + qy * qy + qz * qz);
        }
    }
    return t;
}

// ============================================================================
// per-frame overlay
// ============================================================================
static bool     g_latch_on = false;
static float    g_latch_d = 0.0f;
static uint64_t g_latch_weapon = 0;
static int      g_capture = -1;          // bind index being captured, -1 = none
static bool     g_need_save = false;

static float draw_text_sz(ImDrawList *dl, float size, const ImVec2 &pos, ImU32 col, const char *txt)
{
    dl->AddText(ImGui::GetFont(), size, pos, col, txt);
    // text width scales linearly with the font size
    const float base = ImGui::GetFontSize();
    const float w0 = ImGui::CalcTextSize(txt, nullptr, false, 0.0f).x;
    return (base > 0.0f) ? w0 * (size / base) : 0.0f;
}

// append a part to a "part   part   part" line
static void appf(char *buf, int cap, const char *txt)
{
    const int o = (int)strlen(buf);
    if (o >= cap - 1) return;
    snprintf(buf + o, (size_t)(cap - o), "%s%s", o > 0 ? "   " : "", txt);
}

static void on_reshade_overlay(reshade::api::effect_runtime *runtime)
{
    (void)runtime;
    if (!g_base) {
        g_base = (uintptr_t)GetModuleHandleW(nullptr);
    }
    {
        static bool banner = false;
        if (!banner) {
            banner = true;
            logf_("[gh] loaded base=0x%llX species=%d binds=%d names=%d vital=%d drop_k=%.3f",
                  (unsigned long long)g_base, kOrganSpeciesCount, kOrganBindCount,
                  kOrganNamesCount, kOrganVitalCount, (double)kDropK);
        }
    }
    build_check();
    if (!g_supported) return;        // unknown game build -> stay completely inert
    input_sample();
    ImDrawList *dl = ImGui::GetBackgroundDrawList(nullptr);
    if (!dl) return;
    const ImGuiIO &io = ImGui::GetIO();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    if (W < 16.0f || H < 16.0f) return;
    const float cx = W * 0.5f, cy = H * 0.5f;
    const DWORD now = GetTickCount();

    // ---- hotkeys (paused while the panel is waiting for a new key) -----------
    if (g_capture < 0) {
        if (bind_pressed(KB_XRAY)) { g_s.xray_on = !g_s.xray_on; g_need_save = true; logf_("[key] xray=%d", (int)g_s.xray_on); }
        if (bind_pressed(KB_PRED)) { g_s.pred_on = !g_s.pred_on; g_need_save = true; logf_("[key] pred=%d", (int)g_s.pred_on); }
        if (bind_pressed(KB_RB))   { g_s.rb_on = !g_s.rb_on; g_need_save = true; logf_("[key] rb=%d", (int)g_s.rb_on); }
        if (bind_pressed(KB_ZOOM)) { g_s.zoom_on = !g_s.zoom_on; g_need_save = true; logf_("[key] zoom=%d", (int)g_s.zoom_on); }
    }
    if (g_need_save && g_capture < 0 && !ImGui::IsAnyItemActive()) { g_need_save = false; settings_save(); }

    // ---- world / camera / player -------------------------------------------
    const uint64_t world = rd64(g_base + RVA_WORLD);
    const uint64_t am = world ? rd64(world + 0xA8) : 0;
    const uint64_t camgr = rd64(g_base + RVA_CAMMGR);
    const uint64_t cam = camgr ? rd64(camgr + 0x5C0) : 0;
    float vp[16];
    const bool have_vp = cam && try_read(cam + 0x194, vp, sizeof(vp));
    float cpos[3] = { 0, 0, 0 };
    if (cam) try_read(cam + 0x84, cpos, sizeof(cpos));

    const uint64_t pm = rd64(g_base + RVA_PLAYER_MGR);
    const uint64_t p60 = pm ? rd64(pm + 0x60) : 0;
    const uint64_t ch = p60 ? rd64(p60 + 0x170) : 0;

    int scoped3 = -1;
    if (ch) {
        const uint64_t pc = rd64(ch + 0x2AD0);
        const uint64_t player = pc ? rd64(pc + 0x10) : 0;
        if (player) scoped3 = rd8(player + 0x3EC);
    }
    const bool scoped = (scoped3 == 1);
    {   // scope-state changes go to the log (helps verifying the scoped flag)
        static int last_sc = -9; static DWORD last_t = 0;
        if (scoped3 != last_sc && now - last_t > 250) {
            last_sc = scoped3; last_t = now;
            logf_("[scope] scoped(+0x3EC)=%d", scoped3);
        }
    }

    // ---- animals + readback watch ------------------------------------------
    float ppos[3] = { 0, 0, 0 };
    if (ch) try_read(ch + 0x2294, ppos, sizeof(ppos));
    {
        uint64_t aptr = 0; int an = 0;
        if (g_s.rb_on && animal_vec(am, &aptr, &an)) wound_watch(aptr, an, now);
    }

    // ---- ballistics + effective range --------------------------------------
    ShotCtx sc;
    shot_collect(sc, ch);
    TargetAnimal tg;
    if (g_s.xray_on || g_s.rf_on || g_s.pred_on)
        tg = scan_target(am, have_vp ? vp : nullptr, cpos, ppos, W, H);

    // hybrid range: the aim-target distance, or the aimed animal's anchor when
    // the game's aim point is capped (~900 m) short of the animal
    float d_use = sc.d_aim;
    if (tg.found && sc.ok && d_use > 800.0f && tg.d_player > d_use + 2.0f && tg.d_player < 3900.0f)
        d_use = tg.d_player;

    // latch (range lock for the shot prediction dot)
    if (g_latch_on && (!scoped || sc.weapon != g_latch_weapon)) g_latch_on = false;
    if (bind_pressed(KB_LATCH)) {
        if (g_latch_on) g_latch_on = false;
        else if (scoped && d_use > 1.0f && d_use < 3900.0f) {
            g_latch_d = d_use; g_latch_weapon = sc.weapon; g_latch_on = true;
        }
        logf_("[latch] %s d=%.1f", g_latch_on ? "on" : "off", (double)d_use);
    }
    const float d_eff = g_latch_on ? g_latch_d : d_use;
    ShotResult rr;
    if ((g_s.rf_on || g_s.pred_on) && sc.ok && d_eff > 1.0f) rr = shot_sim(sc, d_eff);

    // ---- 1 rangefinder ------------------------------------------------------
    if (g_s.rf_on && scoped && d_eff > 1.0f && d_eff < 3900.0f) {
        const float px = cx + 36.0f + g_s.rf_x;
        const float py = cy + 36.0f + g_s.rf_y;
        const ImU32 col = rgba(g_s.rf_col);
        const bool imp = g_s.imperial;
        char big[32];
        snprintf(big, sizeof(big), "%.1f", (double)(imp ? d_eff * 1.0936133f : d_eff));
        const float bw = draw_text_sz(dl, g_s.rf_size_big, ImVec2(px, py), col, big);
        const float ub_y = py + (g_s.rf_size_big - g_s.rf_size_small) * 0.9f;
        const float uw = draw_text_sz(dl, g_s.rf_size_small, ImVec2(px + bw + 4.0f, ub_y), col, imp ? "yd" : "m");
        if (g_latch_on)
            draw_text_sz(dl, g_s.rf_size_small, ImVec2(px + bw + uw + 12.0f, ub_y), col, "LATCHED");
        if (rr.ok) {
            char l1[160] = "", t[64];
            if (g_s.rf_drop) {
                const float v = imp ? rr.drop * 1.0936133f : rr.drop;
                snprintf(t, sizeof(t), "Drop %.2f %s", (double)v, imp ? "yd" : "m");
                appf(l1, sizeof(l1), t);
            }
            if (g_s.rf_time) {
                snprintf(t, sizeof(t), "Time %.2f s", (double)rr.tof);
                appf(l1, sizeof(l1), t);
            }
            float ly = py + g_s.rf_size_big + 2.0f;
            const float lh = g_s.rf_size_small * 1.2f;
            if (l1[0]) { draw_text_sz(dl, g_s.rf_size_small, ImVec2(px, ly), col, l1); ly += lh; }
            if (g_s.rf_energy) {                        // Energy sits on its own line
                snprintf(t, sizeof(t), "Energy %.0f %s", (double)(imp ? rr.e * 0.7375621f : rr.e), imp ? "ft-lb" : "J");
                draw_text_sz(dl, g_s.rf_size_small, ImVec2(px, ly), col, t);
            }
        }
    }

    // ---- 2 shot prediction dot (only while really scoped) --------------------
    if (g_s.pred_on && scoped && rr.ok && have_vp) {
        const float pp[3] = { rr.px, rr.py, rr.pz };
        float dsx, dsy;
        if (project_point(vp, W, H, pp, &dsx, &dsy)) {
            dl->AddCircleFilled(ImVec2(dsx, dsy), g_s.pred_radius, rgba(g_s.pred_col), 20);
            dl->AddCircle(ImVec2(dsx, dsy), g_s.pred_radius + 1.2f, IM_COL32(0, 0, 0, 170), 20, 1.0f);
        }
    }

    // ---- 3 animal silhouette -------------------------------------------------
    if (g_s.xray_on && tg.found && have_vp) {
        float root[16];
        if (try_read(tg.ch + 0x2264, root, sizeof(root))) {
            // the game's own skin palette for the frame being drawn
            const uint64_t ring = rd64(tg.ch + 0x9C8);
            const uint64_t rend = rd64(g_base + RVA_RENDERER);
            const uint64_t view = rend ? rend + 0x850 : 0;
            const uint32_t slot = view ? (rd32(view + 0x444) % 3u) : 0u;
            const uint64_t pal = (ring && slot < 3u) ? rd64(ring + (uint64_t)slot * 8) : 0;
            if (tg.mr) {
                float hw[420][3], lw[420][3], rw[420][3];
                const int hwn = skin_organ(tg.mr->heart, tg.mr->heartN, root, pal, hw, 420);
                const int lwn = skin_organ(tg.mr->lungL, tg.mr->lungLN, root, pal, lw, 420);
                const int rwn = skin_organ(tg.mr->lungR, tg.mr->lungRN, root, pal, rw, 420);
                draw_outline_world(dl, vp, W, H, hw, hwn, rgba(g_s.xray_heart), g_s.xray_thick);
                draw_outline_world(dl, vp, W, H, lw, lwn, rgba(g_s.xray_lung), g_s.xray_thick * 0.75f);
                draw_outline_world(dl, vp, W, H, rw, rwn, rgba(g_s.xray_lung), g_s.xray_thick * 0.75f);
            }
            const OrganBrainRow *br = find_brain(tg.key);
            if (br) {
                float bwv[420][3];
                const int bn = skin_organ(br->v, br->n, root, pal, bwv, 420);
                draw_outline_world(dl, vp, W, H, bwv, bn, rgba(g_s.xray_brain), g_s.xray_thick * 0.9f);
            }
        }
    }

    // ---- 4 hit readback -------------------------------------------------------
    if (g_s.rb_on && g_rb_text[0] && (now - g_rb_time) < kReadbackMs) {
        const float *c = (g_rb_kind == 2) ? g_s.rb_vital : (g_rb_kind == 1) ? g_s.rb_hit : g_s.rb_none;
        draw_text_sz(dl, g_s.rb_size, ImVec2(cx + 36.0f + g_s.rb_x, cy + 120.0f + g_s.rb_y), rgba(c), g_rb_text);
    }

    // ---- 5 scope zoom indicator ------------------------------------------------
    if (g_s.zoom_on && scoped) {
        float zt = 0.0f;
        const float z = zoom_magnification(cam, &zt);
        if (z > 0.5f && z < 60.0f) {
            char zb[24];
            // report the scope's nominal step when the FOV-derived value is within
            // 2 % of it (16.2 -> X16, 32.4 -> X32, 4.05 -> X4)
            const float zr = floorf(z + 0.5f);
            const float zh = floorf(z * 2.0f + 0.5f) * 0.5f;
            if (fabsf(z - zr) <= 0.02f * zr)       snprintf(zb, sizeof(zb), "X%.0f", (double)zr);
            else if (fabsf(z - zh) <= 0.012f * zh) snprintf(zb, sizeof(zb), "X%.1f", (double)zh);
            else                                   snprintf(zb, sizeof(zb), "X%.1f", (double)z);
            static char last_zb[24] = "";
            if (strcmp(zb, last_zb) != 0) {
                snprintf(last_zb, sizeof(last_zb), "%s", zb);
                logf_("[zoom] %s raw=%.3f t=%.5f", zb, (double)z, (double)zt);
            }
            draw_text_sz(dl, g_s.zoom_size, ImVec2(cx + 36.0f + g_s.zoom_x, cy - 60.0f + g_s.zoom_y),
                         rgba(g_s.zoom_col), zb);
        }
    }
}

// ============================================================================
// ReShade settings tab ("Guided Hunt")
// ============================================================================
static void keybind_row(int i)
{
    ImGui::Text("%s", kBindLabel[i]);
    ImGui::SameLine(300.0f);
    char nm[64];
    if (g_capture == i) snprintf(nm, sizeof(nm), "press a key / button...");
    else bind_name(i, nm, sizeof(nm));
    char btn[128];
    snprintf(btn, sizeof(btn), "%s##kb%d", nm, i);
    if (ImGui::Button(btn, ImVec2(230.0f, 0.0f))) {
        g_capture = (g_capture == i) ? -1 : i;
        if (g_capture == i) {
            input_clear_hits();                        // ignore earlier presses
            logf_("[cap] waiting for %s", kBindIni[i]);
        }
    }
    if (g_capture != i) return;
    bool done = false;
    int got = -1;                                      // captured VK, -1 = none yet
    // 1) the settings window's own ImGui key state (fed from the window messages)
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END && got < 0; k++) {
        if (!ImGui::IsKeyPressed((ImGuiKey)k, false)) continue;
        const int vk = imgui_key_to_vk((ImGuiKey)k);
        if (vk > 0) got = vk;
    }
    // 2) fallback: the GetAsyncKeyState latch
    if (got < 0) {
        if (key_take(VK_ESCAPE)) got = VK_ESCAPE;
        else if (key_take(VK_DELETE)) got = VK_DELETE;
        else for (int vk = 8; vk < 255 && got < 0; vk++) {
            if (vk == VK_ESCAPE || vk == VK_DELETE) continue;
            if (g_key_hit[vk] && key_take(vk)) got = vk;
        }
    }
    if (got == VK_ESCAPE) {
        done = true;                                   // cancel
    } else if (got == VK_DELETE) {
        g_kb[i].vk = 0; g_kb[i].pad = 0; done = true; g_need_save = true;
    } else if (got > 0) {
        g_kb[i].vk = (uint32_t)got; g_kb[i].pad = 0; done = true; g_need_save = true;
    } else if (g_pad_hit) {
        const uint32_t one = g_pad_hit & (~g_pad_hit + 1u);   // lowest pressed button
        if (pad_take(one)) { g_kb[i].pad = one; g_kb[i].vk = 0; done = true; g_need_save = true; }
        else g_pad_hit &= ~one;
    }
    if (done) {
        g_capture = -1;
        char gotn[64]; bind_name(i, gotn, sizeof(gotn));
        logf_("[bind] %s = %s", kBindIni[i], gotn);
    }
}

// NOTE: CollapsingHeader does not push an ID scope, so each section wraps its
// widgets in PushID/PopID - otherwise identical labels ("Position X", "Colour",
// "Text size") collide and drive each other's settings.
static void draw_panel(reshade::api::effect_runtime *runtime)
{
    (void)runtime;
    input_sample();                 // the overlay event is not called while this window is open
    build_check();
    if (!g_supported) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "Guided Hunt is paused: this game build is not the one it was tested on.");
        ImGui::TextUnformatted("Game update? Nothing is read from or called in the game until an updated add-on is installed.", nullptr);
        return;
    }

    if (ImGui::CollapsingHeader("General", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("gen");
        if (ImGui::RadioButton("Metric  (m, s, J)", !g_s.imperial)) { g_s.imperial = false; g_need_save = true; }
        ImGui::SameLine();
        if (ImGui::RadioButton("Imperial  (yd, s, ft-lb)", g_s.imperial)) { g_s.imperial = true; g_need_save = true; }
        ImGui::TextDisabled("Key binds: click a button, then press a key or controller button.");
        ImGui::TextDisabled("Esc cancels, Delete clears a bind. Settings go to GuidedHunt.ini.");
        ImGui::PopID();
    }

    if (ImGui::CollapsingHeader("1  Rangefinder", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("rf");
        if (ImGui::Checkbox("Rangefinder", &g_s.rf_on)) g_need_save = true;
        if (ImGui::Checkbox("Drop", &g_s.rf_drop)) g_need_save = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("Time", &g_s.rf_time)) g_need_save = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("Energy", &g_s.rf_energy)) g_need_save = true;
        if (ImGui::SliderFloat("Number size", &g_s.rf_size_big, 20.0f, 90.0f, "%.0f px")) g_need_save = true;
        if (ImGui::SliderFloat("Unit / line size", &g_s.rf_size_small, 12.0f, 60.0f, "%.0f px")) g_need_save = true;
        if (ImGui::ColorEdit4("Colour", g_s.rf_col)) g_need_save = true;
        if (ImGui::SliderFloat("Position X", &g_s.rf_x, -900.0f, 900.0f, "%.0f px")) g_need_save = true;
        if (ImGui::SliderFloat("Position Y", &g_s.rf_y, -600.0f, 600.0f, "%.0f px")) g_need_save = true;
        ImGui::TextDisabled("Drop and Time share a line, Energy sits under them.");
        ImGui::PopID();
    }

    if (ImGui::CollapsingHeader("2  Shot prediction", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("pred");
        if (ImGui::Checkbox("Shot prediction", &g_s.pred_on)) g_need_save = true;
        keybind_row(KB_PRED);
        keybind_row(KB_LATCH);
        if (ImGui::SliderFloat("Dot radius", &g_s.pred_radius, 1.0f, 12.0f, "%.1f px")) g_need_save = true;
        if (ImGui::ColorEdit4("Dot colour", g_s.pred_col)) g_need_save = true;
        ImGui::TextDisabled("Latch freezes the range under the reticle; it releases when you leave the scope.");
        ImGui::PopID();
    }

    if (ImGui::CollapsingHeader("3  Animal silhouette", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("xray");
        if (ImGui::Checkbox("Animal silhouette", &g_s.xray_on)) g_need_save = true;
        keybind_row(KB_XRAY);
        if (ImGui::ColorEdit4("Heart", g_s.xray_heart)) g_need_save = true;
        if (ImGui::ColorEdit4("Lungs", g_s.xray_lung)) g_need_save = true;
        if (ImGui::ColorEdit4("Brain", g_s.xray_brain)) g_need_save = true;
        if (ImGui::SliderFloat("Line width", &g_s.xray_thick, 1.0f, 6.0f, "%.1f")) g_need_save = true;
        ImGui::TextDisabled("Up to 1000 m. Brain outlines appear for the crocodilians.");
        ImGui::PopID();
    }

    if (ImGui::CollapsingHeader("4  Hit readback", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("rb");
        if (ImGui::Checkbox("Hit readback", &g_s.rb_on)) g_need_save = true;
        keybind_row(KB_RB);
        if (ImGui::SliderFloat("Text size", &g_s.rb_size, 14.0f, 72.0f, "%.0f px")) g_need_save = true;
        if (ImGui::ColorEdit4("Vital hit", g_s.rb_vital)) g_need_save = true;
        if (ImGui::ColorEdit4("Organ hit", g_s.rb_hit)) g_need_save = true;
        if (ImGui::ColorEdit4("No organs", g_s.rb_none)) g_need_save = true;
        if (ImGui::SliderFloat("Position X", &g_s.rb_x, -900.0f, 900.0f, "%.0f px")) g_need_save = true;
        if (ImGui::SliderFloat("Position Y", &g_s.rb_y, -600.0f, 600.0f, "%.0f px")) g_need_save = true;
        ImGui::TextDisabled("Shown for 8 s after a hit: VITAL / HIT / NO ORGANS HIT.");
        ImGui::PopID();
    }

    if (ImGui::CollapsingHeader("5  Scope zoom indicator", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("zoom");
        if (ImGui::Checkbox("Scope zoom indicator", &g_s.zoom_on)) g_need_save = true;
        keybind_row(KB_ZOOM);
        if (ImGui::SliderFloat("Text size", &g_s.zoom_size, 14.0f, 60.0f, "%.0f px")) g_need_save = true;
        if (ImGui::ColorEdit4("Colour", g_s.zoom_col)) g_need_save = true;
        if (ImGui::SliderFloat("Position X", &g_s.zoom_x, -900.0f, 900.0f, "%.0f px")) g_need_save = true;
        if (ImGui::SliderFloat("Position Y", &g_s.zoom_y, -600.0f, 600.0f, "%.0f px")) g_need_save = true;
        ImGui::TextDisabled("Shown only while scoped, e.g. X8.");
        ImGui::PopID();
    }

    // the overlay event does not run while this window is open -> save from here
    if (g_need_save && g_capture < 0 && !ImGui::IsAnyItemActive()) { g_need_save = false; settings_save(); }
}

extern "C" __declspec(dllexport) const char *NAME = "Guided Hunt";
extern "C" __declspec(dllexport) const char *DESCRIPTION =
    "Rangefinder, shot prediction, animal silhouette, hit readback and scope zoom indicator.";

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
    {
        char p[MAX_PATH];
        const DWORD n = GetModuleFileNameA(hModule, p, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            char *sl = strrchr(p, '\\');
            if (sl) { *sl++ = 0; snprintf(g_dir, sizeof(g_dir), "%s\\", p); }
        }
        g_base = (uintptr_t)GetModuleHandleW(nullptr);
        settings_load();
        if (!reshade::register_addon(hModule))
            return FALSE;
        reshade::register_event<reshade::addon_event::reshade_overlay>(&on_reshade_overlay);
        reshade::register_overlay("Guided Hunt", &draw_panel);
        break;
    }
    case DLL_PROCESS_DETACH:
        settings_save();
        reshade::unregister_overlay("Guided Hunt", &draw_panel);
        reshade::unregister_event<reshade::addon_event::reshade_overlay>(&on_reshade_overlay);
        reshade::unregister_addon(hModule);
        break;
    }
    return TRUE;
}
