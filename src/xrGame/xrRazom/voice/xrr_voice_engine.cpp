#include "../../StdAfx.h"

#include "xrr_voice_engine.h"
#include "xrr_voice_codec.h"
#include "xrr_voice_radio.h"
#include "../core/xrr_settings.h"

#include "../../Actor.h"
#include "../../Level.h"
#include "../../xr_level_controller.h"
#include "../../ui/UICustomEdit.h"
#include "Include/xrRender/Kinematics.h"
#include "xrEngine/xr_input.h"
#include "xrSound/Sound.h"

#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>
#include <AL/efx.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <vector>

extern bool IsMainMenuActive();

namespace xrr
{
namespace
{
constexpr std::size_t kTotalSpeakerSlots = voice_max_speakers + 1u; // 4 remote + 1 self-test
constexpr std::size_t kSelftestSlotIndex = voice_max_speakers;
constexpr std::uint32_t kCaptureRetryMs = 2000u;
constexpr std::uint32_t kMaxDrainSamples = static_cast<std::uint32_t>(voice_max_drain_frames * voice_frame_samples);
constexpr std::uint32_t kStallSamples = (voice_stall_ms * voice_sample_rate) / 1000u;
constexpr const char* kOpenAlPrefix = "OpenAL Soft on ";

enum class TransmitReason : std::uint8_t
{
    none = 0,
    talk_key = 1,
    open_mic = 2,
    selftest = 3,
};

struct TalkAtomicSlot
{
    std::atomic<std::uint64_t> key{0};
    std::atomic<std::uint8_t> state{0};
};

struct OutputChain
{
    ALuint source = 0;
    std::array<ALuint, voice_al_buffers> buffers{};
    std::deque<ALuint> free_buffers;
    std::deque<ALuint> queued_buffers;
    std::deque<std::array<std::int16_t, voice_frame_samples>> history_pcm;
    bool created = false;
    bool create_failed = false;

    void clear_names_without_delete()
    {
        source = 0;
        buffers.fill(0);
        free_buffers.clear();
        queued_buffers.clear();
        history_pcm.clear();
        created = false;
        create_failed = false;
    }

    void destroy(bool context_valid)
    {
        if (context_valid && created)
        {
            if (source)
            {
                alSourceStop(source);
                alSourcei(source, AL_BUFFER, 0);
                alDeleteSources(1, &source);
            }
            for (ALuint b : buffers)
            {
                if (b)
                    alDeleteBuffers(1, &b);
            }
            alGetError();
        }
        clear_names_without_delete();
    }

    bool create(bool at_listener, ALuint reverb_slot)
    {
        if (created)
            return true;
        if (create_failed)
            return false;

        alGetError();
        alGenSources(1, &source);
        if (alGetError() != AL_NO_ERROR || source == 0)
        {
            source = 0;
            create_failed = true;
            Msg("![xrRazom][voice] alGenSources failed");
            return false;
        }
        alGenBuffers(static_cast<ALsizei>(voice_al_buffers), buffers.data());
        if (alGetError() != AL_NO_ERROR)
        {
            alDeleteSources(1, &source);
            source = 0;
            buffers.fill(0);
            create_failed = true;
            Msg("![xrRazom][voice] alGenBuffers failed");
            return false;
        }

        alSourcef(source, AL_MAX_GAIN, voice_max_gain);
        alSourcef(source, AL_GAIN, 0.0f);
        alSource3f(source, AL_VELOCITY, 0.0f, 0.0f, 0.0f);
        alSourcef(source, AL_DOPPLER_FACTOR, 0.0f);
        alSourcei(source, AL_LOOPING, AL_FALSE);
        if (at_listener)
        {
            alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE);
            alSource3f(source, AL_POSITION, 0.0f, 0.0f, 0.0f);
            alSourcef(source, AL_ROLLOFF_FACTOR, 0.0f);
            alSourcef(source, AL_REFERENCE_DISTANCE, 1.0f);
            alSourcef(source, AL_MAX_DISTANCE, 1.0f);
        }
        else
        {
            alSourcei(source, AL_SOURCE_RELATIVE, AL_FALSE);
            alSourcef(source, AL_REFERENCE_DISTANCE, 2.0f);
            alSourcef(source, AL_MAX_DISTANCE, 30.0f);
            alSourcef(source, AL_ROLLOFF_FACTOR, psSoundRolloff);
#ifdef AL_AUXILIARY_SEND_FILTER
            if (reverb_slot != 0)
                alSource3i(source, AL_AUXILIARY_SEND_FILTER, static_cast<ALint>(reverb_slot), 0, AL_FILTER_NULL);
#endif
        }
        alGetError();

        free_buffers.clear();
        for (ALuint b : buffers)
            free_buffers.push_back(b);
        queued_buffers.clear();
        history_pcm.clear();
        created = true;
        return true;
    }

    void stop_and_reclaim()
    {
        if (!created || !source)
            return;
        alSourceStop(source);
        alSourcei(source, AL_BUFFER, 0);
        alGetError();
        free_buffers.clear();
        for (ALuint b : buffers)
            free_buffers.push_back(b);
        queued_buffers.clear();
        history_pcm.clear();
    }

    ALint unqueue_processed()
    {
        if (!created || !source)
            return 0;
        ALint processed = 0;
        alGetSourcei(source, AL_BUFFERS_PROCESSED, &processed);
        if (processed <= 0)
            return 0;
        std::array<ALuint, voice_al_buffers> done{};
        const ALint count = std::min<ALint>(processed, static_cast<ALint>(done.size()));
        alSourceUnqueueBuffers(source, count, done.data());
        alGetError();
        for (ALint i = 0; i < count; ++i)
        {
            free_buffers.push_back(done[static_cast<std::size_t>(i)]);
            if (!queued_buffers.empty())
                queued_buffers.pop_front();
            if (!history_pcm.empty())
                history_pcm.pop_front();
        }
        return count;
    }

    bool queue_frame(std::span<const std::int16_t, voice_frame_samples> pcm,
                     const std::array<std::int16_t, voice_frame_samples>* dry_history)
    {
        if (!created || !source || free_buffers.empty())
            return false;
        const ALuint buf = free_buffers.front();
        free_buffers.pop_front();
        alBufferData(buf, AL_FORMAT_MONO16, pcm.data(),
                     static_cast<ALsizei>(voice_frame_samples * sizeof(std::int16_t)),
                     static_cast<ALsizei>(voice_sample_rate));
        alSourceQueueBuffers(source, 1, &buf);
        if (alGetError() != AL_NO_ERROR)
        {
            free_buffers.push_back(buf);
            return false;
        }
        queued_buffers.push_back(buf);
        if (dry_history)
            history_pcm.push_back(*dry_history);
        return true;
    }

    bool is_playing() const
    {
        if (!created || !source)
            return false;
        ALint state = AL_INITIAL;
        alGetSourcei(source, AL_SOURCE_STATE, &state);
        return state == AL_PLAYING;
    }

    ALint source_state() const
    {
        if (!created || !source)
            return AL_INITIAL;
        ALint state = AL_INITIAL;
        alGetSourcei(source, AL_SOURCE_STATE, &state);
        return state;
    }
};

struct SpeakerSlot
{
    std::uint64_t key = 0;
    bool active = false;
    bool is_selftest = false;
    bool in_utterance = false;
    bool utterance_ending = false;
    bool decoder_failed = false;
    bool radio_open = false;
    bool radio_closing = false;
    std::uint32_t close_frames_left = 0;
    std::uint32_t last_packet_ms = 0;
    std::uint32_t last_loud_ms = 0;
    bool has_last_loud = false;
    std::uint8_t newest_loudness = 0;
    std::uint8_t newest_interference = 0;

    VoiceDecoder decoder;
    VoiceReorderBuffer reorder;
    VoicePathSelector path;
    VoiceRadioState radio;
    OutputChain direct_out;
    OutputChain radio_out;

    Fvector last_head_pos{0.f, 0.f, 0.f};
    bool has_head_pos = false;
    u16 cached_head_bone = BI_NONE;
    CObject* cached_obj = nullptr;
    IRenderVisual* cached_visual = nullptr;
    float occ_value = 1.0f;
    bool occ_primed = false;
    u32 occ_tick = 0;
    Fvector occ_cache{0.f, 0.f, 0.f};

    void release(bool context_valid)
    {
        direct_out.destroy(context_valid);
        radio_out.destroy(context_valid);
        decoder.shutdown();
        reorder.reset();
        path.reset();
        key = 0;
        active = false;
        in_utterance = false;
        utterance_ending = false;
        decoder_failed = false;
        radio_open = false;
        radio_closing = false;
        close_frames_left = 0;
        last_packet_ms = 0;
        last_loud_ms = 0;
        has_last_loud = false;
        newest_loudness = 0;
        newest_interference = 0;
        has_head_pos = false;
        cached_head_bone = BI_NONE;
        cached_obj = nullptr;
        cached_visual = nullptr;
        occ_primed = false;
        occ_value = 1.0f;
        occ_tick = 0;
    }
};

// Atomic read state shared across threads (render / UI / animation).
std::array<TalkAtomicSlot, voice_max_speakers> g_talk_slots;
std::atomic<std::uint8_t> g_mic_state{static_cast<std::uint8_t>(VoiceMicState::idle)};
std::atomic<bool> g_ptt_down{false};
std::atomic<bool> g_mic_muted{false};

// Main-thread state.
std::array<SpeakerSlot, kTotalSpeakerSlots> g_speakers;
VoiceMuteTable g_mutes;
u32 g_last_device_gen = 0;
u32 g_last_voice_tick_frame = 0;
bool g_voice_tick_seen = false;

// Capture state (main thread only).
ALCdevice* g_capture_dev = nullptr;
std::string g_capture_open_name;
std::uint32_t g_last_capture_retry_ms = 0;
bool g_capture_started = false;
bool g_capture_failed_logged = false;
bool g_encoder_failed = false;
bool g_denoiser_failed = false;
VoiceEncoder g_encoder;
VoiceDenoiser g_denoiser;
VoiceOpenMicGate g_gate;
std::vector<std::int16_t> g_pcm_ring;
std::vector<std::vector<std::uint8_t>> g_pending_frames;
std::uint8_t g_pending_max_loudness = 0;
std::uint16_t g_wire_seq = 0;
std::uint16_t g_selftest_seq = 0;
TransmitReason g_active_reason = TransmitReason::none;
bool g_active_gated = false;
std::uint32_t g_last_capture_tick_ms = 0;
bool g_capture_tick_primed = false;

bool g_selftest_on = false;
bool g_selftest_session_flag = false;
std::string g_selftest_status = "off";

std::string strip_openal_prefix(std::string_view raw)
{
    if (raw.starts_with(kOpenAlPrefix))
        raw.remove_prefix(std::strlen(kOpenAlPrefix));
    return std::string(raw);
}

std::string resolve_capture_device_specifier(std::string_view wanted_display)
{
    if (wanted_display.empty() || wanted_display == "default")
        return {};
    const ALCchar* list = alcGetString(nullptr, ALC_CAPTURE_DEVICE_SPECIFIER);
    if (!list)
        return {};
    for (const char* p = list; *p; )
    {
        const std::string_view full(p);
        if (full == wanted_display || strip_openal_prefix(full) == wanted_display)
            return std::string(full);
        p += full.size() + 1;
    }
    auto eq_ascii_ci = [](std::string_view a, std::string_view b) -> bool
    {
        if (a.size() != b.size())
            return false;
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            unsigned char ca = static_cast<unsigned char>(a[i]);
            unsigned char cb = static_cast<unsigned char>(b[i]);
            if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + ('a' - 'A'));
            if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + ('a' - 'A'));
            if (ca != cb)
                return false;
        }
        return true;
    };
    for (const char* p = list; *p; )
    {
        const std::string_view full(p);
        if (eq_ascii_ci(full, wanted_display) || eq_ascii_ci(strip_openal_prefix(full), wanted_display))
            return std::string(full);
        p += full.size() + 1;
    }
    return {};
}

bool ptt_physically_down()
{
    if (!pInput)
        return false;
    for (int i = 0; i < 2; ++i)
    {
        const int dik = get_action_dik(kXRR_VOICE_PTT, i);
        if (dik > 0 && pInput->iGetAsyncKeyState(dik))
            return true;
    }
    return false;
}

void publish_talk_slot(std::size_t idx, std::uint64_t key, VoiceTalkState st)
{
    if (idx >= voice_max_speakers)
        return;
    if (key == 0)
    {
        g_talk_slots[idx].state.store(static_cast<std::uint8_t>(VoiceTalkState::none), std::memory_order_release);
        g_talk_slots[idx].key.store(0, std::memory_order_release);
        return;
    }
    g_talk_slots[idx].key.store(key, std::memory_order_release);
    g_talk_slots[idx].state.store(static_cast<std::uint8_t>(st), std::memory_order_release);
}

void clear_capture_pending()
{
    g_pcm_ring.clear();
    g_pending_frames.clear();
    g_pending_max_loudness = 0;
    g_gate.reset();
    g_denoiser.reset();
}

void close_capture_device()
{
    if (g_capture_dev)
    {
        if (g_capture_started)
            alcCaptureStop(g_capture_dev);
        alcCaptureCloseDevice(g_capture_dev);
        g_capture_dev = nullptr;
        g_capture_open_name.clear();
        g_capture_started = false;
    }
}

bool open_capture_device(std::uint32_t now_ms, bool force_immediate)
{
    const std::string_view wanted = xrr_voice_device();
    const std::string spec = resolve_capture_device_specifier(wanted);
    if (g_capture_dev)
    {
        if (g_capture_open_name == spec)
            return true;
        close_capture_device();
    }
    if (!force_immediate && g_last_capture_retry_ms != 0 && (now_ms - g_last_capture_retry_ms) < kCaptureRetryMs)
        return false;
    g_last_capture_retry_ms = now_ms;

    if (!wanted.empty() && wanted != "default" && spec.empty())
        Msg("![xrRazom][voice] Saved capture device '%.*s' not found; falling back to default",
            static_cast<int>(wanted.size()), wanted.data());

    const ALCchar* open_name = spec.empty() ? nullptr : spec.c_str();
    g_capture_dev = alcCaptureOpenDevice(open_name, voice_sample_rate, AL_FORMAT_MONO16, voice_sample_rate);
    if (!g_capture_dev)
    {
        if (!g_capture_failed_logged)
        {
            g_capture_failed_logged = true;
            Msg("![xrRazom][voice] Failed to open capture device");
        }
        return false;
    }
    g_capture_failed_logged = false;
    g_capture_open_name = spec;
    g_capture_started = false;
    return true;
}

bool ensure_encoder()
{
    if (g_encoder.ok())
        return true;
    if (g_encoder_failed)
        return false;
    if (!g_encoder.init())
    {
        g_encoder_failed = true;
        Msg("![xrRazom][voice] Opus encoder initialization failed; voice transmit disabled this session");
        return false;
    }
    return true;
}

bool ensure_denoiser()
{
    if (g_denoiser.ok())
        return true;
    if (g_denoiser_failed)
        return false;
    if (!g_denoiser.init())
    {
        g_denoiser_failed = true;
        Msg("![xrRazom][voice] RNNoise initialization failed; continuing without noise suppression");
        return false;
    }
    return true;
}

void send_voice_batch(const VoiceTickContext* ctx, TransmitReason reason, bool is_end)
{
    if (g_pending_frames.empty())
        return;

    VoicePacket pkt;
    pkt.speaker_id = (reason == TransmitReason::selftest) ? voice_selftest_key : 0u;
    pkt.seq = (reason == TransmitReason::selftest) ? g_selftest_seq++ : g_wire_seq++;
    pkt.flags = is_end ? voice_flag_end : 0u;
    pkt.loudness = g_pending_max_loudness;
    const float interf = (reason == TransmitReason::selftest || (ctx && !ctx->interference_rule))
        ? 0.0f
        : voice_own_interference();
    pkt.interference = static_cast<std::uint8_t>(std::clamp(std::lround(interf * 255.0f), 0L, 255L));
    pkt.frames = std::move(g_pending_frames);
    g_pending_frames.clear();
    g_pending_max_loudness = 0;

    if (reason == TransmitReason::selftest)
    {
        voice_play_host_packet(pkt, ctx ? ctx->now_ms : Device.dwTimeGlobal);
        return;
    }
    if (!ctx)
        return;
    if (ctx->is_host)
    {
        if (ctx->on_host_local_packet)
            ctx->on_host_local_packet(pkt);
    }
    else if (ctx->send_to_host)
    {
        ctx->send_to_host(pkt);
    }
}

void encode_and_queue_frame(const VoiceTickContext* ctx, TransmitReason reason,
                            std::span<const std::int16_t, voice_frame_samples> pcm,
                            bool force_end)
{
    if (!g_encoder.ok())
        return;
    std::uint8_t buf[voice_max_frame_bytes];
    std::size_t out_len = 0;
    if (!g_encoder.encode(pcm, buf, out_len) || out_len == 0)
        return;
    const std::uint8_t loud = compute_voice_loudness(pcm);
    g_pending_max_loudness = std::max(g_pending_max_loudness, loud);
    g_pending_frames.emplace_back(buf, buf + out_len);
    if (force_end || g_pending_frames.size() >= voice_max_frames)
        send_voice_batch(ctx, reason, force_end);
}

void process_complete_frames(const VoiceTickContext* ctx, TransmitReason reason, bool gated)
{
    const bool denoise = xrr_voice_denoise_enabled();
    const int mic_vol = xrr_voice_mic_volume();
    const int sens = xrr_voice_sensitivity();
    if (denoise || gated)
        ensure_denoiser();

    while (g_pcm_ring.size() >= voice_frame_samples)
    {
        std::array<std::int16_t, voice_frame_samples> raw{};
        std::copy_n(g_pcm_ring.data(), voice_frame_samples, raw.data());
        g_pcm_ring.erase(g_pcm_ring.begin(), g_pcm_ring.begin() + static_cast<std::ptrdiff_t>(voice_frame_samples));

        const auto processed = voice_process_capture_frame(g_denoiser, raw, denoise, gated, mic_vol);
        if (!gated)
        {
            encode_and_queue_frame(ctx, reason, processed.pcm, false);
            continue;
        }
        if (!g_denoiser.ok())
            continue;

        const auto gate_res = g_gate.process(processed.vad_prob_0, processed.vad_prob_1, sens, processed.pcm);
        if (gate_res.emit_open)
            g_encoder.reset();
        for (std::size_t i = 0; i < gate_res.emit_count; ++i)
        {
            const bool is_close_frame = gate_res.emit_close && (i + 1u == gate_res.emit_count);
            encode_and_queue_frame(ctx, reason, gate_res.frames[i], is_close_frame);
        }
    }
}

void drain_capture_samples()
{
    if (!g_capture_dev || !g_capture_started)
        return;
    ALCint avail = 0;
    alcGetIntegerv(g_capture_dev, ALC_CAPTURE_SAMPLES, 1, &avail);
    if (avail <= 0)
        return;
    if (static_cast<std::uint32_t>(avail) > kStallSamples)
    {
        // Discard backlog over 250 ms.
        std::vector<std::int16_t> trash(static_cast<std::size_t>(avail));
        alcCaptureSamples(g_capture_dev, trash.data(), avail);
        clear_capture_pending();
        return;
    }
    const std::size_t ring_room = (g_pcm_ring.size() < kMaxDrainSamples)
        ? (kMaxDrainSamples - g_pcm_ring.size())
        : 0u;
    const std::size_t to_read = std::min(ring_room, static_cast<std::size_t>(avail));
    if (to_read == 0)
        return;
    const std::size_t old_size = g_pcm_ring.size();
    g_pcm_ring.resize(old_size + to_read);
    alcCaptureSamples(g_capture_dev, g_pcm_ring.data() + old_size, static_cast<ALCsizei>(to_read));
}

void finish_transmission(const VoiceTickContext* ctx, TransmitReason reason, bool gated, bool device_lost)
{
    if (!device_lost && g_capture_dev && g_capture_started)
    {
        drain_capture_samples();
        alcCaptureStop(g_capture_dev);
        g_capture_started = false;
        process_complete_frames(ctx, reason, gated);
    }
    else if (g_capture_dev && g_capture_started)
    {
        alcCaptureStop(g_capture_dev);
        g_capture_started = false;
    }

    if (!gated || g_gate.is_open())
    {
        if (!g_pcm_ring.empty() && g_pcm_ring.size() < voice_frame_samples)
        {
            std::array<std::int16_t, voice_frame_samples> padded{};
            std::copy_n(g_pcm_ring.data(), g_pcm_ring.size(), padded.data());
            encode_and_queue_frame(ctx, reason, padded, true);
        }
        else if (!g_pending_frames.empty())
        {
            send_voice_batch(ctx, reason, true);
        }
        else
        {
            std::array<std::int16_t, voice_frame_samples> silence{};
            encode_and_queue_frame(ctx, reason, silence, true);
        }
    }
    clear_capture_pending();
    g_active_reason = TransmitReason::none;
    g_active_gated = false;
}

void stop_selftest_internal(const std::string& reason_id)
{
    if (g_selftest_on)
    {
        g_selftest_on = false;
        if (g_active_reason == TransmitReason::selftest)
        {
            finish_transmission(nullptr, TransmitReason::selftest, g_active_gated, true);
            close_capture_device();
        }
        const bool ctx_valid = (::Sound && ::Sound->device_generation() == g_last_device_gen && g_last_device_gen != 0);
        g_speakers[kSelftestSlotIndex].release(ctx_valid);
    }
    g_selftest_status = reason_id.empty() ? "off" : ("off " + reason_id);
}

void capture_tick(const VoiceTickContext* ctx, std::uint32_t now_ms, bool allow_session_tx)
{
    const bool voice_on = xrr_voice_enabled();
    const bool open_mode = (xrr_voice_mode() == VoiceMode::open);
    if (!open_mode)
        g_mic_muted.store(false, std::memory_order_release);

    // Reconcile physical key latch so swallowed key-release events never stick.
    if (g_ptt_down.load(std::memory_order_acquire) && !ptt_physically_down())
        g_ptt_down.store(false, std::memory_order_release);

    // Validate active self-test.
    if (g_selftest_on)
    {
        const bool session_now = ctx && ctx->session_active;
        const bool gen_ok = (::Sound && ::Sound->device_generation() != 0);
        if (!voice_on)
            stop_selftest_internal("ui_xrr_selftest_voice_off");
        else if (g_encoder_failed)
            stop_selftest_internal("ui_xrr_selftest_failed");
        else if (!gen_ok)
            stop_selftest_internal("ui_xrr_selftest_no_sound");
        else if (!IsMainMenuActive())
            stop_selftest_internal("");
        else if (session_now != g_selftest_session_flag)
            stop_selftest_internal("");
    }

    TransmitReason desired = TransmitReason::none;
    bool desired_gated = false;
    if (g_selftest_on)
    {
        desired = TransmitReason::selftest;
        desired_gated = open_mode;
    }
    else if (allow_session_tx && ctx && ctx->session_active && ctx->world_live && voice_on && !g_encoder_failed)
    {
        CActor* actor = Actor();
        const bool actor_alive = (actor && !actor->AlreadyDie());
        const bool menu_open = IsMainMenuActive();
        const bool typing = CUICustomEdit::IsAnyInputFocused();
        const bool peer_ok = (!ctx->is_host || ctx->has_live_peer);
        if (!actor_alive || menu_open || typing)
            g_ptt_down.store(false, std::memory_order_release);
        else if (peer_ok)
        {
            if (open_mode)
            {
                if (!g_mic_muted.load(std::memory_order_acquire))
                {
                    desired = TransmitReason::open_mic;
                    desired_gated = true;
                }
            }
            else if (g_ptt_down.load(std::memory_order_acquire))
            {
                desired = TransmitReason::talk_key;
                desired_gated = false;
            }
        }
    }

    // Reconcile reason or mode changes.
    if (g_active_reason != TransmitReason::none &&
        (desired != g_active_reason || desired_gated != g_active_gated))
    {
        finish_transmission(ctx, g_active_reason, g_active_gated, false);
    }

    if (desired == TransmitReason::none)
    {
        g_capture_tick_primed = false;
        const bool muted = (voice_on && open_mode && g_mic_muted.load(std::memory_order_acquire));
        g_mic_state.store(static_cast<std::uint8_t>(muted ? VoiceMicState::muted : VoiceMicState::idle),
                          std::memory_order_release);
        return;
    }

    if (!ensure_encoder() || !open_capture_device(now_ms, false))
    {
        if (desired == TransmitReason::selftest)
            stop_selftest_internal("ui_xrr_selftest_mic_open_failed");
        g_mic_state.store(static_cast<std::uint8_t>(VoiceMicState::idle), std::memory_order_release);
        return;
    }

    // Check capture device health.
    ALCint connected = ALC_TRUE;
    alcGetIntegerv(g_capture_dev, ALC_CONNECTED, 1, &connected);
    if (connected == ALC_FALSE)
    {
        Msg("![xrRazom][voice] Capture device disconnected");
        if (g_active_reason != TransmitReason::none)
            finish_transmission(ctx, g_active_reason, g_active_gated, true);
        close_capture_device();
        if (desired == TransmitReason::selftest)
            stop_selftest_internal("ui_xrr_selftest_mic_open_failed");
        return;
    }

    if (g_active_reason == TransmitReason::none)
    {
        g_encoder.reset();
        clear_capture_pending();
        alcCaptureStart(g_capture_dev);
        g_capture_started = true;
        // Discard stale samples queued before transmission began.
        ALCint stale = 0;
        alcGetIntegerv(g_capture_dev, ALC_CAPTURE_SAMPLES, 1, &stale);
        if (stale > 0)
        {
            std::vector<std::int16_t> trash(static_cast<std::size_t>(stale));
            alcCaptureSamples(g_capture_dev, trash.data(), stale);
        }
        g_active_reason = desired;
        g_active_gated = desired_gated;
        g_last_capture_tick_ms = now_ms;
        g_capture_tick_primed = true;
    }
    else if (g_capture_tick_primed && (now_ms - g_last_capture_tick_ms) > voice_stall_ms)
    {
        // Stall > 250 ms: discard captured backlog and reset denoiser/gate.
        if (g_active_gated && g_gate.is_open())
        {
            if (g_pending_frames.empty())
            {
                std::array<std::int16_t, voice_frame_samples> silence{};
                encode_and_queue_frame(ctx, g_active_reason, silence, true);
            }
            else
            {
                send_voice_batch(ctx, g_active_reason, true);
            }
        }
        ALCint stale = 0;
        alcGetIntegerv(g_capture_dev, ALC_CAPTURE_SAMPLES, 1, &stale);
        if (stale > 0)
        {
            std::vector<std::int16_t> trash(static_cast<std::size_t>(stale));
            alcCaptureSamples(g_capture_dev, trash.data(), stale);
        }
        clear_capture_pending();
    }
    g_last_capture_tick_ms = now_ms;

    drain_capture_samples();
    process_complete_frames(ctx, g_active_reason, g_active_gated);

    if (g_pending_frames.size() >= voice_frames_per_packet)
        send_voice_batch(ctx, g_active_reason, false);

    if (g_active_reason == TransmitReason::selftest)
        g_mic_state.store(static_cast<std::uint8_t>(VoiceMicState::idle), std::memory_order_release);
    else if (voice_on && open_mode && g_mic_muted.load(std::memory_order_acquire))
        g_mic_state.store(static_cast<std::uint8_t>(VoiceMicState::muted), std::memory_order_release);
    else if (g_active_reason == TransmitReason::talk_key || (g_active_reason == TransmitReason::open_mic && g_gate.is_open()))
        g_mic_state.store(static_cast<std::uint8_t>(VoiceMicState::transmitting), std::memory_order_release);
    else
        g_mic_state.store(static_cast<std::uint8_t>(VoiceMicState::idle), std::memory_order_release);
}

void sync_device_generation()
{
    const u32 gen = ::Sound ? ::Sound->device_generation() : 0u;
    if (gen == g_last_device_gen)
        return;
    for (auto& s : g_speakers)
    {
        s.direct_out.clear_names_without_delete();
        s.radio_out.clear_names_without_delete();
        s.path.reset();
        s.radio_open = false;
        s.radio_closing = false;
        s.close_frames_left = 0;
    }
    g_last_device_gen = gen;
}

SpeakerSlot* find_speaker(std::uint64_t key)
{
    if (key == voice_selftest_key)
        return g_speakers[kSelftestSlotIndex].active ? &g_speakers[kSelftestSlotIndex] : nullptr;
    for (std::size_t i = 0; i < voice_max_speakers; ++i)
    {
        if (g_speakers[i].active && g_speakers[i].key == key)
            return &g_speakers[i];
    }
    return nullptr;
}

SpeakerSlot* claim_speaker(std::uint64_t key, const VoiceTickContext* ctx)
{
    if (key == voice_selftest_key)
    {
        auto& s = g_speakers[kSelftestSlotIndex];
        s.active = true;
        s.is_selftest = true;
        s.key = key;
        return &s;
    }
    if (auto* existing = find_speaker(key))
        return existing;
    for (std::size_t i = 0; i < voice_max_speakers; ++i)
    {
        if (!g_speakers[i].active)
        {
            g_speakers[i].active = true;
            g_speakers[i].is_selftest = false;
            g_speakers[i].key = key;
            return &g_speakers[i];
        }
    }
    // Evict an idle speaker whose avatar no longer exists.
    if (ctx && ctx->resolve_avatar)
    {
        const bool ctx_valid = (g_last_device_gen != 0);
        for (std::size_t i = 0; i < voice_max_speakers; ++i)
        {
            auto& s = g_speakers[i];
            if (!s.in_utterance && !ctx->resolve_avatar(s.key))
            {
                publish_talk_slot(i, 0, VoiceTalkState::none);
                s.release(ctx_valid);
                s.active = true;
                s.is_selftest = false;
                s.key = key;
                return &s;
            }
        }
    }
    return nullptr;
}

bool locate_speaker_head(SpeakerSlot& s, const VoiceTickContext& ctx, Fvector& out_pos)
{
    CObject* obj = ctx.resolve_avatar ? ctx.resolve_avatar(s.key) : nullptr;
    if (!obj || obj->getDestroy())
        return false;
    IRenderVisual* vis = obj->Visual();
    if (obj != s.cached_obj || vis != s.cached_visual)
    {
        s.cached_obj = obj;
        s.cached_visual = vis;
        s.cached_head_bone = BI_NONE;
        if (vis)
        {
            if (IKinematics* k = smart_cast<IKinematics*>(vis))
                s.cached_head_bone = k->LL_BoneID("bip01_head");
        }
    }
    if (vis && s.cached_head_bone != BI_NONE)
    {
        if (IKinematics* k = smart_cast<IKinematics*>(vis))
        {
            const Fmatrix& bone_xf = k->LL_GetTransform(s.cached_head_bone);
            Fmatrix world_xf;
            world_xf.mul_43(obj->XFORM(), bone_xf);
            out_pos = world_xf.c;
            s.last_head_pos = out_pos;
            s.has_head_pos = true;
            return true;
        }
    }
    out_pos = obj->Position();
    out_pos.y += 1.6f;
    s.last_head_pos = out_pos;
    s.has_head_pos = true;
    return true;
}

void deliver_frame_to_speaker(SpeakerSlot& s, std::array<std::int16_t, voice_frame_samples>& dry_pcm,
                              float interference_target, float noise_scale)
{
    const auto weights = s.path.weights();
    const bool feed_direct = (!s.path.on_radio() || s.path.is_fading()) && s.direct_out.created;
    const bool feed_radio = (!s.is_selftest && (s.path.on_radio() || s.path.is_fading()) && s.radio_out.created);
    (void)weights;

    if (feed_direct)
        s.direct_out.queue_frame(dry_pcm, &dry_pcm);

    if (feed_radio)
    {
        if (!s.radio_open)
        {
            voice_radio_begin(s.radio, static_cast<std::uint32_t>(s.key ^ (s.key >> 32)));
            s.radio_open = true;
        }
        auto filtered = dry_pcm;
        voice_radio_process(s.radio, filtered, interference_target, noise_scale);
        s.radio_out.queue_frame(filtered, &dry_pcm);
    }
}

void switch_speaker_path(SpeakerSlot& s, bool to_radio, float interference_target, float noise_scale)
{
    OutputChain& old_out = to_radio ? s.direct_out : s.radio_out;
    OutputChain& new_out = to_radio ? s.radio_out : s.direct_out;
    if (to_radio)
    {
        if (!s.radio_out.create(true, 0))
        {
            // Keep direct path when radio source cannot be created.
            s.path.reset();
            return;
        }
        voice_radio_begin(s.radio, static_cast<std::uint32_t>(s.key ^ (s.key >> 32)));
        s.radio_open = true;
    }
    else
    {
        if (!s.direct_out.create(false, ::Sound ? ::Sound->reverb_slot() : 0u))
            return;
    }

    const bool old_playing = old_out.is_playing();
    ALint sample_offset = 0;
    if (old_playing)
        alGetSourcei(old_out.source, AL_SAMPLE_OFFSET, &sample_offset);

    new_out.stop_and_reclaim();
    for (const auto& dry : old_out.history_pcm)
    {
        if (to_radio)
        {
            auto filtered = dry;
            voice_radio_process(s.radio, filtered, interference_target, noise_scale);
            new_out.queue_frame(filtered, &dry);
        }
        else
        {
            new_out.queue_frame(dry, &dry);
        }
    }

    if (old_playing && !new_out.queued_buffers.empty())
    {
        alSourcei(new_out.source, AL_SAMPLE_OFFSET, sample_offset);
        alSourcef(new_out.source, AL_GAIN, 0.0f);
        alSourcePlay(new_out.source);
        alGetError();
    }
    else
    {
        old_out.stop_and_reclaim();
    }
}

void tick_speaker(std::size_t slot_idx, SpeakerSlot& s, const VoiceTickContext& ctx, bool sound_ok)
{
    if (!s.active)
    {
        if (slot_idx < voice_max_speakers)
            publish_talk_slot(slot_idx, 0, VoiceTalkState::none);
        return;
    }
    if (!xrr_voice_enabled())
    {
        if (slot_idx < voice_max_speakers)
            publish_talk_slot(slot_idx, 0, VoiceTalkState::none);
        return;
    }

    const bool muted = (!s.is_selftest && g_mutes.is_muted(s.key));
    s.reorder.observe_tick_dt(ctx.dt_ms);

    if (s.in_utterance && (ctx.now_ms - s.last_packet_ms) >= voice_stream_end_ms)
        s.utterance_ending = true;

    // Abort stale closing squelch after a long hitch or load screen.
    if (s.utterance_ending && (ctx.now_ms - s.last_packet_ms) >= voice_stream_restart_ms)
    {
        s.direct_out.stop_and_reclaim();
        s.radio_out.stop_and_reclaim();
        s.in_utterance = false;
        s.utterance_ending = false;
        s.radio_open = false;
        s.radio_closing = false;
        s.close_frames_left = 0;
        if (slot_idx < voice_max_speakers)
            publish_talk_slot(slot_idx, 0, VoiceTalkState::none);
        return;
    }

    if (!s.in_utterance)
    {
        if (slot_idx < voice_max_speakers)
            publish_talk_slot(slot_idx, 0, VoiceTalkState::none);
        return;
    }

    if (muted || !sound_ok || s.decoder_failed)
    {
        if (muted && sound_ok)
        {
            if (s.direct_out.created && (!s.direct_out.queued_buffers.empty() || s.direct_out.is_playing()))
                s.direct_out.stop_and_reclaim();
            if (s.radio_out.created && (!s.radio_out.queued_buffers.empty() || s.radio_out.is_playing()))
                s.radio_out.stop_and_reclaim();
            s.radio_open = false;
            s.radio_closing = false;
            s.close_frames_left = 0;
        }
        const bool loud = (s.newest_loudness >= voice_talk_loudness) ||
            (s.has_last_loud && (ctx.now_ms - s.last_loud_ms) <= voice_talk_hold_ms);
        if (slot_idx < voice_max_speakers)
        {
            const VoiceTalkState st = (muted && loud) ? VoiceTalkState::muted : VoiceTalkState::none;
            publish_talk_slot(slot_idx, s.key, st);
        }
        return;
    }

    if (!s.direct_out.created)
        s.direct_out.create(s.is_selftest, s.is_selftest ? 0u : (::Sound ? ::Sound->reverb_slot() : 0u));

    s.direct_out.unqueue_processed();
    s.radio_out.unqueue_processed();
    if (s.direct_out.source_state() == AL_STOPPED)
        s.direct_out.stop_and_reclaim();
    if (s.radio_out.source_state() == AL_STOPPED)
        s.radio_out.stop_and_reclaim();

    OutputChain* active_out = (!s.is_selftest && s.path.on_radio() && s.radio_out.created)
        ? &s.radio_out
        : &s.direct_out;
    const std::size_t queued_before = active_out->queued_buffers.size();
    const std::size_t target_frames = s.reorder.target_depth_frames();

    // Backlog trim: keep decoder state continuous when falling behind.
    if (queued_before + s.reorder.pending_frames() > target_frames + 2u)
    {
        const auto step = s.reorder.next_frame();
        if (step.reset_decoder_before)
            s.decoder.reset();
        std::array<std::int16_t, voice_frame_samples> discard{};
        if (step.kind == VoiceReorderBuffer::StepFrame::Kind::encoded && step.encoded)
            s.decoder.decode(*step.encoded, discard);
        else if (step.kind == VoiceReorderBuffer::StepFrame::Kind::plc)
            s.decoder.decode_plc(discard);
        if (step.reset_decoder_after)
            s.decoder.reset();
        if (step.utterance_end)
            s.utterance_ending = true;
    }

    const float interf_target = (s.is_selftest || !ctx.interference_rule)
        ? 0.0f
        : std::max(voice_own_interference(), static_cast<float>(s.newest_interference) / 255.0f);
    const float noise_scale = static_cast<float>(xrr_voice_radio_noise()) * 0.01f;

    while (active_out->queued_buffers.size() < target_frames && !active_out->free_buffers.empty())
    {
        const auto step = s.reorder.next_frame();
        if (step.kind == VoiceReorderBuffer::StepFrame::Kind::none)
            break;
        if (step.reset_decoder_before)
            s.decoder.reset();
        std::array<std::int16_t, voice_frame_samples> pcm{};
        if (step.kind == VoiceReorderBuffer::StepFrame::Kind::encoded && step.encoded)
        {
            if (!s.decoder.decode(*step.encoded, pcm))
                s.decoder.decode_plc(pcm);
        }
        else
        {
            s.decoder.decode_plc(pcm);
        }
        if (step.reset_decoder_after)
            s.decoder.reset();
        if (step.utterance_end)
            s.utterance_ending = true;
        deliver_frame_to_speaker(s, pcm, interf_target, noise_scale);
    }

    // Position & direct level / occlusion.
    float direct_level = 1.0f;
    float direct_gain_factor = 1.0f;
    bool located = true;
    const float vol = static_cast<float>(xrr_voice_volume()) * 0.01f * psSoundVFactor;
    if (s.is_selftest)
    {
        if (s.direct_out.created)
            alSourcef(s.direct_out.source, AL_GAIN, std::clamp(vol, 0.0f, voice_max_gain));
    }
    else
    {
        Fvector head{};
        located = locate_speaker_head(s, ctx, head);
        if (located && s.direct_out.created)
        {
            alSource3f(s.direct_out.source, AL_POSITION, head.x, head.y, -head.z);
            alSourcef(s.direct_out.source, AL_MAX_DISTANCE, ctx.voice_range);
            alSourcef(s.direct_out.source, AL_ROLLOFF_FACTOR, psSoundRolloff);
            if (::Sound)
            {
                if (!s.occ_primed || (s.occ_tick % 3u) == 0u)
                {
                    const float target_occ = ::Sound->get_occlusion(head, 0.2f, &s.occ_cache);
                    if (!s.occ_primed)
                    {
                        s.occ_value = target_occ;
                        s.occ_primed = true;
                    }
                    else
                    {
                        const float lerp = std::clamp(ctx.dt_ms * 0.001f, 0.0f, 1.0f);
                        s.occ_value += (target_occ - s.occ_value) * lerp;
                    }
                }
                ++s.occ_tick;
            }
            const Fvector listener = ::Sound ? ::Sound->listener_position() : Fvector().set(0.f, 0.f, 0.f);
            const float dist = listener.distance_to(head);
            const float r = std::max(ctx.voice_range, 3.0f);
            const float lin_fade = std::clamp((r - dist) / (r - 2.0f), 0.0f, 1.0f);
            // OpenAL already applies inverse-distance rolloff to direct_out; use lin_fade * occlusion for AL_GAIN.
            direct_gain_factor = std::clamp(lin_fade * s.occ_value, 0.0f, 1.0f);
            // Keep full direct_level (with inverse-distance rolloff) for path selector hysteresis only.
            direct_level = VoicePathSelector::compute_direct_level(dist, ctx.voice_range, psSoundRolloff, s.occ_value);
        }
        else
        {
            direct_level = 0.0f;
            direct_gain_factor = 0.0f;
        }

        const bool was_fading = s.path.is_fading();
        const bool has_content = !active_out->queued_buffers.empty() || s.reorder.pending_frames() > 0;
        if (s.path.update(ctx.radio_rule, located, direct_level, active_out->is_playing(),
                          s.radio_closing, has_content, static_cast<std::uint32_t>(std::max(0.0f, ctx.dt_ms))))
        {
            switch_speaker_path(s, s.path.on_radio(), interf_target, noise_scale);
            active_out = (s.path.on_radio() && s.radio_out.created) ? &s.radio_out : &s.direct_out;
        }
        else if (was_fading && !s.path.is_fading())
        {
            OutputChain& outgoing = s.path.on_radio() ? s.direct_out : s.radio_out;
            outgoing.stop_and_reclaim();
        }

        const auto w = s.path.weights();
        if (s.direct_out.created)
        {
            const float direct_gain = std::clamp(vol * direct_gain_factor * w.direct, 0.0f, voice_max_gain);
            alSourcef(s.direct_out.source, AL_GAIN, direct_gain);
        }
        if (s.radio_out.created)
        {
            const float radio_vol = static_cast<float>(xrr_voice_radio_volume()) * 0.01f;
            const float radio_gain = std::clamp(vol * radio_vol * w.radio, 0.0f, voice_max_gain);
            alSourcef(s.radio_out.source, AL_GAIN, radio_gain);
        }
    }

    // Queue closing squelch tail on radio path when speech ends.
    if (!s.is_selftest && s.utterance_ending && s.path.on_radio() && s.radio_out.created &&
        s.reorder.pending_frames() == 0 && !s.radio_closing && s.radio_open)
    {
        voice_radio_arm_close(s.radio);
        s.radio_closing = true;
        s.close_frames_left = voice_radio_close_frames;
    }
    while (s.radio_closing && s.close_frames_left > 0 &&
           s.radio_out.queued_buffers.size() < target_frames && !s.radio_out.free_buffers.empty())
    {
        std::array<std::int16_t, voice_frame_samples> tail{};
        voice_radio_process(s.radio, tail, interf_target, noise_scale);
        s.radio_out.queue_frame(tail, nullptr);
        if (--s.close_frames_left == 0)
            s.radio_open = false;
    }

    if (active_out->created && !active_out->is_playing())
    {
        const bool ready = active_out->queued_buffers.size() >= target_frames ||
            (s.utterance_ending && !active_out->queued_buffers.empty());
        if (ready)
        {
            alSourcePlay(active_out->source);
            alGetError();
        }
    }

    const bool playing_now = active_out->is_playing();
    const bool loud = (s.newest_loudness >= voice_talk_loudness) ||
        (s.has_last_loud && (ctx.now_ms - s.last_loud_ms) <= voice_talk_hold_ms);
    if (slot_idx < voice_max_speakers)
    {
        if (playing_now && loud)
            publish_talk_slot(slot_idx, s.key, s.path.on_radio() ? VoiceTalkState::radio : VoiceTalkState::direct);
        else
            publish_talk_slot(slot_idx, 0, VoiceTalkState::none);
    }

    if (s.utterance_ending && s.reorder.pending_frames() == 0 &&
        s.direct_out.queued_buffers.empty() && s.radio_out.queued_buffers.empty() &&
        s.close_frames_left == 0)
    {
        s.direct_out.stop_and_reclaim();
        s.radio_out.stop_and_reclaim();
        s.in_utterance = false;
        s.utterance_ending = false;
        s.radio_open = false;
        s.radio_closing = false;
        if (slot_idx < voice_max_speakers)
            publish_talk_slot(slot_idx, 0, VoiceTalkState::none);
    }
}
} // namespace

void on_voice_ptt_key(bool down)
{
    if (!xrr_voice_enabled())
        return;
    if (xrr_voice_mode() == VoiceMode::open)
    {
        g_ptt_down.store(false, std::memory_order_release);
        if (down)
        {
            const bool now_muted = !g_mic_muted.load(std::memory_order_acquire);
            g_mic_muted.store(now_muted, std::memory_order_release);
            Msg("[xrRazom][voice] microphone %s", now_muted ? "muted" : "unmuted");
        }
        return;
    }
    g_ptt_down.store(down, std::memory_order_release);
}

std::uint8_t voice_talk_state(std::uint64_t player_id)
{
    if (player_id == 0 || !xrr_voice_enabled())
        return static_cast<std::uint8_t>(VoiceTalkState::none);
    for (const auto& slot : g_talk_slots)
    {
        if (slot.key.load(std::memory_order_acquire) == player_id)
            return slot.state.load(std::memory_order_acquire);
    }
    return static_cast<std::uint8_t>(VoiceTalkState::none);
}

bool is_voice_talking(std::uint64_t player_id)
{
    return voice_talk_state(player_id) != static_cast<std::uint8_t>(VoiceTalkState::none);
}

void voice_play_host_packet(const VoicePacket& pkt, std::uint32_t now_ms)
{
    if (!xrr_voice_enabled())
        return;
    SpeakerSlot* s = claim_speaker(pkt.speaker_id, nullptr);
    if (!s)
        return;
    if (!s->is_selftest && !s->decoder_failed && !s->decoder.ok())
    {
        if (!s->decoder.init())
        {
            s->decoder_failed = true;
            Msg("![xrRazom][voice] Opus decoder init failed for speaker %llu",
                static_cast<unsigned long long>(pkt.speaker_id));
        }
    }
    else if (s->is_selftest && !s->decoder_failed && !s->decoder.ok())
    {
        if (!s->decoder.init())
            s->decoder_failed = true;
    }

    s->in_utterance = true;
    s->utterance_ending = false;
    s->last_packet_ms = now_ms;
    s->newest_loudness = pkt.loudness;
    s->newest_interference = pkt.interference;
    if (pkt.loudness >= voice_talk_loudness)
    {
        s->last_loud_ms = now_ms;
        s->has_last_loud = true;
    }
    if (s->radio_closing)
    {
        s->radio_closing = false;
        s->close_frames_left = 0;
        s->radio_open = false;
    }
    if (s->is_selftest || !g_mutes.is_muted(pkt.speaker_id))
        s->reorder.push(pkt, now_ms);
}

void voice_tick(const VoiceTickContext& ctx, const std::vector<TimedVoicePacket>& inbound_packets)
{
    g_last_voice_tick_frame = Device.dwFrame;
    g_voice_tick_seen = true;
    sync_device_generation();
    voice_interference_tick(ctx.interference_rule, ctx.now_ms);
    capture_tick(&ctx, ctx.now_ms, true);

    if (xrr_voice_enabled())
    {
        for (const auto& timed : inbound_packets)
        {
            VoicePacket pkt = timed.packet;
            if (!ctx.is_host && pkt.speaker_id == 0)
            {
                if (ctx.host_wire_id == 0)
                    continue;
                pkt.speaker_id = ctx.host_wire_id;
            }
            if (!ctx.radio_rule && ctx.resolve_avatar && !ctx.resolve_avatar(pkt.speaker_id))
                continue;
            voice_play_host_packet(pkt, ctx.now_ms);
        }
    }

    const bool sound_ok = (g_last_device_gen != 0);
    for (std::size_t i = 0; i < kTotalSpeakerSlots; ++i)
        tick_speaker(i, g_speakers[i], ctx, sound_ok);
}

void voice_selftest_tick(std::uint32_t now_ms, float dt_ms, bool session_active)
{
    if (!g_selftest_on)
        return;
    if (g_voice_tick_seen && g_last_voice_tick_frame == Device.dwFrame)
        return;
    sync_device_generation();
    if (g_active_reason == TransmitReason::talk_key || g_active_reason == TransmitReason::open_mic)
        return;
    VoiceTickContext ctx;
    ctx.session_active = session_active;
    ctx.now_ms = now_ms;
    ctx.dt_ms = dt_ms;
    capture_tick(&ctx, now_ms, false);
    tick_speaker(kSelftestSlotIndex, g_speakers[kSelftestSlotIndex], ctx, g_last_device_gen != 0);
}

void voice_on_peer_left(std::uint64_t player_id)
{
    const bool ctx_valid = (::Sound && ::Sound->device_generation() == g_last_device_gen && g_last_device_gen != 0);
    for (std::size_t i = 0; i < voice_max_speakers; ++i)
    {
        if (g_speakers[i].active && g_speakers[i].key == player_id)
        {
            publish_talk_slot(i, 0, VoiceTalkState::none);
            g_speakers[i].release(ctx_valid);
        }
    }
}

void voice_end_session()
{
    stop_selftest_internal("");
    close_capture_device();
    g_encoder.shutdown();
    g_denoiser.shutdown();
    clear_capture_pending();
    g_active_reason = TransmitReason::none;
    g_active_gated = false;
    g_encoder_failed = false;
    g_denoiser_failed = false;
    g_capture_failed_logged = false;
    g_capture_tick_primed = false;
    g_ptt_down.store(false, std::memory_order_release);
    g_mic_muted.store(false, std::memory_order_release);
    g_mic_state.store(static_cast<std::uint8_t>(VoiceMicState::idle), std::memory_order_release);
    g_wire_seq = 0;
    g_selftest_seq = 0;
    g_last_voice_tick_frame = 0;
    g_voice_tick_seen = false;

    const bool ctx_valid = (::Sound && ::Sound->device_generation() == g_last_device_gen && g_last_device_gen != 0);
    for (std::size_t i = 0; i < kTotalSpeakerSlots; ++i)
    {
        if (i < voice_max_speakers)
            publish_talk_slot(i, 0, VoiceTalkState::none);
        g_speakers[i].release(ctx_valid);
    }
    g_mutes.clear();
    voice_interference_reset();
}

bool voice_is_muted(std::uint64_t player_id)
{
    return g_mutes.is_muted(player_id);
}

bool voice_set_muted(std::uint64_t player_id, bool muted)
{
    const bool changed = muted ? g_mutes.mute(player_id) : g_mutes.unmute(player_id);
    if (changed)
    {
        if (auto* s = find_speaker(player_id))
        {
            s->reorder.reset();
            if (muted)
            {
                s->direct_out.stop_and_reclaim();
                s->radio_out.stop_and_reclaim();
                s->radio_open = false;
                s->radio_closing = false;
                s->close_frames_left = 0;
            }
        }
    }
    return changed;
}

std::uint8_t voice_mic_state()
{
    return g_mic_state.load(std::memory_order_acquire);
}

std::vector<std::string> voice_list_capture_devices()
{
    std::vector<std::string> out;
    const ALCchar* list = alcGetString(nullptr, ALC_CAPTURE_DEVICE_SPECIFIER);
    if (!list)
        return out;
    const char* p = list;
    while (*p)
    {
        const std::string_view full(p);
        out.push_back(strip_openal_prefix(full));
        p += full.size() + 1;
    }
    return out;
}

std::string voice_selftest_set(bool on, bool session_active)
{
    if (!on)
    {
        stop_selftest_internal("");
        return {};
    }
    if (!xrr_voice_enabled())
    {
        g_selftest_status = "off ui_xrr_selftest_voice_off";
        return "ui_xrr_selftest_voice_off";
    }
    if (g_encoder_failed)
    {
        g_selftest_status = "off ui_xrr_selftest_failed";
        return "ui_xrr_selftest_failed";
    }
    if (!::Sound || ::Sound->device_generation() == 0)
    {
        g_selftest_status = "off ui_xrr_selftest_no_sound";
        return "ui_xrr_selftest_no_sound";
    }
    if (!IsMainMenuActive())
    {
        g_selftest_status = "off ui_xrr_selftest_failed";
        return "ui_xrr_selftest_failed";
    }
    if (voice_list_capture_devices().empty())
    {
        g_selftest_status = "off ui_xrr_selftest_no_mic";
        return "ui_xrr_selftest_no_mic";
    }
    if (!ensure_encoder())
    {
        g_selftest_status = "off ui_xrr_selftest_failed";
        return "ui_xrr_selftest_failed";
    }
    if (!open_capture_device(Device.dwTimeGlobal, true))
    {
        g_selftest_status = "off ui_xrr_selftest_mic_open_failed";
        return "ui_xrr_selftest_mic_open_failed";
    }

    g_selftest_on = true;
    g_selftest_session_flag = session_active;
    g_selftest_status = "on";
    return {};
}

std::string_view voice_selftest_status()
{
    return g_selftest_status;
}

bool voice_selftest_active()
{
    return g_selftest_on;
}

VoiceStatusSnapshot voice_status_snapshot()
{
    VoiceStatusSnapshot snap;
    snap.enabled = xrr_voice_enabled();
    snap.encoder_ok = g_encoder.ok();
    snap.denoiser_rnnoise = VoiceDenoiser::has_rnnoise();
    snap.capture_open = (g_capture_dev != nullptr);
    snap.selftest_active = g_selftest_on;
    snap.mic_muted = g_mic_muted.load(std::memory_order_acquire);
    snap.device_gen = ::Sound ? ::Sound->device_generation() : 0u;
    snap.mic_state = g_mic_state.load(std::memory_order_acquire);
    snap.interference = voice_own_interference();
    snap.mute_count = g_mutes.count();
    return snap;
}
} // namespace xrr
