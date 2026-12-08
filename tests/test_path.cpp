#include "doctest.h"

#include "path.hpp"

using namespace freecam;

namespace {
bool near_to(const Vec3& a, const Vec3& b) { return (a - b).length() < 1e-6; }
PathPose at(const std::string& text, double t, const Vec3& start = {}) {
    CameraPath path;
    std::string error;
    REQUIRE_MESSAGE(path.compile(text, error), error);
    PathPose pose;
    REQUIRE(path.sample(t, start, pose));
    return pose;
}
std::string refusal(const std::string& text) {
    CameraPath path;
    std::string error;
    CHECK_FALSE(path.compile(text, error));
    return error;
}
}  // namespace

TEST_CASE("the formula's arithmetic") {
    CHECK(at("x=1+2*3^2-4/2", 0).at.x == doctest::Approx(17));
    CHECK(at("x=-2^2", 0).at.x == doctest::Approx(-4));
    CHECK(at("x=2^-1", 0).at.x == doctest::Approx(0.5));
    CHECK(at("x=(1+2)*3", 0).at.x == doctest::Approx(9));
    CHECK(at("x=sin(90)+cos(180)", 0).at.x == doctest::Approx(0).epsilon(1e-9));   // degrees
    CHECK(at("x=lerp(10,20,0.25); y=clamp(9,0,5); z=max(min(1,2),0)", 0).at.x == doctest::Approx(12.5));
    CHECK(at("x=smooth(0.5)+easein(0.5)+easeout(0.5)+smooth(7)", 0).at.x == doctest::Approx(0.5 + 0.125 + 0.875 + 1));
    CHECK(at("x=bezier(0,0,8,8,0.5)", 0).at.x == doctest::Approx(4));
    CHECK(at(" Time = 4 ; X = T * 2 ; Y = U ;", 2).at.x == doctest::Approx(4));
    CHECK(at("time=4; y=u", 9).at.y == doctest::Approx(1));
}

TEST_CASE("what is left out stays where the camera was and looks at the player") {
    const PathPose p = at("roll=15", 1, {3, -4, 5});
    CHECK(near_to(p.at, {3, -4, 5}));
    CHECK(p.roll == doctest::Approx(15));
    CHECK(p.pitch == doctest::Approx(-45));   // 5 up, 5 away
    const PathPose front = at("x=0; y=5; z=0", 0);
    CHECK(std::fabs(front.yaw) == doctest::Approx(180));
    CHECK(front.pitch == doctest::Approx(0));
    CHECK(at("x=-5; y=0; z=0", 0).yaw == doctest::Approx(90));    // standing left of the player, it looks right
    CHECK(at("x=0; y=5; yaw=lookyaw+10", 0).yaw == doctest::Approx(190));
    CHECK(at("x=cx+1", 0, {2, 0, 0}).at.x == doctest::Approx(3));
    CHECK(at("pitch=-300", 0).pitch == doctest::Approx(-89));
}

TEST_CASE("the player's frame and the game's angles") {
    CHECK(near_to(path_to_world({1, 0, 0}, 0), {1, 0, 0}));    // facing north: right is east
    CHECK(near_to(path_to_world({0, 1, 0}, 0), {0, 1, 0}));
    CHECK(near_to(path_to_world({0, 1, 0}, 90), {-1, 0, 0}));  // facing west
    CHECK(near_to(path_from_world(path_to_world({2, 3, 4}, 73), 73), {2, 3, 4}));
    for (double body : {0.0, 37.0, 245.0}) {
        // a pose that looks at the player looks along the way to them
        const PathPose p = at("x=6; y=7; z=8", 0);
        float a[3];
        path_camera_angles(p, body, a);
        const Vec3 look = forward(a[0], a[2]), want = path_to_world(p.at * -1.0, body) * (1.0 / p.at.length());
        CHECK((look - want).length() < 1e-4);
    }
}

TEST_CASE("the swoop comes down from the sky to in front of the player") {
    const PathPose from = at(kPathSwoop, 0), to = at(kPathSwoop, 5);
    CHECK(near_to(from.at, {0, 24, 35}));
    CHECK(near_to(to.at, {0, 5, 0.5}));
    CHECK(from.pitch < -50);
    CHECK(to.pitch > -10);
}

TEST_CASE("an aim point takes the place of the player") {
    const PathPose ahead = at("x=0; y=5; z=0; ax=0; ay=3; az=0", 0);
    CHECK(ahead.yaw == doctest::Approx(180));
    CHECK(ahead.pitch == doctest::Approx(0));
    const PathPose left = at("x=0; y=5; z=0; ax=-3; ay=0; az=0", 0);
    CHECK(left.yaw == doctest::Approx(std::atan2(-3.0, -5.0) / kRadians));
    CHECK(left.pitch == doctest::Approx(0));
    const PathPose up = at("x=0; y=5; z=0; ax=0; ay=0; az=5", 0);
    CHECK(up.yaw == doctest::Approx(180));
    CHECK(up.pitch == doctest::Approx(45));
    CHECK(at("ax=0; ay=0; az=5; pitch=10", 0).pitch == doctest::Approx(10));          // an angle given wins
    CHECK(at("ax=0; ay=0; az=5; yaw=lookyaw+10", 0).yaw == doctest::Approx(190));
    // an aim that is no number leaves the pose alone, as any other value does
    CameraPath path;
    std::string error;
    REQUIRE(path.compile("x=0; y=5; ax=1/0", error));
    PathPose pose;
    pose.at.x = 42;
    CHECK_FALSE(path.sample(0, {}, pose));
    CHECK(pose.at.x == 42);
}

TEST_CASE("the show sweeps over the front, bobbing, its face on a point ahead") {
    const double side = 7.0 * std::sin(60.0 * kRadians);   // where the sweep turns round: 60 degrees off dead front
    const PathPose start = at(kPathShow, 0);
    CHECK(near_to(start.at, {0, 7, 0.5}));
    CHECK(near_to(at(kPathShow, 7.5).at, {side, 3.5, 0.5}));    // the right of the sweep
    CHECK(near_to(at(kPathShow, 15).at, {0, 7, 0.5}));         // back to the middle of the front
    CHECK(near_to(at(kPathShow, 22.5).at, {-side, 3.5, 0.5})); // the left of the sweep
    CHECK(near_to(at(kPathShow, 30).at, {0, 7, 0.5}));
    CHECK(std::hypot(at(kPathShow, 3).at.x, at(kPathShow, 3).at.y) == doctest::Approx(7));
    CHECK(start.pitch == doctest::Approx(std::atan2(-0.5, 6.0) / kRadians));   // 1 ahead, below the camera
    // the player stays near the middle of the picture, and the camera never goes behind them
    for (double t = 0; t <= 30.0; t += 1.0) {
        const PathPose p = at(kPathShow, t);
        CHECK(p.at.y >= 0.0);
        float a[3];
        path_camera_angles(p, 0, a);
        const Vec3 look = forward(a[0], a[2]), to_player = p.at * -1.0;
        const double cosine = (look.x * to_player.x + look.y * to_player.y + look.z * to_player.z) / to_player.length();
        CHECK(cosine > std::cos(35.0 * kRadians));
    }
}

TEST_CASE("a formula that does not read says why") {
    CHECK(refusal("") == "the formula is empty");
    CHECK(refusal("x=1; x=2") == "'x' is given twice");
    CHECK(refusal("ax=1; ax=2") == "'ax' is given twice");
    CHECK(refusal("fov=2").find("cannot be set") != std::string::npos);
    CHECK(refusal("x=speed") == "unknown name 'speed'");
    CHECK(refusal("x=foo(1)") == "unknown function 'foo'");
    CHECK(refusal("x=lerp(1,2)") == "lerp takes 3 values");
    CHECK(refusal("x=(1+2") == "a ')' is missing");
    CHECK(refusal("x=2u").find("operator is missing") != std::string::npos);
    CHECK(refusal("x=1+") == "the formula ends too soon");
    CHECK(refusal("time=t") == "time must be a plain number");
    CHECK(refusal("time=0").find("seconds") != std::string::npos);
    CHECK(refusal("x=lookyaw").find("only work") != std::string::npos);
    CHECK(refusal("swoop").find("name=formula") != std::string::npos);
    CHECK(refusal("x=" + std::string(200, '(') + "1").find("deeply") != std::string::npos);
    CHECK(refusal("x=" + std::string(200, '-') + "1").find("deeply") != std::string::npos);
}

TEST_CASE("a value that is not a number leaves the pose alone") {
    CameraPath path;
    std::string error;
    REQUIRE(path.compile("x=1/t", error));
    PathPose pose;
    pose.at.x = 42;
    CHECK_FALSE(path.sample(0, {}, pose));
    CHECK(pose.at.x == 42);
}
