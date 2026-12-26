#include "xrr_voice_radio.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace xrr
{
namespace
{
float xorshift_bipolar(std::uint32_t& state)
{
    if (state == 0)
        state = 0x6D2B79F5u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    // Map [0, 2^32) -> [-1, 1]
    return static_cast<float>(static_cast<std::int32_t>(state)) * (1.0f / 2147483648.0f);
}

float xorshift_unit(std::uint32_t& state)
{
    if (state == 0)
        state = 0x6D2B79F5u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
}

void set_rbj_highpass(VoiceBiquad& q, float cutoff_hz, float quality)
{
    const float w0 = 2.0f * std::numbers::pi_v<float> * cutoff_hz / static_cast<float>(voice_sample_rate);
    const float c = std::cos(w0);
    const float s = std::sin(w0);
    const float alpha = s / (2.0f * quality);
    const float inv_a0 = 1.0f / (1.0f + alpha);
    q.b0 = ((1.0f + c) * 0.5f) * inv_a0;
    q.b1 = (-(1.0f + c)) * inv_a0;
    q.b2 = ((1.0f + c) * 0.5f) * inv_a0;
    q.a1 = (-2.0f * c) * inv_a0;
    q.a2 = (1.0f - alpha) * inv_a0;
}

void set_rbj_lowpass(VoiceBiquad& q, float cutoff_hz, float quality)
{
    const float w0 = 2.0f * std::numbers::pi_v<float> * cutoff_hz / static_cast<float>(voice_sample_rate);
    const float c = std::cos(w0);
    const float s = std::sin(w0);
    const float alpha = s / (2.0f * quality);
    const float inv_a0 = 1.0f / (1.0f + alpha);
    q.b0 = ((1.0f - c) * 0.5f) * inv_a0;
    q.b1 = (1.0f - c) * inv_a0;
    q.b2 = ((1.0f - c) * 0.5f) * inv_a0;
    q.a1 = (-2.0f * c) * inv_a0;
    q.a2 = (1.0f - alpha) * inv_a0;
}

float pade_tanh(float x)
{
    if (x >= 3.0f)
        return 1.0f;
    if (x <= -3.0f)
        return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

std::uint32_t ms_to_samples(std::uint32_t ms)
{
    return (ms * voice_sample_rate) / 1000u;
}
} // namespace

void voice_radio_begin(VoiceRadioState& st, std::uint32_t seed)
{
    st.hp.reset();
    st.lp.reset();
    st.rng = seed ? seed : 0x9E3779B9u;
    st.open_squelch_total = ms_to_samples(voice_radio_squelch_open_ms);
    st.open_squelch_left = st.open_squelch_total;
    st.close_squelch_total = 0;
    st.close_squelch_left = 0;
    st.level = 0.0f;
    st.level_primed = false;
    st.dropout_left = 0;
    st.dropout_gain = 1.0f;
}

void voice_radio_arm_close(VoiceRadioState& st)
{
    st.close_squelch_total = ms_to_samples(voice_radio_squelch_close_ms);
    st.close_squelch_left = st.close_squelch_total;
}

void voice_radio_process(VoiceRadioState& st, std::span<std::int16_t, voice_frame_samples> pcm,
                         float interference_target, float noise_scale)
{
    const float target = std::clamp(interference_target, 0.0f, 1.0f);
    const float ns = std::clamp(noise_scale, 0.0f, 1.0f);
    if (!st.level_primed)
    {
        st.level = target;
        st.level_primed = true;
    }
    else
    {
        st.level += (target - st.level) * voice_radio_interference_smoothing;
    }
    const float lvl = std::clamp(st.level, 0.0f, 1.0f);

    const float low_hz = voice_radio_low_cut_hz + (voice_radio_low_cut_full_hz - voice_radio_low_cut_hz) * lvl;
    const float high_hz = voice_radio_high_cut_hz + (voice_radio_high_cut_full_hz - voice_radio_high_cut_hz) * lvl;
    set_rbj_highpass(st.hp, low_hz, voice_radio_filter_q);
    set_rbj_lowpass(st.lp, high_hz, voice_radio_filter_q);

    // Radio noise slider scales only the baseline hiss and squelch, never interference hiss/crackle/dropouts.
    const float hiss_amp = std::max(
        voice_radio_denormal_dither,
        voice_radio_hiss_level * ns + (voice_radio_hiss_full_level - voice_radio_hiss_level) * lvl);
    const float speech_scale = 1.0f - voice_radio_speech_fade_full * lvl;
    const float crackle_prob = (lvl * voice_radio_crackle_per_sec_full) / static_cast<float>(voice_sample_rate);
    const float squelch_peak = voice_radio_squelch_level * ns;

    // Trigger dropout at frame boundary when interference exceeds threshold.
    if (st.dropout_left == 0 && lvl > voice_radio_dropout_from_level)
    {
        const float frac = (lvl - voice_radio_dropout_from_level) / (1.0f - voice_radio_dropout_from_level);
        if (xorshift_unit(st.rng) < frac * voice_radio_dropout_chance_full)
        {
            const float max_ms = voice_radio_dropout_shortest_ms +
                (voice_radio_dropout_longest_ms - voice_radio_dropout_shortest_ms) * frac;
            const float dur_ms = voice_radio_dropout_shortest_ms +
                xorshift_unit(st.rng) * (max_ms - voice_radio_dropout_shortest_ms);
            st.dropout_left = std::max(1u, static_cast<std::uint32_t>(dur_ms * (voice_sample_rate / 1000.0f)));
        }
    }

    for (std::size_t i = 0; i < voice_frame_samples; ++i)
    {
        float drop_target = 1.0f;
        if (st.dropout_left > 0)
        {
            drop_target = voice_radio_dropout_depth;
            --st.dropout_left;
        }
        if (st.dropout_gain < drop_target)
            st.dropout_gain = std::min(drop_target, st.dropout_gain + voice_radio_dropout_ramp);
        else if (st.dropout_gain > drop_target)
            st.dropout_gain = std::max(drop_target, st.dropout_gain - voice_radio_dropout_ramp);

        float sample = (static_cast<float>(pcm[i]) * (1.0f / 32768.0f)) * speech_scale * st.dropout_gain;
        sample += xorshift_bipolar(st.rng) * hiss_amp;

        if (lvl > 0.0f && xorshift_unit(st.rng) < crackle_prob)
            sample += xorshift_bipolar(st.rng) * voice_radio_crackle_level;

        if (st.open_squelch_left > 0 && st.open_squelch_total > 0)
        {
            const float env = static_cast<float>(st.open_squelch_left) / static_cast<float>(st.open_squelch_total);
            sample += xorshift_bipolar(st.rng) * (squelch_peak * env);
            --st.open_squelch_left;
        }
        if (st.close_squelch_left > 0 && st.close_squelch_total > 0)
        {
            const float env = static_cast<float>(st.close_squelch_left) / static_cast<float>(st.close_squelch_total);
            sample += xorshift_bipolar(st.rng) * (squelch_peak * env);
            --st.close_squelch_left;
        }

        const float filtered = st.lp.process(st.hp.process(sample));
        const float out = pade_tanh(filtered * voice_radio_drive) * voice_radio_makeup_gain;
        pcm[i] = static_cast<std::int16_t>(std::clamp(std::lround(out * 32767.0f), -32768L, 32767L));
    }
}
} // namespace xrr
