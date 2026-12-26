#pragma once

#include "../sync/xrr_stage10_voice_wire.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

struct OpusEncoder;
struct OpusDecoder;
struct DenoiseState;

namespace xrr
{
class VoiceEncoder
{
public:
    VoiceEncoder() = default;
    ~VoiceEncoder();
    VoiceEncoder(const VoiceEncoder&) = delete;
    VoiceEncoder& operator=(const VoiceEncoder&) = delete;

    bool init();
    void reset();
    void shutdown();
    bool ok() const { return encoder_ != nullptr; }
    bool encode(std::span<const std::int16_t, voice_frame_samples> pcm,
                std::uint8_t out[voice_max_frame_bytes], std::size_t& out_len);

private:
    OpusEncoder* encoder_ = nullptr;
};

class VoiceDecoder
{
public:
    VoiceDecoder() = default;
    ~VoiceDecoder();
    VoiceDecoder(const VoiceDecoder&) = delete;
    VoiceDecoder& operator=(const VoiceDecoder&) = delete;

    bool init();
    void reset();
    void shutdown();
    bool ok() const { return decoder_ != nullptr; }
    bool decode(std::span<const std::uint8_t> encoded,
                std::span<std::int16_t, voice_frame_samples> out);
    bool decode_plc(std::span<std::int16_t, voice_frame_samples> out);

private:
    OpusDecoder* decoder_ = nullptr;
};

class VoiceDenoiser
{
public:
    VoiceDenoiser() = default;
    ~VoiceDenoiser();
    VoiceDenoiser(const VoiceDenoiser&) = delete;
    VoiceDenoiser& operator=(const VoiceDenoiser&) = delete;

    static bool has_rnnoise();
    bool init();
    void reset();
    void shutdown();
    bool ok() const { return ready_; }

    // Processes one 10 ms half (480 samples) on the 16-bit float scale.
    // Returns speech probability in [0, 1].
    float process_half(const float in[voice_rnnoise_samples], float out[voice_rnnoise_samples], bool apply_denoise);

private:
    DenoiseState* state_ = nullptr;
    bool ready_ = false;
};

struct ProcessedCaptureFrame
{
    float vad_prob_0 = 0.0f;
    float vad_prob_1 = 0.0f;
    std::array<std::int16_t, voice_frame_samples> pcm{};
};

// Runs RNNoise (if enabled or gated) at the raw capture level, then applies mic_volume_pct (0..300)
// and saturates to 16-bit PCM.
ProcessedCaptureFrame voice_process_capture_frame(
    VoiceDenoiser& denoiser,
    std::span<const std::int16_t, voice_frame_samples> raw_pcm,
    bool denoise_enabled,
    bool gated,
    int mic_volume_pct);
} // namespace xrr
