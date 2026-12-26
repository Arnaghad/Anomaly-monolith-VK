#include "xrr_voice_codec.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef XRAY_HAS_OPUS
#include <opus/opus.h>
#endif

#ifdef XRAY_HAS_RNNOISE
#include <rnnoise.h>
#endif

namespace xrr
{
VoiceEncoder::~VoiceEncoder()
{
    shutdown();
}

bool VoiceEncoder::init()
{
    if (encoder_)
        return true;
#ifdef XRAY_HAS_OPUS
    int err = OPUS_OK;
    encoder_ = opus_encoder_create(static_cast<opus_int32>(voice_sample_rate), 1, OPUS_APPLICATION_VOIP, &err);
    if (err != OPUS_OK || !encoder_)
    {
        if (encoder_)
        {
            opus_encoder_destroy(encoder_);
            encoder_ = nullptr;
        }
        return false;
    }
    opus_encoder_ctl(encoder_, OPUS_SET_BITRATE(24000));
    opus_encoder_ctl(encoder_, OPUS_SET_VBR(1));
    opus_encoder_ctl(encoder_, OPUS_SET_VBR_CONSTRAINT(1));
    opus_encoder_ctl(encoder_, OPUS_SET_COMPLEXITY(5));
    opus_encoder_ctl(encoder_, OPUS_SET_DTX(0));
    opus_encoder_ctl(encoder_, OPUS_SET_INBAND_FEC(0));
    return true;
#else
    return false;
#endif
}

void VoiceEncoder::reset()
{
#ifdef XRAY_HAS_OPUS
    if (encoder_)
        opus_encoder_ctl(encoder_, OPUS_RESET_STATE);
#endif
}

void VoiceEncoder::shutdown()
{
#ifdef XRAY_HAS_OPUS
    if (encoder_)
    {
        opus_encoder_destroy(encoder_);
        encoder_ = nullptr;
    }
#endif
}

bool VoiceEncoder::encode(std::span<const std::int16_t, voice_frame_samples> pcm,
                          std::uint8_t out[voice_max_frame_bytes], std::size_t& out_len)
{
    out_len = 0;
#ifdef XRAY_HAS_OPUS
    if (!encoder_)
        return false;
    const int n = opus_encode(encoder_, pcm.data(), static_cast<int>(voice_frame_samples),
                              out, static_cast<opus_int32>(voice_max_frame_bytes));
    if (n <= 0 || static_cast<std::size_t>(n) > voice_max_frame_bytes)
        return false;
    out_len = static_cast<std::size_t>(n);
    return true;
#else
    (void)pcm;
    (void)out;
    return false;
#endif
}

VoiceDecoder::~VoiceDecoder()
{
    shutdown();
}

bool VoiceDecoder::init()
{
    if (decoder_)
        return true;
#ifdef XRAY_HAS_OPUS
    int err = OPUS_OK;
    decoder_ = opus_decoder_create(static_cast<opus_int32>(voice_sample_rate), 1, &err);
    if (err != OPUS_OK || !decoder_)
    {
        if (decoder_)
        {
            opus_decoder_destroy(decoder_);
            decoder_ = nullptr;
        }
        return false;
    }
    return true;
#else
    return false;
#endif
}

void VoiceDecoder::reset()
{
#ifdef XRAY_HAS_OPUS
    if (decoder_)
        opus_decoder_ctl(decoder_, OPUS_RESET_STATE);
#endif
}

void VoiceDecoder::shutdown()
{
#ifdef XRAY_HAS_OPUS
    if (decoder_)
    {
        opus_decoder_destroy(decoder_);
        decoder_ = nullptr;
    }
#endif
}

bool VoiceDecoder::decode(std::span<const std::uint8_t> encoded,
                          std::span<std::int16_t, voice_frame_samples> out)
{
#ifdef XRAY_HAS_OPUS
    if (!decoder_ || encoded.empty())
        return false;
    const int n = opus_decode(decoder_, encoded.data(), static_cast<opus_int32>(encoded.size()),
                              out.data(), static_cast<int>(voice_frame_samples), 0);
    return n == static_cast<int>(voice_frame_samples);
#else
    (void)encoded;
    std::fill(out.begin(), out.end(), std::int16_t{0});
    return false;
#endif
}

bool VoiceDecoder::decode_plc(std::span<std::int16_t, voice_frame_samples> out)
{
#ifdef XRAY_HAS_OPUS
    if (!decoder_)
        return false;
    const int n = opus_decode(decoder_, nullptr, 0, out.data(), static_cast<int>(voice_frame_samples), 0);
    if (n != static_cast<int>(voice_frame_samples))
    {
        std::fill(out.begin(), out.end(), std::int16_t{0});
        return false;
    }
    return true;
#else
    std::fill(out.begin(), out.end(), std::int16_t{0});
    return false;
#endif
}

VoiceDenoiser::~VoiceDenoiser()
{
    shutdown();
}

bool VoiceDenoiser::has_rnnoise()
{
#ifdef XRAY_HAS_RNNOISE
    return true;
#else
    return false;
#endif
}

bool VoiceDenoiser::init()
{
    if (ready_)
        return true;
#ifdef XRAY_HAS_RNNOISE
    state_ = rnnoise_create(nullptr);
    ready_ = (state_ != nullptr);
    return ready_;
#else
    ready_ = true;
    return true;
#endif
}

void VoiceDenoiser::reset()
{
#ifdef XRAY_HAS_RNNOISE
    if (state_)
        rnnoise_init(state_, nullptr);
#endif
}

void VoiceDenoiser::shutdown()
{
#ifdef XRAY_HAS_RNNOISE
    if (state_)
    {
        rnnoise_destroy(state_);
        state_ = nullptr;
    }
#endif
    ready_ = false;
}

float VoiceDenoiser::process_half(const float in[voice_rnnoise_samples], float out[voice_rnnoise_samples],
                                  bool apply_denoise)
{
#ifdef XRAY_HAS_RNNOISE
    if (state_)
    {
        float tmp[voice_rnnoise_samples];
        const float prob = rnnoise_process_frame(state_, tmp, in);
        if (apply_denoise)
            std::memcpy(out, tmp, sizeof(tmp));
        else
            std::memcpy(out, in, sizeof(tmp));
        return std::clamp(prob, 0.0f, 1.0f);
    }
#endif
    std::memcpy(out, in, voice_rnnoise_samples * sizeof(float));
    (void)apply_denoise;
    return 0.0f;
}

ProcessedCaptureFrame voice_process_capture_frame(
    VoiceDenoiser& denoiser,
    std::span<const std::int16_t, voice_frame_samples> raw_pcm,
    bool denoise_enabled,
    bool gated,
    int mic_volume_pct)
{
    ProcessedCaptureFrame out{};
    const bool run_rnnoise = (denoise_enabled || gated) && denoiser.ok();
    float in_buf[voice_frame_samples];
    float mid_buf[voice_frame_samples];
    for (std::size_t i = 0; i < voice_frame_samples; ++i)
        in_buf[i] = static_cast<float>(raw_pcm[i]);

    if (run_rnnoise)
    {
        out.vad_prob_0 = denoiser.process_half(in_buf, mid_buf, denoise_enabled);
        out.vad_prob_1 = denoiser.process_half(in_buf + voice_rnnoise_samples,
                                               mid_buf + voice_rnnoise_samples, denoise_enabled);
    }
    else
    {
        std::memcpy(mid_buf, in_buf, sizeof(in_buf));
    }

    const float gain = static_cast<float>(std::clamp(mic_volume_pct, 0, 300)) * 0.01f;
    for (std::size_t i = 0; i < voice_frame_samples; ++i)
    {
        const float v = mid_buf[i] * gain;
        out.pcm[i] = static_cast<std::int16_t>(std::clamp(std::lround(v), -32768L, 32767L));
    }
    return out;
}
} // namespace xrr
