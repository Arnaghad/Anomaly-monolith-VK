#pragma once

#include "../sync/xrr_stage10_voice_wire.h"

#include <cstdint>
#include <span>

namespace xrr
{
inline constexpr float voice_radio_low_cut_hz = 400.0f;
inline constexpr float voice_radio_low_cut_full_hz = 800.0f;
inline constexpr float voice_radio_high_cut_hz = 2600.0f;
inline constexpr float voice_radio_high_cut_full_hz = 1700.0f;
inline constexpr float voice_radio_filter_q = 0.9f;
inline constexpr float voice_radio_drive = 6.0f;
inline constexpr float voice_radio_makeup_gain = 0.55f;
inline constexpr float voice_radio_hiss_level = 0.05f;
inline constexpr float voice_radio_hiss_full_level = 0.35f;
inline constexpr float voice_radio_denormal_dither = 1.0e-6f;
inline constexpr float voice_radio_speech_fade_full = 0.5f;
inline constexpr float voice_radio_crackle_per_sec_full = 30.0f;
inline constexpr float voice_radio_crackle_level = 0.6f;
inline constexpr float voice_radio_dropout_from_level = 0.2f;
inline constexpr float voice_radio_dropout_chance_full = 0.12f;
inline constexpr float voice_radio_dropout_shortest_ms = 40.0f;
inline constexpr float voice_radio_dropout_longest_ms = 300.0f;
inline constexpr float voice_radio_dropout_depth = 0.08f;
inline constexpr float voice_radio_dropout_ramp = 0.007f;
inline constexpr float voice_radio_interference_smoothing = 0.1f;
inline constexpr float voice_radio_squelch_level = 0.4f;
inline constexpr std::uint32_t voice_radio_squelch_open_ms = 40u;
inline constexpr std::uint32_t voice_radio_squelch_close_ms = 130u;
inline constexpr std::uint32_t voice_radio_close_frames = 7u; // ceil(130 / 20)

struct VoiceBiquad
{
    float b0 = 1.0f;
    float b1 = 0.0f;
    float b2 = 0.0f;
    float a1 = 0.0f;
    float a2 = 0.0f;
    float z1 = 0.0f;
    float z2 = 0.0f;

    void reset()
    {
        z1 = 0.0f;
        z2 = 0.0f;
    }

    float process(float x)
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

struct VoiceRadioState
{
    VoiceBiquad hp;
    VoiceBiquad lp;
    std::uint32_t rng = 0x9E3779B9u;
    std::uint32_t open_squelch_left = 0;
    std::uint32_t open_squelch_total = 0;
    std::uint32_t close_squelch_left = 0;
    std::uint32_t close_squelch_total = 0;
    float level = 0.0f;
    bool level_primed = false;
    std::uint32_t dropout_left = 0;
    float dropout_gain = 1.0f;
};

void voice_radio_begin(VoiceRadioState& st, std::uint32_t seed = 0x9E3779B9u);
void voice_radio_arm_close(VoiceRadioState& st);
void voice_radio_process(VoiceRadioState& st, std::span<std::int16_t, voice_frame_samples> pcm,
                         float interference_target, float noise_scale);
} // namespace xrr
