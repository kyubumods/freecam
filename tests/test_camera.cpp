#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "camera.hpp"

using namespace freecam;

namespace {
bool close_to(const Vec3& a, const Vec3& b) { return (a - b).length() < 1e-6; }
}  // namespace

TEST_CASE("forward follows the game's angles") {
    CHECK(close_to(forward(90, 180), {0, 1, 0}));    // level
    CHECK(close_to(forward(90, 0), {0, -1, 0}));
    CHECK(close_to(forward(180, 77), {0, 0, -1}));   // straight down, whatever the yaw
    CHECK(forward(120, 40).z < 0);               // more than 90 looks down
}

TEST_CASE("the keys fly the way the camera faces, level, diagonals no faster") {
    const double v = fly_speed(5);
    CHECK(close_to(fly({}, {1, 0, 0}, 180, 5, 1.0), {0, v, 0}));    // ahead
    CHECK(close_to(fly({}, {0, 1, 0}, 180, 5, 1.0), {v, 0, 0}));    // right
    CHECK(close_to(fly({}, {0, 0, -1}, 180, 5, 1.0), {0, 0, -v}));  // down
    CHECK(fly({}, {1, 1, 1}, 33, 5, 1.0).length() == doctest::Approx(v));
    CHECK(close_to(fly({1, 2, 3}, {}, 33, 5, 1.0), {1, 2, 3}));
    CHECK(fly_speed(kSpeedMin) < fly_speed(kSpeedMax));
}

TEST_CASE("the scenery camera looks at the focus from the distance asked") {
    const Vec3 focus{100, 200, 30};
    const Vec3 at = orbit(focus, 120, 45, 40);
    CHECK((focus - at).length() == doctest::Approx(40));
    CHECK(close_to(at + forward(120, 45) * 40, focus));
    CHECK(at.z > focus.z);   // looking down, it stands above
}

TEST_CASE("the scenery camera looks further down the farther it stands, and the player may tilt it further") {
    CHECK(scenery_pitch(90, 3) < scenery_pitch(90, 40));
    CHECK(scenery_pitch(90, 80) == 130);
    CHECK(scenery_pitch(90, 140) == 130);
    CHECK(scenery_pitch(150, 140) == 150);
    CHECK(scenery_pitch(180, 10) == kSceneryPitchMax);
}

TEST_CASE("the wheel zooms between its ends") {
    CHECK(zoom(20, 120) < 20);
    CHECK(zoom(20, -120) > 20);
    CHECK(zoom(139, -1200) == kSceneryFar);
    CHECK(zoom(4, 1200) == kSceneryNear);
    CHECK(kSceneryFar == 140);
}

TEST_CASE("the slide takes 250 ms and turns round midway") {
    CHECK(slide(0, true, 250) == 1);
    CHECK(slide(0, true, 125) == 0.5);
    CHECK(slide(0.5, false, 125) == 0);
    CHECK(slide(0, false, 16) == 0);
    CHECK(ease(0) == 0);
    CHECK(ease(1) == 1);
    CHECK(ease(0.5) > 0.5);
    CHECK(wrap_degrees(-10) == 350);
}
