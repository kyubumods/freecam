// The camera path typed into the console: its formula is read once and sampled every frame. No game access, so
// its tests build it as it is.
//
//   time=5; x=0; y=lerp(24,5,smooth(u)); z=lerp(35,0.5,easeout(u)); ax=0; ay=2; az=1
//
// Places are in blocks from the player's head: x to their right, y ahead of them, z up, by the way they faced when the
// path began. Angles are in degrees: pitch up from level, yaw to the right of the player's facing, roll (the picture
// turns clockwise). ax ay az aim the camera at a point, in the same frame. What is left out keeps its default: the
// place stays where the camera stood, the angles look at the player (or at that point).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "camera.hpp"

namespace freecam {

constexpr double kPathSeconds = 5.0, kPathShortest = 0.1, kPathLongest = 600.0;
constexpr double kPathReach = 1000.0;        // blocks from the player, each way
constexpr size_t kPathLongestText = 1000;    // keeps the reader's recursion bounded
constexpr const char* kPathSwoop = "time=5; x=0; y=lerp(24,5,smooth(u)); z=lerp(35,0.5,easeout(smooth(u)))";
// A camera show: a slow sweep over the player's front, right to left and back every 30 s, rising and falling every
// 15 s, its face kept on a point a little in front of the player's head. It stands well back and turns no further than
// 60 degrees either side of dead front. It runs for 10 minutes, long enough to be stopped by hand.
constexpr const char* kPathShow =
    "time=600; x=7*sin(60*sin(12*t)); y=7*cos(60*sin(12*t)); z=0.5+0.9*sin(24*t); ax=0; ay=1; az=0";

struct PathPose {
    Vec3 at;                              // right, ahead, up of the player's head
    double pitch = 0, yaw = 180, roll = 0;   // yaw 180 looks back the way the player faces
};

// body_yaw is the creature's facing, degrees counter-clockwise from north (+y): its facing vector is (-sin, cos).
inline Vec3 path_to_world(const Vec3& p, double body_yaw) {
    const double s = std::sin(body_yaw * kRadians), c = std::cos(body_yaw * kRadians);
    return {c * p.x - s * p.y, s * p.x + c * p.y, p.z};
}
inline Vec3 path_from_world(const Vec3& w, double body_yaw) {
    const double s = std::sin(body_yaw * kRadians), c = std::cos(body_yaw * kRadians);
    return {c * w.x + s * w.y, -s * w.x + c * w.y, w.z};
}
// the game's camera angles for a pose: pitch (90 is level, more looks down), roll, yaw
inline void path_camera_angles(const PathPose& p, double body_yaw, float out[3]) {
    out[0] = static_cast<float>(90.0 - p.pitch);
    out[1] = static_cast<float>(wrap_degrees(p.roll));
    out[2] = static_cast<float>(wrap_degrees(body_yaw + 180.0 - p.yaw));
}

class CameraPath {
public:
    // false, with `error` saying why, when the text does not read
    bool compile(const std::string& text, std::string& error) {
        *this = CameraPath();
        error_.clear();
        if (text.size() > kPathLongestText) error_ = "the formula is too long";
        std::string lower = text;
        for (char& c : lower)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        size_t from = 0;
        bool any = false;
        while (error_.empty() && from <= lower.size()) {
            size_t to = lower.find(';', from);
            if (to == std::string::npos) to = lower.size();
            const std::string part = lower.substr(from, to - from);
            from = to + 1;
            if (part.find_first_not_of(" \t\r\n") == std::string::npos) continue;
            setting(part);
            any = true;
        }
        if (error_.empty() && !any) error_ = "the formula is empty";
        error = error_;
        return error_.empty();
    }

    double seconds() const { return seconds_; }

    // The pose at t seconds; `start` is where the camera stood when the path began (cx cy cz). False, with `out` left
    // alone, when a value is not a number (a division by zero, the root of a negative).
    bool sample(double t, const Vec3& start, PathPose& out) const {
        double vars[kVars] = {};
        vars[kT] = t;
        vars[kU] = std::clamp(t / seconds_, 0.0, 1.0);
        vars[kCx] = start.x, vars[kCy] = start.y, vars[kCz] = start.z;
        const double at[3] = {value(kX, vars, start.x), value(kY, vars, start.y), value(kZ, vars, start.z)};
        for (double v : at)
            if (!std::isfinite(v)) return false;
        PathPose p;
        p.at = {std::clamp(at[0], -kPathReach, kPathReach), std::clamp(at[1], -kPathReach, kPathReach),
                std::clamp(at[2], -kPathReach, kPathReach)};
        const double flat = std::hypot(p.at.x, p.at.y);
        vars[kLookPitch] = std::atan2(-p.at.z, flat) / kRadians;
        // 0.0 - x, not -x: straight ahead of the player then reads 180, never -180
        vars[kLookYaw] = flat < 1e-6 ? 180.0 : std::atan2(0.0 - p.at.x, -p.at.y) / kRadians;
        double pitch = vars[kLookPitch], yaw = vars[kLookYaw];
        if (roots_[kAx] >= 0 || roots_[kAy] >= 0 || roots_[kAz] >= 0) {
            const double aim[3] = {value(kAx, vars, 0.0), value(kAy, vars, 0.0), value(kAz, vars, 0.0)};
            for (double v : aim)
                if (!std::isfinite(v)) return false;
            const double dx = aim[0] - p.at.x, dy = aim[1] - p.at.y, dz = aim[2] - p.at.z;
            const double reach = std::hypot(dx, dy);
            if (reach >= 1e-6) {   // the camera stands on the point: no way to face it, keep looking at the player
                pitch = std::atan2(dz, reach) / kRadians;
                yaw = std::atan2(dx, dy) / kRadians;
            }
        }
        p.pitch = value(kPitch, vars, pitch);
        p.yaw = value(kYaw, vars, yaw);
        p.roll = value(kRoll, vars, 0.0);
        if (!std::isfinite(p.pitch) || !std::isfinite(p.yaw) || !std::isfinite(p.roll)) return false;
        p.pitch = std::clamp(p.pitch, -89.0, 89.0);   // past straight up or down the picture turns over
        out = p;
        return true;
    }

private:
    enum Setting { kX, kY, kZ, kPitch, kYaw, kRoll, kAx, kAy, kAz, kSettings };
    enum Var { kT, kU, kCx, kCy, kCz, kLookPitch, kLookYaw, kVars };
    enum class Op { Number, Variable, Add, Sub, Mul, Div, Pow, Neg, Sin, Cos, Tan, Abs, Sqrt, Min, Max, Clamp, Lerp, Smooth, EaseIn, EaseOut, Bezier };
    struct Node {
        Op op = Op::Number;
        double number = 0;
        int arg[5] = {-1, -1, -1, -1, -1};   // other nodes; arg[0] is the variable's index for Op::Variable
    };

    std::vector<Node> nodes_;
    int roots_[kSettings] = {-1, -1, -1, -1, -1, -1, -1, -1, -1};
    double seconds_ = kPathSeconds;
    bool timed_ = false;
    // only while reading
    std::string error_;
    const char* at_ = nullptr;
    int depth_ = 0;
    bool angle_ = false, constant_ = false;

    // ---- reading --------------------------------------------------------------------------------------------------------
    void fail(const std::string& why) {
        if (error_.empty()) error_ = why;
    }
    void space() {
        while (*at_ == ' ' || *at_ == '\t' || *at_ == '\r' || *at_ == '\n') ++at_;
    }
    bool take(char c) {
        space();
        if (*at_ != c) return false;
        ++at_;
        return true;
    }
    std::string word() {
        space();
        std::string w;
        while ((*at_ >= 'a' && *at_ <= 'z') || *at_ == '_' || (!w.empty() && *at_ >= '0' && *at_ <= '9')) w += *at_++;
        return w;
    }
    int add(const Node& n) {
        nodes_.push_back(n);
        return static_cast<int>(nodes_.size()) - 1;
    }
    int node(Op op, int a = -1, int b = -1) {
        Node n;
        n.op = op;
        n.arg[0] = a;
        n.arg[1] = b;
        return add(n);
    }
    int number(double v) {
        Node n;
        n.number = v;
        return add(n);
    }

    void setting(const std::string& part) {
        static const char* const names[kSettings] = {"x", "y", "z", "pitch", "yaw", "roll", "ax", "ay", "az"};
        at_ = part.c_str();
        depth_ = 0;
        const std::string name = word();
        if (name.empty() || !take('=')) return fail("each part is name=formula, parted by ';' (time x y z pitch yaw roll ax ay az)");
        const bool is_time = name == "time";
        int which = -1;
        for (int i = 0; i < kSettings; ++i)
            if (name == names[i]) which = i;
        if (!is_time && which < 0) return fail("'" + name + "' cannot be set: time x y z pitch yaw roll ax ay az");
        if (is_time ? timed_ : roots_[which] >= 0) return fail("'" + name + "' is given twice");
        angle_ = which >= kPitch && which <= kRoll;
        constant_ = is_time;
        const int root = expression();
        space();
        if (*at_) fail("'" + name + "': an operator is missing before '" + std::string(at_) + "'");
        if (!error_.empty()) return;
        if (is_time) {
            const double none[kVars] = {};
            const double v = eval(root, none);
            if (!(v >= kPathShortest && v <= kPathLongest)) return fail("time is in seconds, from 0.1 to 600");
            seconds_ = v;
            timed_ = true;
        } else {
            roots_[which] = root;
        }
    }

    int expression() {
        if (++depth_ > 64) {
            fail("the formula is nested too deeply");
            return number(0);
        }
        int a = term();
        for (;;) {
            if (take('+')) a = node(Op::Add, a, term());
            else if (take('-')) a = node(Op::Sub, a, term());
            else break;
        }
        --depth_;
        return a;
    }
    int term() {
        int a = signed_value();
        for (;;) {
            if (take('*')) a = node(Op::Mul, a, signed_value());
            else if (take('/')) a = node(Op::Div, a, signed_value());
            else return a;
        }
    }
    int signed_value() {
        if (++depth_ > 64) {
            fail("the formula is nested too deeply");
            return number(0);
        }
        int a;
        if (take('-')) a = node(Op::Neg, signed_value());
        else if (take('+')) a = signed_value();
        else {
            a = primary();
            if (take('^')) a = node(Op::Pow, a, signed_value());   // so -2^2 is -4 and 2^-1 reads
        }
        --depth_;
        return a;
    }
    int primary() {
        space();
        if ((*at_ >= '0' && *at_ <= '9') || *at_ == '.') {
            char* end = nullptr;
            const double v = std::strtod(at_, &end);
            if (end == at_) {
                fail("a number does not read");
                return number(0);
            }
            at_ = end;
            return number(v);
        }
        if (take('(')) {
            const int a = expression();
            if (!take(')')) fail("a ')' is missing");
            return a;
        }
        const std::string name = word();
        if (name.empty()) {
            fail(*at_ ? "'" + std::string(1, *at_) + "' was not expected" : std::string("the formula ends too soon"));
            return number(0);
        }
        if (take('(')) return call(name);
        return variable(name);
    }
    int variable(const std::string& name) {
        static const char* const names[kVars] = {"t", "u", "cx", "cy", "cz", "lookpitch", "lookyaw"};
        if (name == "pi") return number(180.0 * kRadians);
        for (int i = 0; i < kVars; ++i) {
            if (name != names[i]) continue;
            if (constant_) fail("time must be a plain number");
            if (i >= kLookPitch && !angle_) fail("lookpitch and lookyaw only work in pitch, yaw and roll");
            Node n;
            n.op = Op::Variable;
            n.arg[0] = i;
            return add(n);
        }
        fail("unknown name '" + name + "'");
        return number(0);
    }
    int call(const std::string& name) {
        struct Function {
            const char* name;
            Op op;
            int values;
        };
        static const Function functions[] = {{"sin", Op::Sin, 1},       {"cos", Op::Cos, 1},         {"tan", Op::Tan, 1},
                                             {"abs", Op::Abs, 1},       {"sqrt", Op::Sqrt, 1},       {"min", Op::Min, 2},
                                             {"max", Op::Max, 2},       {"clamp", Op::Clamp, 3},     {"lerp", Op::Lerp, 3},
                                             {"smooth", Op::Smooth, 1}, {"easein", Op::EaseIn, 1},   {"easeout", Op::EaseOut, 1},
                                             {"bezier", Op::Bezier, 5}};
        for (const Function& f : functions) {
            if (name != f.name) continue;
            Node n;
            n.op = f.op;
            int count = 0;
            do {
                const int a = expression();
                if (count < 5) n.arg[count] = a;
                ++count;
            } while (error_.empty() && take(','));
            if (!take(')')) fail("a ')' is missing after " + name);
            if (count != f.values) fail(name + " takes " + std::to_string(f.values) + (f.values == 1 ? " value" : " values"));
            return add(n);
        }
        fail("unknown function '" + name + "'");
        return number(0);
    }

    // ---- sampling -------------------------------------------------------------------------------------------------------
    double value(int which, const double* vars, double otherwise) const {
        return roots_[which] < 0 ? otherwise : eval(roots_[which], vars);
    }
    double eval(int index, const double* vars) const {
        const Node& n = nodes_[index];
        if (n.op == Op::Number) return n.number;
        if (n.op == Op::Variable) return vars[n.arg[0]];
        double v[5] = {};
        for (int i = 0; i < 5 && n.arg[i] >= 0; ++i) v[i] = eval(n.arg[i], vars);
        const double s = std::clamp(v[0], 0.0, 1.0);   // the easings' progress
        switch (n.op) {
        case Op::Add: return v[0] + v[1];
        case Op::Sub: return v[0] - v[1];
        case Op::Mul: return v[0] * v[1];
        case Op::Div: return v[0] / v[1];
        case Op::Pow: return std::pow(v[0], v[1]);
        case Op::Neg: return -v[0];
        case Op::Sin: return std::sin(v[0] * kRadians);
        case Op::Cos: return std::cos(v[0] * kRadians);
        case Op::Tan: return std::tan(v[0] * kRadians);
        case Op::Abs: return std::fabs(v[0]);
        case Op::Sqrt: return std::sqrt(v[0]);
        case Op::Min: return std::min(v[0], v[1]);
        case Op::Max: return std::max(v[0], v[1]);
        case Op::Clamp: return std::min(std::max(v[0], v[1]), v[2]);
        case Op::Lerp: return v[0] + (v[1] - v[0]) * v[2];
        case Op::Smooth: return s * s * (3.0 - 2.0 * s);
        case Op::EaseIn: return s * s * s;
        case Op::EaseOut: return ease(s);
        case Op::Bezier: {   // from v[0] to v[3], pulled toward v[1] and v[2], at progress v[4]
            const double p = std::clamp(v[4], 0.0, 1.0), q = 1.0 - p;
            return q * q * q * v[0] + 3.0 * q * q * p * v[1] + 3.0 * q * p * p * v[2] + p * p * p * v[3];
        }
        default: return 0.0;
        }
    }
};

}  // namespace freecam
