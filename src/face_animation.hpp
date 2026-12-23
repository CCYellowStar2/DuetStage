#pragma once

#include "../common/face_presets.hpp"
#include <chrono>
#include <cmath>

namespace duet_stage::face_animation {
namespace face = anomaly::plugins::face;

struct Key {
    int tick;
    face::Look pose;
    float tremor, breath;
};

struct Sequence {
    const char *key, *label;
    float duration, tremorRate;
    std::array<Key, 8> keys;

    face::Values Sample(double elapsed, std::uint32_t supported) const noexcept {
        const float seconds = static_cast<float>(std::fmod(elapsed, duration));
        const float tick = seconds * 100 / duration;
        size_t next = 1;
        while (next + 1 < keys.size() && tick >= keys[next].tick) ++next;
        const auto &a = keys[next - 1];
        const auto &b = keys[next];
        const float t = (tick - a.tick) / (b.tick - a.tick);
        const auto blend = [u = t * t * (3 - 2 * t)](float x, float y) {
            return std::lerp(x, y, u);
        };

        // Interpolate before the nonlinear eyelid and mouth conversions.
        face::Look pose{};
        for (const auto field : {&face::Look::lids, &face::Look::lower, &face::Look::brows,
                                 &face::Look::furrow, &face::Look::gaze, &face::Look::iris,
                                 &face::Look::flush, &face::Look::open, &face::Look::round,
                                 &face::Look::corner, &face::Look::width, &face::Look::jaw})
            pose.*field = blend(a.pose.*field, b.pose.*field);
        pose.gaze += 0.045f * blend(a.tremor, b.tremor) * std::sin(seconds * tremorRate * 16.7f);
        pose.open += 0.025f * blend(a.breath, b.breath) * std::sin(seconds * 4.5f);
        pose.open = (std::min)(pose.open, 100.f - 0.3f * pose.jaw);
        return pose.Resolve(supported);
    }
};

// EK::Face::animation as percentages. The stage IPC has no tongue or convergence controls.
// Tick, {lids, lower, brows, furrow, gaze, iris, flush, open, round, corner, width, jaw}, tremor, breath.
inline constexpr std::array sequences{
    Sequence{"sequence.blink", "Blink", 3.4f, 1.0f, {{
        {0, {20, 12, 0, -18, 16, 0, 33, 15, 0, 17, 12, 0}, 0, 0},
        {26, {14, 12, 0, -18, 30, 0, 33, 15, 0, 17, 12, 0}, 16, 0},
        {35, {27, 12, 6, -18, 19, 0, 33, 15, 0, 17, 12, 0}, 16, 0},
        {38, {98, 1.5f, 6, -18, 11, 0, 33, 15, 0, 17, 12, 0}, 0, 0},
        {43, {8, 12, 12, -18, 20, 0, 33, 15, 0, 17, 12, 0}, 16, 0},
        {50, {38, 12, 4, -18, 20, 0, 33, 15, 0, 22, 12, 0}, 16, 0},
        {66, {23, 12, 0, -18, 8, 0, 33, 19, 0, 17, 12, 0}, 0, 0},
        {100, {20, 12, 0, -18, 16, 0, 33, 15, 0, 17, 12, 0}, 0, 0},
    }}},
    Sequence{"sequence.smile", "Growing smile", 2.7f, 1.0f, {{
        {0, {28, 32, 0, -24, 21, 0, 43, 20, 0, 54, 12, 0}, 0, 0},
        {16, {28, 43, 17, -24, 34, 0, 43, 20, 0, 70, 12, 0}, 22, 0},
        {25, {45, 43, 17, -24, 34, 0, 54, 40, 0, 76, 24, 10}, 22, 44},
        {32, {67, 43, 9, -24, 34, 0, 54, 29, 0, 76, 24, 10}, 0, 44},
        {41, {39, 39, 17, -24, 34, 0, 54, 35, 0, 76, 24, 10}, 22, 44},
        {54, {48, 43, 17, -24, 17, 0, 43, 24, 0, 61, 12, 0}, 22, 0},
        {77, {19, 32, 0, -24, 29, 0, 43, 26, 0, 58, 12, 0}, 0, 0},
        {100, {28, 32, 0, -24, 21, 0, 43, 20, 0, 54, 12, 0}, 0, 0},
    }}},
    Sequence{"sequence.surprise", "Startled", 2.3f, 1.4f, {{
        {0, {12, 0, 48, -21, 18, 34, 42, 51, 71, 0, -16, 12}, 0, 0},
        {10, {2, 0, 68, -21, 33, 48, 42, 51, 71, 0, -16, 12}, 48, 0},
        {22, {2, 0, 68, -21, 33, 48, 53, 69, 61, 0, -16, 23}, 48, 63},
        {33, {33, 0, 38, -21, 33, 48, 53, 58, 61, 0, -16, 23}, 48, 63},
        {40, {6, 0, 48, -21, 27, 34, 42, 51, 71, 0, -16, 12}, 64, 0},
        {55, {19, 0, 48, -21, 27, 34, 42, 62, 57, 0, -16, 12}, 64, 46},
        {79, {25, 0, 40, -21, 11, 34, 42, 47, 71, 0, -16, 12}, 0, 0},
        {100, {12, 0, 48, -21, 18, 34, 42, 51, 71, 0, -16, 12}, 0, 0},
    }}},
    Sequence{"sequence.breathing", "Breathing", 3.8f, 1.0f, {{
        {0, {42, 11, 0, -27, 30, 0, 40, 26, 32, 9, 0, 0}, 0, 0},
        {16, {32, 11, 13, -27, 38, 0, 40, 36, 32, 9, 0, 7}, 15, 40},
        {32, {47, 11, 13, -27, 38, 0, 40, 49, 22, 9, 0, 17}, 15, 62},
        {39, {61, 11, 6, -27, 38, 0, 47, 49, 22, 9, 0, 17}, 15, 62},
        {51, {76, 11, 6, -27, 21, 0, 47, 41, 22, 9, 0, 12}, 15, 62},
        {70, {62, 11, 0, -27, 30, 0, 40, 32, 44, 9, 0, 0}, 0, 36},
        {88, {47, 11, 0, -27, 24, 0, 40, 22, 32, 9, 0, 0}, 0, 0},
        {100, {42, 11, 0, -27, 30, 0, 40, 26, 32, 9, 0, 0}, 0, 0},
    }}},
    Sequence{"sequence.climax", "Climax", 1.9f, 2.6f, {{
        {0, {57, 19, 29, -53, 78, 35, 79, 71, 13, -5, 0, 21}, 0, 0},
        {14, {38, 19, 43, -53, 87, 35, 79, 71, 13, -5, 0, 21}, 69, 61},
        {24, {96, 3, 16, -66, 78, 35, 86, 64, 13, -17, 0, 21}, 0, 0},
        {34, {31, 22, 43, -53, 94, 49, 88, 84, 13, -5, 0, 32}, 96, 78},
        {46, {73, 19, 29, -53, 78, 35, 79, 70, 13, -5, 0, 21}, 44, 64},
        {56, {47, 22, 35, -53, 86, 49, 88, 77, 13, 4, 0, 32}, 96, 78},
        {73, {64, 19, 19, -53, 78, 35, 79, 74, 13, -5, 0, 21}, 44, 64},
        {100, {57, 19, 29, -53, 78, 35, 79, 71, 13, -5, 0, 21}, 0, 0},
    }}},
    Sequence{"sequence.ahegao", "Ahegao", 2.1f, 1.9f, {{
        {0, {41, 17, 31, -53, 89, 51, 85, 82, 3.5f, 22, 13, 30}, 0, 0},
        {12, {61, 17, 24, -53, 89, 51, 85, 76.5f, 3.5f, 22, 13, 30}, 65, 38},
        {21, {30, 17, 41, -53, 96, 51, 85, 88, 3.5f, 22, 13, 34}, 86, 62},
        {28, {39, 23, 41, -53, 96, 51, 89, 85, 3.5f, 29, 13, 31}, 86, 62},
        {40, {72, 11, 24, -53, 82, 51, 85, 79, 3.5f, 14, 13, 30}, 65, 38},
        {48, {35, 23, 34, -53, 91, 51, 89, 84, 3.5f, 29, 13, 31}, 74, 62},
        {73, {53, 17, 25, -53, 83, 51, 85, 78, 3.5f, 22, 13, 30}, 43, 55},
        {100, {41, 17, 31, -53, 89, 51, 85, 82, 3.5f, 22, 13, 30}, 0, 0},
    }}},
};

using Clock = std::chrono::steady_clock;

struct Playback {
    size_t sequence{};  // One-based. Zero selects the saved static expression.
    bool paused{};
    double cursor{};
    Clock::time_point started{};
    bool followBody{true};

    bool operator==(const Playback &) const = default;
    bool Running() const { return sequence && !paused; }
    void Start(size_t index, Clock::time_point now) {
        *this = {index + 1, false, 0, now, followBody};
    }
    double Seconds(Clock::time_point now, double bodyPhase) const {
        if (paused) return cursor;
        if (followBody) return bodyPhase * sequences[sequence - 1].duration;
        const auto elapsed = std::chrono::duration<double>(now - started).count();
        return cursor + (std::max)(0.0, elapsed);
    }
    void ToggleFollow(Clock::time_point now, double bodyPhase) {
        // Resume the independent clock at the visible pose when detaching.
        if (followBody && !paused) {
            cursor = Seconds(now, bodyPhase);
            started = now;
        }
        followBody = !followBody;
    }
    void Toggle(Clock::time_point now, double bodyPhase) {
        cursor = std::fmod(Seconds(now, bodyPhase), sequences[sequence - 1].duration);
        started = now;
        paused = !paused;
    }
    face::Values Sample(std::uint32_t supported, Clock::time_point now, double bodyPhase) const {
        return sequences[sequence - 1].Sample(Seconds(now, bodyPhase), supported);
    }
};
} // namespace duet_stage::face_animation
