// The camera's arithmetic: no game access, so its tests build it as it is.
// Places are in blocks, angles are the game's camera angles in degrees: pitch (90 is level, more looks down), roll, yaw.
#pragma once

#include <algorithm>
#include <cmath>

namespace freecam {

struct Vec3 {
    double x = 0, y = 0, z = 0;
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    double length() const { return std::sqrt(x * x + y * y + z * z); }
};

enum class Mode { Default, Freecam, Locked, Follow, Scenery, Path };
constexpr int kModes = 5;   // the panel's rows: Path is started from the console

constexpr int kSpeedMin = 1, kSpeedMax = 10, kSpeedStart = 5;
constexpr double kSceneryNear = 3.0, kSceneryFar = 140.0;    // the game's own zoom ends at 14 blocks
constexpr float kSceneryPitchMax = 175.0f;

constexpr double kRadians = 3.14159265358979323846 / 180.0;

// where the camera looks, for its pitch and yaw (the game's convention; the roll is always 0 here)
inline Vec3 forward(float pitch, float yaw) {
    const double p = pitch * kRadians, w = yaw * kRadians;
    return {std::sin(p) * std::sin(w), -std::sin(p) * std::cos(w), std::cos(p)};
}

// blocks a second of the flying camera, and degrees a second of the scenery's turn
inline double fly_speed(int speed) { return 3.0 * std::pow(1.4, speed - 1); }
inline double orbit_speed(int speed) { return 1.2 * speed; }

// the keys held: each of the three is -1, 0 or 1
struct Steer {
    int ahead = 0, right = 0, up = 0;
};

// One step of the free camera: ahead and right stay level whatever the pitch, as the game's own building cursor moves.
inline Vec3 fly(const Vec3& at, const Steer& s, float yaw, int speed, double seconds) {
    const double w = yaw * kRadians;
    const Vec3 ahead = {std::sin(w), -std::cos(w), 0}, right = {-std::cos(w), -std::sin(w), 0}, up = {0, 0, 1};
    Vec3 d = ahead * s.ahead + right * s.right + up * s.up;
    const double n = d.length();
    if (n <= 0) return at;
    return at + d * (fly_speed(speed) * seconds / n);   // diagonals are no faster
}

// The scenery camera's pitch: the player's, but never so level that the ground comes between. The farther it stands, the
// more it looks down: from 10 degrees below level up close to 40 from 80 blocks on.
inline float scenery_pitch(float own, double distance) {
    const float least = 100.0f + 30.0f * static_cast<float>(std::clamp(distance / 80.0, 0.0, 1.0));
    return std::clamp(own, least, kSceneryPitchMax);
}

// where the scenery camera stands: `distance` behind the focus along its own line of sight
inline Vec3 orbit(const Vec3& focus, float pitch, float yaw, double distance) { return focus - forward(pitch, yaw) * distance; }

inline double wrap_degrees(double a) {
    a = std::fmod(a, 360.0);
    return a < 0 ? a + 360.0 : a;
}

// the scenery distance after the wheel turned by `delta` (120 a notch, forward is positive and comes nearer)
inline double zoom(double distance, int delta) {
    return std::clamp(distance * std::pow(1.15, -delta / 120.0), kSceneryNear, kSceneryFar);
}

// The panel's slide: one progress value from 0 (away) to 1 (shown), so a key pressed midway turns it round where it is.
constexpr double kSlideMs = 250.0;
inline double slide(double progress, bool open, double ms) { return std::clamp(progress + (open ? ms : -ms) / kSlideMs, 0.0, 1.0); }
inline double ease(double p) { return 1.0 - (1.0 - p) * (1.0 - p) * (1.0 - p); }

}  // namespace freecam
