// Freecam: F3 hides the HUD, F4 slides a panel in from the right with the camera's speed and mode.
//   Default  the game's own camera.
//   Freecam  the movement keys fly the camera (W A S D level, Space up, Ctrl down, the mouse looks); the player stands.
//   Locked   the camera stays where it was last flown (else where it is); the player moves.
//   Follow   the camera follows the player from where it was last flown, relative to them.
//   Scenery  the camera turns slowly round the player; the wheel takes it up to 140 blocks away.
// The console command freecam:path moves the camera by a typed formula (path.hpp), or a preset: `swoop`, or `show`, a
// slow sweep across the player's front that rises and falls while its face stays on a point in front of them. It waits
// for the console to close, holds its last pose, and ends with Escape, a mode of the panel or `freecam:path stop`. The
// player moves meanwhile.
//
// The game places its camera every frame in GameController::update. The mod writes its own place and angles at
// cameraViewMatrixSite, after the game's wall test and before the view is built, and puts the player's angles back at
// cameraRotationBlendSite, before the next update's movement reads them. A flying camera's keys are taken by clearing the
// held-input bytes at frame.begin. The HUD is hidden at hudVisibleSite, where render() stores the HUD root's visibility.
// isCursorVisible answers true while the panel is open, which frees the mouse; its own answer says a menu of the game's is up.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include <cubeworld/types.h>

#include "camera.hpp"
#include "kyubu.hpp"
#include "path.hpp"

namespace {

using freecam::Mode;
using freecam::Vec3;

kyubu::Mod* g_mod = nullptr;
uintptr_t g_controller_global = 0;

// ---- the game controller ------------------------------------------------------------------------------------------------
uint8_t* controller() {
    return g_controller_global ? *reinterpret_cast<uint8_t**>(g_controller_global) : nullptr;
}
template <typename T> T* field(uint8_t* gc, size_t offset) { return reinterpret_cast<T*>(gc + offset); }
float* rotation(uint8_t* gc) { return field<float>(gc, offsetof(cube_GameController, camera_rotation)); }
float* rotation_target(uint8_t* gc) { return field<float>(gc, offsetof(cube_GameController, camera_rotation_target)); }

constexpr double kUnits = 65536.0;   // world units a block
Vec3 read_place(uint8_t* gc, size_t offset) {
    int64_t v[3];
    std::memcpy(v, gc + offset, sizeof v);
    return {v[0] / kUnits, v[1] / kUnits, v[2] / kUnits};
}
// A cast, not std::llround: Direct3D 9 puts the x87 unit in single precision, under which llround gives a place back as a
// whole block whenever its fraction is a half or more, so a moving camera jumped between blocks. The cast is exact there.
void write_place(uint8_t* gc, size_t offset, const Vec3& p) {
    const int64_t v[3] = {static_cast<int64_t>(p.x * kUnits), static_cast<int64_t>(p.y * kUnits), static_cast<int64_t>(p.z * kUnits)};
    std::memcpy(gc + offset, v, sizeof v);
}
constexpr size_t kPosition = offsetof(cube_GameController, camera_position);
constexpr size_t kFocus = offsetof(cube_GameController, camera_focus);
constexpr double kHeadUnderFocus = 1.0;   // blocks: the game aims above the head, which put a close character under the HUD

// the held-input bytes, by their offset in the controller (cube::GameController.inputs starts at 4)
constexpr size_t kLeftButton = 0x4, kRightButton = 0x5, kMiddleButton = 0xA, kW = 0xB, kS = 0xC, kA = 0xD, kD = 0xE,
                 kSpace = 0x12, kControl = 0x13, kShift2 = 0x15, kQ = 0x17;

struct Angles {
    float v[3] = {90.0f, 0.0f, 0.0f};   // pitch, roll, yaw
};
Angles read_angles(const float* from) { return {{from[0], from[1], from[2]}}; }
void write_angles(float* to, const Angles& a) { std::memcpy(to, a.v, sizeof a.v); }

// ---- state -------------------------------------------------------------------------------------------------------------
struct Spot {
    bool set = false;
    Vec3 at;       // where the camera was
    Vec3 offset;   // from the focus (the player) at that time
    Angles angles;
};

bool g_in_world = false;
bool g_menu = false;          // the game's own answer: its chat line, map or a menu is up
bool g_panel_open = false;
bool g_hud_hidden = false;
bool g_text_fx_hidden = false;
Mode g_mode = Mode::Default;
int g_speed = freecam::kSpeedStart;

Spot g_flown;                 // where the free camera last was
Spot g_held;                  // what Locked and Follow show
Vec3 g_free;                  // the free camera
Angles g_player;              // the player's own angles, from before the flying
double g_orbit_yaw = 0.0, g_distance = 20.0;

Angles g_drawn_over;          // the game's angles under the ones the last frame was drawn with
bool g_overridden = false;
Angles g_wanted;              // angles to give the game at the next update
bool g_has_wanted = false;

// the console's path
freecam::CameraPath g_path, g_typed_path;
bool g_typed = false;         // a path was typed: it begins at the next frame
freecam::PathPose g_pose;     // the last good one
Vec3 g_path_start;            // where the camera stood, in the player's frame
double g_path_facing = 0.0, g_path_time = 0.0;
bool g_path_waiting = false, g_path_done = false;

// what a path's places are measured from
Vec3 path_origin(const Vec3& focus) { return focus - Vec3{0, 0, kHeadUnderFocus}; }

const char* mode_name(Mode m) {
    static const char* const names[freecam::kModes + 1] = {"Default", "Freecam", "Locked", "Follow", "Scenery", "Path"};
    return names[static_cast<int>(m)];
}

void set_mode(Mode mode) {
    uint8_t* gc = controller();
    if (!gc || !g_in_world || mode == g_mode) return;
    const Vec3 at = read_place(gc, kPosition), focus = read_place(gc, kFocus);
    const Angles view = read_angles(rotation(gc));   // what the screen shows: ours while we override, else the game's
    if (g_mode == Mode::Freecam) {                   // the player looks where they looked before the flying
        g_wanted = g_player;
        g_has_wanted = true;
    }
    switch (mode) {
    case Mode::Freecam:
        g_player = g_overridden ? g_drawn_over : view;
        g_wanted = view;   // the flying starts from what the screen shows
        g_wanted.v[1] = 0.0f;   // upright, whatever a path rolled
        g_has_wanted = true;
        g_free = at;
        g_flown = {true, at, at - focus, view};
        break;
    case Mode::Locked:
    case Mode::Follow:
        g_held = g_flown.set ? g_flown : Spot{true, at, at - focus, view};
        break;
    case Mode::Scenery:
        g_orbit_yaw = view.v[2];
        g_distance = std::clamp((at - focus).length(), 8.0, freecam::kSceneryFar);
        break;
    case Mode::Default:
    case Mode::Path:   // begin_path set it up
        break;
    }
    g_mode = mode;
    g_mod->info("freecam: mode %s", mode_name(mode));
}

void set_speed(int speed) {
    speed = std::clamp(speed, freecam::kSpeedMin, freecam::kSpeedMax);
    if (speed == g_speed) return;
    g_speed = speed;
    g_mod->info("freecam: speed %d", speed);
}

void reset_world() {
    g_mode = Mode::Default;
    g_panel_open = false;
    g_hud_hidden = false;
    g_flown = {};
    g_held = {};
    g_overridden = false;
    g_has_wanted = false;
    g_typed = false;
}

// ---- the console's path --------------------------------------------------------------------------------------------------
void begin_path(uint8_t* gc, double facing) {
    g_path = g_typed_path;
    g_path_facing = facing;
    g_path_start = freecam::path_from_world(read_place(gc, kPosition) - path_origin(read_place(gc, kFocus)), facing);
    g_pose = {};
    g_pose.at = g_path_start;
    g_path.sample(0.0, g_path_start, g_pose);
    g_path_time = 0.0;
    g_path_waiting = true;
    g_path_done = false;
    set_mode(Mode::Path);
}

void path_frame(double seconds) {
    if (g_path_waiting) {   // while the console is open the camera stands at the path's start
        if (g_mod->api()->ui_want_input()) return;
        g_path_waiting = false;
        g_mod->info("freecam: path started (%.1f s)", g_path.seconds());
        return;
    }
    g_path_time = std::min(g_path_time + seconds, g_path.seconds());
    if (g_path_time >= g_path.seconds() && !g_path_done) {
        g_path_done = true;
        g_mod->info("freecam: path done");
    }
}

void KYUBU_CALL path_command(const char* args, KyubuPrintFn print, void* ctx, void*) {
    std::string text = args ? args : "";
    const size_t first = text.find_first_not_of(" \t"), last = text.find_last_not_of(" \t");
    text = first == std::string::npos ? "" : text.substr(first, last - first + 1);
    if (text.empty()) {
        static const char* const help[] = {
            "freecam:path swoop | show | stop | <formula>, for example:",
            "  time=6; x=10*sin(360*u); y=10*cos(360*u); z=4       (a circle round you)",
            "  show: a slow sweep across your front every 30 s, rising and falling, its face on a point before you",
            "set:       time (seconds, 5)  x y z (blocks: right, ahead, up of your head)  pitch yaw roll (degrees)",
            "           ax ay az aim the camera at a point, in the same blocks; left out, the angles look at you",
            "           left out: the place stays where the camera is; yaw 0 looks your way",
            "           pitch up is positive; roll turns the picture clockwise",
            "values:    t (seconds)  u (0 to 1)  cx cy cz (the camera at the start)  lookpitch lookyaw  pi",
            "functions: sin cos tan (degrees)  abs sqrt min max clamp(v,lo,hi) lerp(a,b,s)",
            "           smooth(s) easein(s) easeout(s)  bezier(a,b,c,d,s)",
        };
        for (const char* l : help) print(ctx, l);
        return;
    }
    if (text == "stop") {
        if (g_mode != Mode::Path && !g_typed) return print(ctx, "no path is running");
        g_typed = false;
        if (g_mode == Mode::Path) set_mode(Mode::Default);
        return print(ctx, "the camera is the game's again");
    }
    if (!g_in_world) return print(ctx, "enter a world first");
    if (text == "swoop") {
        text = freecam::kPathSwoop;
        print(ctx, text.c_str());
    }
    if (text == "show") {
        text = freecam::kPathShow;
        print(ctx, text.c_str());
    }
    freecam::CameraPath path;
    std::string error;
    if (!path.compile(text, error)) {
        g_mod->info("freecam: path refused: %s", error.c_str());
        return print(ctx, ("freecam: " + error).c_str());
    }
    g_typed_path = path;
    g_typed = true;
    g_panel_open = false;
    print(ctx, "it plays when the console closes and holds its end; Escape gives the game's camera back");
}

// ---- the hooks ----------------------------------------------------------------------------------------------------------
// after the game placed its camera and tested it against the blocks, before it builds the view (EDI the controller)
void KYUBU_CALL view_site(KyubuCpuContext* ctx, void*) {
    if (!g_in_world || g_mode == Mode::Default) return;
    uint8_t* gc = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(ctx->edi));
    if (*field<uint8_t>(gc, offsetof(cube_GameController, map_open))) return;
    const Vec3 focus = read_place(gc, kFocus);
    const Angles own = read_angles(rotation(gc));
    Angles shown = own;
    Vec3 at;
    switch (g_mode) {
    case Mode::Freecam:   // the angles stay the game's, so its mouse look steers
        at = g_free;
        g_flown = {true, at, at - focus, own};
        break;
    case Mode::Locked:
        at = g_held.at;
        shown = g_held.angles;
        break;
    case Mode::Follow:
        at = focus + g_held.offset;
        shown = g_held.angles;
        break;
    case Mode::Scenery: {
        const float pitch = freecam::scenery_pitch(own.v[0], g_distance);
        shown = {{pitch, 0.0f, static_cast<float>(g_orbit_yaw)}};
        at = freecam::orbit(focus, pitch, static_cast<float>(g_orbit_yaw), g_distance);
        break;
    }
    case Mode::Path:
        g_path.sample(g_path_time, g_path_start, g_pose);   // a value that is no number keeps the last pose
        at = path_origin(focus) + freecam::path_to_world(g_pose.at, g_path_facing);
        freecam::path_camera_angles(g_pose, g_path_facing, shown.v);
        g_flown = {true, at, at - focus, shown};   // Locked and Follow take over from where the path left the camera
        break;
    case Mode::Default:
        return;
    }
    if (g_mode != Mode::Freecam) {
        g_drawn_over = own;
        g_overridden = true;
        write_angles(rotation(gc), shown);
    }
    write_place(gc, kPosition, at);
    const double gap = (at - focus).length();   // 0 hides the player's head, which would fill a camera this close
    *field<float>(gc, offsetof(cube_GameController, camera_distance_actual)) = gap < 1.0 ? 0.0f : static_cast<float>(gap);
}

// before the game blends the angles toward their target, ahead of the movement that reads them (EDI the controller)
void KYUBU_CALL restore_site(KyubuCpuContext* ctx, void*) {
    if (!g_overridden && !g_has_wanted) return;
    uint8_t* gc = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(ctx->edi));
    if (g_overridden) {
        write_angles(rotation(gc), g_drawn_over);
        g_overridden = false;
    }
    if (g_has_wanted) {
        write_angles(rotation(gc), g_wanted);
        write_angles(rotation_target(gc), g_wanted);
        g_has_wanted = false;
    }
}

// render() is about to store the HUD root's visibility (EDX)
void KYUBU_CALL hud_site(KyubuCpuContext* ctx, void*) {
    if (g_in_world && g_hud_hidden && !g_menu) ctx->edx = 0;   // a menu of the game's sits under that root: it still shows
}

using CursorFn = bool(__fastcall*)(void* self, void* edx);
CursorFn g_cursor_next = nullptr;
bool __fastcall cursor_hook(void* self, void* edx) {
    g_menu = g_cursor_next(self, edx);
    return g_menu || (g_in_world && g_panel_open);
}

// ---- the panel ----------------------------------------------------------------------------------------------------------
constexpr float kPanelW = 258.0f, kPanelH = 326.0f, kMargin = 16.0f, kTop = 150.0f;
constexpr float kRowTop = 142.0f, kRowStep = 34.0f, kRowH = 28.0f;
constexpr float kBlockLeft = 46.0f, kBlockStep = 17.0f, kBlockW = 13.0f, kBlockTop = 82.0f, kBlockH = 16.0f;
constexpr float kArrowMid = 90.0f, kArrowIn = 25.0f;   // the arrows' centres: this far down, and in from each side
constexpr int kHitNone = -1, kHitBlock = 100;          // a hit is a mode row (0 to 4) or kHitBlock + a block

struct Nodes {
    uintptr_t frame = 0, left = 0, right = 0, text = 0;
};
Nodes g_nodes;
bool g_made = false, g_cursor_raised = false, g_shown = false;
double g_progress = 0.0;
float g_x = 0.0f, g_y = 0.0f, g_arrow_w = 18.0f, g_arrow_h = 20.0f;
int g_mouse_x = -1, g_mouse_y = -1, g_pressed = kHitNone;

bool inside(float x, float y, float w, float h) { return g_mouse_x >= x && g_mouse_x < x + w && g_mouse_y >= y && g_mouse_y < y + h; }
bool over_panel() { return g_shown && inside(g_x, g_y, kPanelW, kPanelH); }
bool over_arrow() {
    const float y = g_y + kArrowMid - g_arrow_h * 0.5f;
    return inside(g_x + kArrowIn - g_arrow_w * 0.5f, y, g_arrow_w, g_arrow_h) ||
           inside(g_x + kPanelW - kArrowIn - g_arrow_w * 0.5f, y, g_arrow_w, g_arrow_h);
}
int hit() {
    if (!over_panel()) return kHitNone;
    for (int i = 0; i < freecam::kModes; ++i)
        if (inside(g_x + 12.0f, g_y + kRowTop + i * kRowStep, kPanelW - 24.0f, kRowH)) return i;
    for (int i = 0; i < freecam::kSpeedMax; ++i)
        if (inside(g_x + kBlockLeft - 2.0f + i * kBlockStep, g_y + kBlockTop - 2.0f, kBlockStep, kBlockH + 4.0f)) return kHitBlock + i;
    return kHitNone;
}

struct Vertex {
    float x, y, z, rhw;
    DWORD colour;
};
void fill(IDirect3DDevice9* d, float x, float y, float w, float h, DWORD argb) {
    const float x0 = x - 0.5f, y0 = y - 0.5f, x1 = x0 + w, y1 = y0 + h;
    const Vertex v[4] = {{x0, y0, 0, 1, argb}, {x1, y0, 0, 1, argb}, {x0, y1, 0, 1, argb}, {x1, y1, 0, 1, argb}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vertex));
}
// the game's notched shape, `grow` pixels larger on every side
void notched(IDirect3DDevice9* d, float x, float y, float w, float h, float grow, DWORD argb) {
    constexpr float n = 4.0f;
    x -= grow, y -= grow, w += grow * 2.0f, h += grow * 2.0f;
    fill(d, x + n, y, w - n * 2.0f, h, argb);
    fill(d, x, y + n, n, h - n * 2.0f, argb);
    fill(d, x + w - n, y + n, n, h - n * 2.0f, argb);
}

// the selected row's frame, the hovered row and the speed bar; the device is left as it was found
void draw_shapes(IDirect3DDevice9* d) {
    IDirect3DStateBlock9* saved = nullptr;
    if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &saved)) || !saved) return;
    d->SetVertexShader(nullptr);
    d->SetPixelShader(nullptr);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    d->SetTexture(0, nullptr);
    d->SetRenderState(D3DRS_ZENABLE, FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);

    const int selected = static_cast<int>(g_mode), hovered = hit();
    for (int i = 0; i < freecam::kModes; ++i) {
        const float x = g_x + 12.0f, y = g_y + kRowTop + i * kRowStep, w = kPanelW - 24.0f;
        if (i == selected) {
            notched(d, x, y, w, kRowH, 2.0f, 0xFF000000);
            notched(d, x, y, w, kRowH, 0.0f, 0xFFFFFFFF);
            notched(d, x, y, w, kRowH, -2.0f, 0xFF78787F);
        } else if (i == hovered) {
            notched(d, x, y, w, kRowH, 0.0f, 0x24FFFFFF);
        }
    }
    for (int i = 0; i < freecam::kSpeedMax; ++i) {
        const float x = g_x + kBlockLeft + i * kBlockStep, y = g_y + kBlockTop;
        fill(d, x, y, kBlockW, kBlockH, 0xFF000000);
        fill(d, x + 2.0f, y + 2.0f, kBlockW - 4.0f, kBlockH - 4.0f, i < g_speed ? 0xFF33FFFF : 0xFF333A46);
    }
    saved->Apply();
    saved->Release();
}

enum Align { kLeft, kRight };
void line(const char* text, float x, float mid, float size, uint32_t rgba, Align align = kLeft) {
    float width = 0.0f;
    if (align == kRight && g_mod->ui_text_width(text, size, &width) == KY_OK) x -= width;
    KyubuUiText t = {};
    t.size = sizeof t;
    t.flags = KY_UI_CENTRE_Y;
    t.text = text;
    t.x = std::floor(x);
    t.y = std::floor(mid);
    t.text_size = size;
    t.outline = 3.0f;
    t.rgba = rgba;
    g_mod->ui_text_draw(t);
}

void KYUBU_CALL panel_draw(const KyubuUiDraw* draw, void*) {
    if (!g_shown) return;
    draw_shapes(static_cast<IDirect3DDevice9*>(draw->device));
    constexpr uint32_t white = 0xFFFFFFFF, cyan = 0x33FFFFFF, dim = 0xB9C4D4FF;
    const float left = g_x + 18.0f, right = g_x + kPanelW - 18.0f;
    line("Freecam", left, g_y + 28.0f, 22.0f, white);
    line("F4", right, g_y + 29.0f, 13.0f, dim, kRight);
    line("Cam speed", left, g_y + 63.0f, 14.0f, white);
    const std::string speed = std::to_string(g_speed);
    line(speed.c_str(), right, g_y + 63.0f, 14.0f, cyan, kRight);
    line("Cam mode", left, g_y + 125.0f, 14.0f, white);
    for (int i = 0; i < freecam::kModes; ++i) {
        // the font centres a line as if it had tails under it: these capitals sit 3 pixels low unless raised
        const float mid = g_y + kRowTop + i * kRowStep + kRowH * 0.5f - 3.0f;
        const bool on = i == static_cast<int>(g_mode);
        line(mode_name(static_cast<Mode>(i)), g_x + 38.0f, mid, 14.0f, on ? cyan : white);
        if (on) line(">", g_x + 22.0f, mid, 14.0f, cyan);
    }
}

// ---- the game's nodes ----------------------------------------------------------------------------------------------------
bool game_node(const char* key, KyubuUiNode& n) {
    n = {};
    n.size = sizeof n;
    return g_mod->ui_node_game(key, &n) == KY_OK;
}
uintptr_t find_under(uintptr_t parent, const char* name) {
    KyubuUiNode c = {};
    c.size = sizeof c;
    for (uint32_t i = 0; g_mod->api()->ui_node_child(g_mod->handle(), parent, i, &c) == KY_OK; ++i) {
        if (std::strcmp(c.name, name) == 0) return c.node;
        if (c.children)
            if (const uintptr_t found = find_under(c.node, name)) return found;
    }
    return 0;
}
bool transform(uintptr_t node, KyubuUiTransform& t) {
    t = {};
    t.size = sizeof t;
    return node && g_mod->ui_node_transform_get(node, &t) == KY_OK;
}
void set_visible(uintptr_t node, bool visible) {
    if (node) g_mod->ui_node_set_visible(node, visible);
}
void put(uintptr_t node, float x, float y) {
    if (!node) return;
    KyubuUiTransform t = {};
    t.size = sizeof t;
    t.fields = KY_UI_CORNER;
    t.left = x;
    t.top = y;
    g_mod->ui_node_transform_set(node, t);
}

void KYUBU_CALL arrow_click(uintptr_t, void* user) {
    if (g_panel_open) set_speed(g_speed + static_cast<int>(reinterpret_cast<intptr_t>(user)));
}

// Made when the panel is first opened: the game's dark panel, its two option arrows and our widget, on top of the screen.
void make_panel() {
    g_made = true;
    KyubuUiNode panel, options;
    if (!game_node("blackwidget_template", panel) || !game_node("options_panel", options))
        return g_mod->warn("freecam: the game's panel parts were not found: no panel");
    auto copy = [](uintptr_t templ) {
        uintptr_t out = 0;
        return templ && g_mod->ui_node_clone(templ, 0, &out) == KY_OK ? out : uintptr_t{0};
    };
    g_nodes.frame = copy(panel.node);
    g_nodes.left = copy(find_under(options.node, "leftbutton"));
    g_nodes.right = copy(find_under(options.node, "rightbutton"));
    if (!g_nodes.frame) return g_mod->warn("freecam: the panel could not be copied: no panel");
    KyubuUiTransform t;
    if (transform(g_nodes.left, t) && (t.fields & KY_UI_SIZE)) g_arrow_w = t.width, g_arrow_h = t.height;
    KyubuId id = 0;
    if (g_nodes.left) g_mod->ui_node_on_click(g_nodes.left, arrow_click, reinterpret_cast<void*>(intptr_t{-1}), &id);
    if (g_nodes.right) g_mod->ui_node_on_click(g_nodes.right, arrow_click, reinterpret_cast<void*>(intptr_t{1}), &id);
    KyubuUiTransform size = {};
    size.size = sizeof size;
    size.fields = KY_UI_SIZE;
    size.width = kPanelW;
    size.height = kPanelH;
    g_mod->ui_node_transform_set(g_nodes.frame, size);
    const KyubuResult r = g_mod->ui_widget_create(0, panel_draw, nullptr, &g_nodes.text, &id);
    if (r != KY_OK) g_mod->warn("freecam: no text widget (result %d)", static_cast<int>(r));
    g_mod->info("freecam: panel made (arrows %.0f x %.0f)", g_arrow_w, g_arrow_h);
}

// The game's cursor is a child of the root made before our nodes, so they would draw over it: it is the one that stands at
// the mouse. Moved to the end of the root's children, it is drawn last again.
void raise_cursor() {
    if (g_mouse_x < 0) return;
    KyubuUiNode child = {};
    child.size = sizeof child;
    for (uint32_t i = 0; g_mod->api()->ui_node_child(g_mod->handle(), 0, i, &child) == KY_OK; ++i) {
        if (child.node == g_nodes.frame || child.node == g_nodes.left || child.node == g_nodes.right || child.node == g_nodes.text) continue;
        KyubuUiTransform t;
        if (child.name[0] || !(child.flags & KY_UI_NODE_VISIBLE) || !transform(child.node, t) || !(t.fields & KY_UI_ANCHOR)) continue;
        if (std::fabs(t.x - g_mouse_x) > 1.0f || std::fabs(t.y - g_mouse_y) > 1.0f) continue;
        g_cursor_raised = g_mod->ui_node_set_parent(child.node, 0) == KY_OK;
        g_mod->info("freecam: cursor raised (root child %u)", i);
        return;
    }
}

void panel_frame(double ms) {
    if (g_menu) g_panel_open = false;   // a menu of the game's takes the screen
    if (g_panel_open && !g_made) make_panel();
    if (!g_nodes.frame) return;
    const double was = g_progress;
    g_progress = freecam::slide(g_progress, g_panel_open, ms);
    if (g_progress == 1.0 && was < 1.0) g_mod->info("freecam: panel in");
    KyubuRenderData render = {};
    const bool sized = g_mod->render_get(&render) == KY_OK;
    g_shown = sized && g_in_world && g_progress > 0.0;
    set_visible(g_nodes.frame, g_shown);
    set_visible(g_nodes.left, g_shown);
    set_visible(g_nodes.right, g_shown);
    set_visible(g_nodes.text, g_shown);
    if (!g_shown) return;
    const float home = static_cast<float>(render.width) - kPanelW - kMargin;
    const float away = kPanelW + kMargin + 10.0f;
    g_x = std::floor(home + static_cast<float>(1.0 - freecam::ease(g_progress)) * away);
    g_y = std::min(kTop, std::max(0.0f, std::floor((static_cast<float>(render.height) - kPanelH) * 0.5f)));
    put(g_nodes.frame, g_x, g_y);
    put(g_nodes.left, std::floor(g_x + kArrowIn - g_arrow_w * 0.5f), std::floor(g_y + kArrowMid - g_arrow_h * 0.5f));
    put(g_nodes.right, std::floor(g_x + kPanelW - kArrowIn - g_arrow_w * 0.5f), std::floor(g_y + kArrowMid - g_arrow_h * 0.5f));
    if (g_panel_open && !g_cursor_raised) raise_cursor();
}

// ---- each frame, before the game's update --------------------------------------------------------------------------------
void fly_frame(uint8_t* gc, double seconds) {
    auto held = [gc](size_t at) { return gc[at] != 0 ? 1 : 0; };
    if (!g_menu) {   // typing in the chat line does not fly
        freecam::Steer s;
        s.ahead = held(kW) - held(kS);
        s.right = held(kD) - held(kA);
        s.up = held(kSpace) - held(kControl);
        g_free = freecam::fly(g_free, s, rotation(gc)[2], g_speed, seconds);
    }
    // the player stands: the movement and action keys always, the buttons and ability keys while no menu needs them
    std::memset(gc + kW, 0, kShift2 - kW + 1);
    gc[kQ] = 0;
    if (!g_menu) std::memset(gc + kLeftButton, 0, kMiddleButton - kLeftButton + 1);
}

void text_fx_frame() {
    const bool hide = g_in_world && g_hud_hidden && !g_menu;   // the floating texts are not under the HUD root
    if (!hide && !g_text_fx_hidden) return;
    KyubuUiNode fx;
    if (!game_node("text_fx", fx)) return;
    set_visible(fx.node, !hide);
    g_text_fx_hidden = hide;
}

void frame(KyubuEvent& ev) {
    const KyubuFrameData* d = kyubu::Mod::data<KyubuFrameData>(ev);
    const double ms = d ? std::clamp(d->dt, 0.0, 100.0) : 0.0;
    uint8_t* gc = controller();
    KyubuCreature me = 0;
    const bool in_world = gc && g_mod->creature_player(me) == KY_OK && me;
    if (!in_world && g_in_world) reset_world();
    g_in_world = in_world;
    if (in_world) {
        if (g_typed) {
            g_typed = false;
            KyubuCreatureInfo info = {};
            info.size = sizeof info;
            if (g_mod->creature_get(me, info) == KY_OK) begin_path(gc, info.body_yaw);
        }
        if (g_mode == Mode::Path) path_frame(ms / 1000.0);
        if (g_mode == Mode::Freecam) fly_frame(gc, ms / 1000.0);
        if (g_mode == Mode::Scenery) g_orbit_yaw = freecam::wrap_degrees(g_orbit_yaw + freecam::orbit_speed(g_speed) * ms / 1000.0);
        if (over_panel()) gc[kLeftButton] = gc[kRightButton] = gc[kMiddleButton] = 0;
    }
    text_fx_frame();
    panel_frame(ms);
}

// ---- the player's input ---------------------------------------------------------------------------------------------------
void on_key(KyubuEvent& ev) {
    const KyubuKeyData* d = kyubu::Mod::data<KyubuKeyData>(ev);
    if (!d || !d->down || !g_in_world) return;
    if (d->vk == VK_F3 || d->vk == VK_F4) {
        if (GetKeyState(VK_MENU) < 0) return;   // Alt+F4 stays Windows'
        if (GetKeyState(VK_CONTROL) < 0 && g_mode != Mode::Freecam) return;   // Ctrl+F3 is another's; flying down holds Ctrl
        g_mod->cancel(ev);
        if (d->repeat) return;
        if (d->vk == VK_F3) {
            g_hud_hidden = !g_hud_hidden;
            g_mod->info("freecam: HUD %s", g_hud_hidden ? "hidden" : "shown");
        } else if (g_panel_open || !g_menu) {
            g_panel_open = !g_panel_open;
            g_cursor_raised = false;
            g_mod->info("freecam: panel %s", g_panel_open ? "open" : "closed");
        }
    } else if (d->vk == VK_ESCAPE && g_panel_open) {
        g_panel_open = false;
        g_mod->cancel(ev);
        g_mod->info("freecam: panel closed");
    } else if (d->vk == VK_ESCAPE && g_mode == Mode::Path && !g_menu) {
        g_mod->cancel(ev);
        set_mode(Mode::Default);
    } else if (d->vk == 'G' && g_mode == Mode::Freecam && !g_menu) {
        g_mod->cancel(ev);   // the glider and the boat are the player's movement too
    }
}

void on_mouse_button(KyubuEvent& ev) {
    const KyubuMouseButtonData* d = kyubu::Mod::data<KyubuMouseButtonData>(ev);
    if (!d) return;
    g_mouse_x = d->x, g_mouse_y = d->y;
    if (!g_panel_open || !over_panel()) return;
    if (d->down && !over_arrow()) g_mod->cancel(ev);   // the arrows are the game's buttons: their press is theirs
    if (d->button != 0) return;
    const int at = hit();
    if (d->down) {
        g_pressed = at;
        return;
    }
    if (at != kHitNone && at == g_pressed) {
        if (at >= kHitBlock) set_speed(at - kHitBlock + 1);
        else set_mode(static_cast<Mode>(at));
    }
    g_pressed = kHitNone;
}
void on_mouse_move(KyubuEvent& ev) {
    const KyubuMouseMoveData* d = kyubu::Mod::data<KyubuMouseMoveData>(ev);
    if (d) g_mouse_x = d->x, g_mouse_y = d->y;
}
void on_wheel(KyubuEvent& ev) {
    const KyubuMouseWheelData* d = kyubu::Mod::data<KyubuMouseWheelData>(ev);
    if (!d || !g_in_world || g_menu || g_mode == Mode::Default) return;
    g_mod->cancel(ev);   // the game's own zoom keeps its place for when the camera is its own again
    if (g_mode == Mode::Scenery) {
        g_distance = freecam::zoom(g_distance, d->delta);
        g_mod->info("freecam: distance %.0f", g_distance);
    }
}

// ---- install --------------------------------------------------------------------------------------------------------------
struct Site {
    const char* name;
    KyubuMidHookFn fn;
    uint8_t bytes[6];
};

void install(kyubu::Mod& m) {
    const Site sites[] = {
        {"cube::GameController::cameraViewMatrixSite", view_site, {0x8D, 0x8F, 0x2C, 0x02, 0x00, 0x00}},
        {"cube::GameController::cameraRotationBlendSite", restore_site, {0x8D, 0x87, 0xB0, 0x01, 0x00, 0x00}},
        {"cube::GameController::hudVisibleSite", hud_site, {0x89, 0x14, 0x88, 0x8B, 0x87, 0xA0}},
    };
    g_controller_global = m.symbol("cube::game_controller");
    bool found = g_controller_global != 0 && m.symbol("cube::GameController::isCursorVisible") != 0;
    for (const Site& s : sites) {
        const uintptr_t at = m.symbol(s.name);
        found = found && at && std::memcmp(reinterpret_cast<const void*>(at), s.bytes, sizeof s.bytes) == 0;
    }
    if (!found) return m.warn("freecam: the game's code is not the expected build: nothing is changed");
    for (const Site& s : sites) {
        KyubuId id = 0;
        const KyubuResult r = m.api()->hook_mid(m.handle(), m.symbol(s.name), s.fn, nullptr, &id);
        if (r != KY_OK) return m.warn("freecam: %s could not be hooked (result %d)", s.name, static_cast<int>(r));
    }
    KyubuId id = 0;
    const KyubuResult r = m.api()->hook_symbol(m.handle(), "cube::GameController::isCursorVisible", reinterpret_cast<void*>(&cursor_hook), 0,
                                               reinterpret_cast<void**>(&g_cursor_next), &id);
    if (r != KY_OK) return m.warn("freecam: the cursor test could not be hooked (result %d)", static_cast<int>(r));
    m.on("frame.begin", frame);
    m.on("input.key", on_key);
    m.on("input.mouse_button", on_mouse_button);
    m.on("input.mouse_move", on_mouse_move);
    m.on("input.mouse_wheel", on_wheel);
    if (m.api()->register_command(m.handle(), "freecam:path",
                                  "swoop | stop | time=5; x=..; y=..; z=..; pitch=..; yaw=..; roll=..  (no argument: how)", path_command,
                                  nullptr) != KY_OK)
        m.warn("freecam: no console command freecam:path");
    m.info("freecam: loaded");
}

}  // namespace

struct Freecam {
    explicit Freecam(kyubu::Mod& m) : mod(m) {
        if (m.side() != KY_SIDE_CLIENT) return;
        KyubuHostInfo host{};
        host.size = sizeof host;
        if (m.api()->host_info(&host) == KY_OK && host.host == KY_HOST_SERVER) return;
        g_mod = &m;
        install(m);
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("freecam", KY_SIDE_CLIENT, Freecam)
