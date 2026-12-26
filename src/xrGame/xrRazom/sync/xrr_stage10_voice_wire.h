#pragma once

#include "../core/xrr_wire.h"
#include "../net/xrr_messages.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xrr
{
inline constexpr std::uint32_t voice_sample_rate = 48000u;
inline constexpr std::size_t voice_frame_samples = 960u;    // 20 ms at 48 kHz
inline constexpr std::size_t voice_rnnoise_samples = 480u;  // 10 ms at 48 kHz
inline constexpr std::uint32_t voice_frame_ms = 20u;
inline constexpr std::size_t voice_frames_per_packet = 2u;
inline constexpr std::size_t voice_max_frames = 6u;
inline constexpr std::size_t voice_max_frame_bytes = 96u;
inline constexpr std::size_t voice_header_bytes = 14u;      // u64 speaker + u16 seq + u8 flags + u8 loudness + u8 interf + u8 count
inline constexpr std::size_t voice_max_payload_bytes = 600u;
inline constexpr std::uint8_t voice_flag_end = 0x01u;
inline constexpr std::uint8_t voice_flag_reserved_mask = 0xFEu;

inline constexpr std::uint32_t voice_stream_end_ms = 300u;
inline constexpr std::uint32_t voice_stream_restart_ms = 1000u;
inline constexpr std::uint32_t voice_max_queue_age_ms = 300u;
inline constexpr std::uint32_t voice_host_max_packets_per_s = 60u;

inline constexpr float voice_loudness_floor_dbfs = -60.0f;
inline constexpr std::uint8_t voice_talk_loudness = 65u;    // ~ -45 dBFS
inline constexpr std::uint32_t voice_talk_hold_ms = 150u;

inline constexpr std::uint8_t voice_min_range = 5u;
inline constexpr std::uint8_t voice_max_range = 100u;
inline constexpr std::uint8_t voice_default_range = 30u;

inline constexpr std::size_t voice_max_mutes = 16u;
inline constexpr std::size_t voice_max_speakers = 4u;
inline constexpr std::size_t voice_reorder_slots = 4u;
inline constexpr std::size_t voice_al_buffers = 15u;        // 300 ms
inline constexpr std::size_t voice_max_drain_frames = 6u;   // 120 ms cap per tick
inline constexpr std::uint32_t voice_stall_ms = 250u;
inline constexpr std::uint64_t voice_selftest_key = ~std::uint64_t{0};

inline constexpr float voice_depth_min_ms = 80.0f;
inline constexpr float voice_depth_max_ms = 240.0f;
inline constexpr float voice_radio_enter_level = 0.12f;
inline constexpr float voice_radio_leave_level = 0.20f;
inline constexpr std::uint32_t voice_path_dwell_ms = 300u;
inline constexpr std::uint32_t voice_crossfade_ms = 200u;
inline constexpr float voice_max_gain = 2.0f;

inline constexpr float voice_gate_open_prob = 0.6f;
inline constexpr float voice_gate_open_span = 0.3f;
inline constexpr float voice_gate_close_ratio = 0.5f;
inline constexpr std::uint32_t voice_gate_open_halves = 2u;
inline constexpr std::uint32_t voice_gate_hangover_halves = 40u; // 400 ms
inline constexpr std::size_t voice_preroll_frames = 2u;          // 40 ms

enum class VoiceMode : std::uint8_t
{
    ptt = 0,
    open = 1,
};

enum class VoiceTalkState : std::uint8_t
{
    none = 0,
    direct = 1,
    radio = 2,
    muted = 3,
};

enum class VoiceMicState : std::uint8_t
{
    idle = 0,
    transmitting = 1,
    muted = 2,
};

struct VoicePacket
{
    std::uint64_t speaker_id = 0;
    std::uint16_t seq = 0;
    std::uint8_t flags = 0;
    std::uint8_t loudness = 0;
    std::uint8_t interference = 0;
    std::vector<std::vector<std::uint8_t>> frames;

    bool operator==(const VoicePacket&) const = default;
};

struct TimedVoicePacket
{
    VoicePacket packet;
    std::uint64_t recv_ms = 0;
};

inline std::uint8_t compute_voice_loudness(std::span<const std::int16_t> pcm)
{
    if (pcm.empty())
        return 0;
    double sum_sq = 0.0;
    for (const std::int16_t s : pcm)
    {
        const double v = static_cast<double>(s) / 32768.0;
        sum_sq += v * v;
    }
    const double rms = std::sqrt(sum_sq / static_cast<double>(pcm.size()));
    if (rms <= 1.0e-9)
        return 0;
    const double dbfs = 20.0 * std::log10(rms);
    if (dbfs < static_cast<double>(voice_loudness_floor_dbfs))
        return 0;
    const double norm = std::clamp((dbfs - static_cast<double>(voice_loudness_floor_dbfs)) /
                                       (0.0 - static_cast<double>(voice_loudness_floor_dbfs)),
                                   0.0, 1.0);
    return static_cast<std::uint8_t>(std::clamp(1.0 + std::lround(norm * 254.0), 1.0, 255.0));
}

inline std::expected<WireBytes, std::string> encode_voice_packet(const VoicePacket& pkt)
{
    if ((pkt.flags & voice_flag_reserved_mask) != 0)
        return std::unexpected("PLAYER_VOICE reserved flag set");
    if (pkt.frames.empty() || pkt.frames.size() > voice_max_frames)
        return std::unexpected("PLAYER_VOICE frame count out of range");

    std::size_t payload_size = voice_header_bytes;
    for (const auto& f : pkt.frames)
    {
        if (f.empty() || f.size() > voice_max_frame_bytes)
            return std::unexpected("PLAYER_VOICE frame length out of range");
        payload_size += 1u + f.size();
    }
    if (payload_size > voice_max_payload_bytes)
        return std::unexpected("PLAYER_VOICE payload exceeds limit");

    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PLAYER_VOICE));
    w.u64(pkt.speaker_id);
    w.u16(pkt.seq);
    w.u8(pkt.flags);
    w.u8(pkt.loudness);
    w.u8(pkt.interference);
    w.u8(static_cast<std::uint8_t>(pkt.frames.size()));
    for (const auto& f : pkt.frames)
    {
        w.u8(static_cast<std::uint8_t>(f.size()));
        w.bytes(f);
    }
    return std::move(w).take();
}

inline std::expected<VoicePacket, std::string> decode_voice_packet(std::span<const std::uint8_t> packet)
{
    if (packet.empty() || packet.front() != static_cast<std::uint8_t>(MessageType::PLAYER_VOICE))
        return std::unexpected("PLAYER_VOICE type mismatch");
    const auto payload = packet.subspan(1);
    if (payload.size() < voice_header_bytes || payload.size() > voice_max_payload_bytes)
        return std::unexpected("PLAYER_VOICE payload size out of range");

    WireReader r(payload);
    VoicePacket pkt;
    pkt.speaker_id = r.u64();
    pkt.seq = r.u16();
    pkt.flags = r.u8();
    pkt.loudness = r.u8();
    pkt.interference = r.u8();
    const std::uint8_t count = r.u8();
    if (!r.good())
        return std::unexpected("PLAYER_VOICE malformed header");
    if ((pkt.flags & voice_flag_reserved_mask) != 0)
        return std::unexpected("PLAYER_VOICE reserved flag set");
    if (count == 0 || count > voice_max_frames)
        return std::unexpected("PLAYER_VOICE frame count out of range");

    pkt.frames.reserve(count);
    for (std::uint8_t i = 0; i < count; ++i)
    {
        const std::uint8_t len = r.u8();
        if (!r.good() || len == 0 || len > voice_max_frame_bytes)
            return std::unexpected("PLAYER_VOICE frame length out of range");
        const auto bytes = r.bytes(len);
        if (!r.good())
            return std::unexpected("PLAYER_VOICE truncated frame");
        pkt.frames.emplace_back(bytes.begin(), bytes.end());
    }
    if (!r.finished())
        return std::unexpected("PLAYER_VOICE trailing bytes");
    return pkt;
}

class VoiceRateLimiter
{
public:
    struct Window
    {
        std::uint64_t window_start_ms = 0;
        std::uint32_t count = 0;
        bool initialized = false;
    };

    bool allow(std::uint64_t peer_id, std::uint64_t now_ms)
    {
        auto& w = windows_[peer_id];
        if (!w.initialized || now_ms < w.window_start_ms || (now_ms - w.window_start_ms) >= 1000u)
        {
            w.window_start_ms = now_ms;
            w.count = 0;
            w.initialized = true;
        }
        if (w.count >= voice_host_max_packets_per_s)
        {
            ++capped_;
            return false;
        }
        ++w.count;
        return true;
    }

    void record_invalid() { ++invalid_; }
    void record_local_play() { ++local_plays_; }
    void record_forward(std::uint64_t listener_id) { ++forwarded_[listener_id]; }

    void drop_peer(std::uint64_t peer_id)
    {
        windows_.erase(peer_id);
        forwarded_.erase(peer_id);
    }

    void clear()
    {
        windows_.clear();
        forwarded_.clear();
        invalid_ = 0;
        capped_ = 0;
        local_plays_ = 0;
    }

    std::uint64_t invalid() const { return invalid_; }
    std::uint64_t capped() const { return capped_; }
    std::uint64_t local_plays() const { return local_plays_; }
    const std::unordered_map<std::uint64_t, std::uint64_t>& forwarded() const { return forwarded_; }

private:
    std::unordered_map<std::uint64_t, Window> windows_;
    std::unordered_map<std::uint64_t, std::uint64_t> forwarded_;
    std::uint64_t invalid_ = 0;
    std::uint64_t capped_ = 0;
    std::uint64_t local_plays_ = 0;
};

class VoiceMuteTable
{
public:
    bool mute(std::uint64_t player_id)
    {
        if (player_id == 0)
            return false;
        if (is_muted(player_id))
            return false;
        if (size_ < voice_max_mutes)
        {
            entries_[size_++] = player_id;
            return true;
        }
        // Evict oldest entry (FIFO ring order).
        for (std::size_t i = 1; i < voice_max_mutes; ++i)
            entries_[i - 1] = entries_[i];
        entries_[voice_max_mutes - 1] = player_id;
        return true;
    }

    bool unmute(std::uint64_t player_id)
    {
        for (std::size_t i = 0; i < size_; ++i)
        {
            if (entries_[i] == player_id)
            {
                for (std::size_t j = i + 1; j < size_; ++j)
                    entries_[j - 1] = entries_[j];
                entries_[--size_] = 0;
                return true;
            }
        }
        return false;
    }

    bool is_muted(std::uint64_t player_id) const
    {
        if (player_id == 0)
            return false;
        for (std::size_t i = 0; i < size_; ++i)
        {
            if (entries_[i] == player_id)
                return true;
        }
        return false;
    }

    std::size_t count() const { return size_; }

    void clear()
    {
        entries_.fill(0);
        size_ = 0;
    }

private:
    std::array<std::uint64_t, voice_max_mutes> entries_{};
    std::size_t size_ = 0;
};

class VoiceOpenMicGate
{
public:
    struct FrameResult
    {
        bool emit_open = false;
        bool emit_close = false;
        bool gate_open = false;
        std::size_t emit_count = 0;
        std::array<std::array<std::int16_t, voice_frame_samples>, voice_preroll_frames + 1u> frames{};
    };

    static float open_threshold(int sensitivity)
    {
        const float s = static_cast<float>(std::clamp(sensitivity, 0, 100));
        return std::clamp(voice_gate_open_prob + voice_gate_open_span * (50.0f - s) / 50.0f, 0.0f, 1.0f);
    }

    static float close_threshold(int sensitivity)
    {
        return open_threshold(sensitivity) * voice_gate_close_ratio;
    }

    void reset()
    {
        open_ = false;
        above_run_ = 0;
        below_run_ = 0;
        preroll_count_ = 0;
        preroll_head_ = 0;
    }

    bool is_open() const { return open_; }

    FrameResult process(float vad_prob_0, float vad_prob_1, int sensitivity,
                        std::span<const std::int16_t, voice_frame_samples> frame_pcm)
    {
        FrameResult res{};
        const bool was_open = open_;
        bool opened_now = false;
        bool closed_now = false;

        const float probs[2]{vad_prob_0, vad_prob_1};
        const float open_th = open_threshold(sensitivity);
        const float close_th = close_threshold(sensitivity);
        for (const float p : probs)
        {
            if (!open_)
            {
                if (p > open_th)
                {
                    if (++above_run_ >= voice_gate_open_halves)
                    {
                        open_ = true;
                        opened_now = true;
                        above_run_ = 0;
                        below_run_ = 0;
                    }
                }
                else
                {
                    above_run_ = 0;
                }
            }
            else
            {
                if (p < close_th)
                {
                    if (++below_run_ >= voice_gate_hangover_halves)
                    {
                        open_ = false;
                        closed_now = true;
                        below_run_ = 0;
                        above_run_ = 0;
                    }
                }
                else
                {
                    below_run_ = 0;
                }
            }
        }

        if (opened_now)
        {
            res.emit_open = true;
            std::size_t out_idx = 0;
            // Emit stored pre-roll frames oldest-first, then the triggering frame.
            const std::size_t start = (preroll_head_ + voice_preroll_frames - preroll_count_) % voice_preroll_frames;
            for (std::size_t i = 0; i < preroll_count_; ++i)
            {
                res.frames[out_idx++] = preroll_[(start + i) % voice_preroll_frames];
            }
            std::copy_n(frame_pcm.data(), voice_frame_samples, res.frames[out_idx++].data());
            res.emit_count = out_idx;
            preroll_count_ = 0;
            preroll_head_ = 0;
        }
        else if (was_open && closed_now)
        {
            res.emit_close = true;
            std::copy_n(frame_pcm.data(), voice_frame_samples, res.frames[0].data());
            res.emit_count = 1;
        }
        else if (open_)
        {
            std::copy_n(frame_pcm.data(), voice_frame_samples, res.frames[0].data());
            res.emit_count = 1;
        }
        else
        {
            std::copy_n(frame_pcm.data(), voice_frame_samples, preroll_[preroll_head_].data());
            preroll_head_ = (preroll_head_ + 1u) % voice_preroll_frames;
            if (preroll_count_ < voice_preroll_frames)
                ++preroll_count_;
        }

        res.gate_open = open_;
        return res;
    }

private:
    bool open_ = false;
    std::uint32_t above_run_ = 0;
    std::uint32_t below_run_ = 0;
    std::size_t preroll_count_ = 0;
    std::size_t preroll_head_ = 0;
    std::array<std::array<std::int16_t, voice_frame_samples>, voice_preroll_frames> preroll_{};
};

class VoiceReorderBuffer
{
public:
    struct StepFrame
    {
        enum class Kind : std::uint8_t
        {
            none = 0,
            encoded = 1,
            plc = 2,
        };

        Kind kind = Kind::none;
        const std::vector<std::uint8_t>* encoded = nullptr;
        bool reset_decoder_before = false;
        bool reset_decoder_after = false;
        bool utterance_end = false;
        std::uint8_t loudness = 0;
        std::uint8_t interference = 0;
    };

    static std::int32_t seq_diff(std::uint16_t a, std::uint16_t b)
    {
        return static_cast<std::int32_t>(static_cast<std::int16_t>(static_cast<std::uint16_t>(a - b)));
    }

    void reset()
    {
        stream_open_ = false;
        expected_seq_ = 0;
        active_.reset();
        last_encoded_.clear();
        active_frame_idx_ = 0;
        slots_ = {};
        waiting_loss_tick_ = false;
        pending_plc_frames_ = 0;
        consecutive_losses_ = 0;
        pending_decoder_reset_ = false;
        last_arrival_ms_ = 0;
        last_pkt_audio_ms_ = 0;
        jitter_ms_ = 0.0f;
        smooth_frame_ms_ = 16.67f;
        target_depth_frames_ = 4u;
        newest_loudness_ = 0;
        newest_interference_ = 0;
    }

    void observe_tick_dt(float dt_ms)
    {
        if (std::isfinite(dt_ms) && dt_ms > 0.0f && dt_ms < 500.0f)
            smooth_frame_ms_ += (dt_ms - smooth_frame_ms_) * (1.0f / 16.0f);
    }

    std::size_t target_depth_frames() const { return target_depth_frames_; }
    float jitter_ms() const { return jitter_ms_; }
    bool stream_open() const { return stream_open_; }
    std::uint8_t newest_loudness() const { return newest_loudness_; }
    std::uint8_t newest_interference() const { return newest_interference_; }

    std::size_t pending_frames() const
    {
        std::size_t total = pending_plc_frames_;
        if (active_ && active_frame_idx_ < active_->frames.size())
            total += active_->frames.size() - active_frame_idx_;
        for (const auto& s : slots_)
            if (s)
                total += s->frames.size();
        return total;
    }

    bool push(const VoicePacket& pkt, std::uint64_t now_ms)
    {
        const bool restart = !stream_open_ || (now_ms >= last_arrival_ms_ && (now_ms - last_arrival_ms_) >= voice_stream_restart_ms);
        if (stream_open_ && !restart && pkt.seq == static_cast<std::uint16_t>(last_seq_ + 1u))
        {
            const float gap = (now_ms >= last_arrival_ms_) ? static_cast<float>(now_ms - last_arrival_ms_) : 0.0f;
            const float dev = std::fabs(gap - static_cast<float>(last_pkt_audio_ms_));
            jitter_ms_ += (dev - jitter_ms_) * (1.0f / 8.0f);
        }

        last_arrival_ms_ = now_ms;
        last_seq_ = pkt.seq;
        last_pkt_audio_ms_ = static_cast<std::uint32_t>(pkt.frames.size() * voice_frame_ms);
        newest_loudness_ = pkt.loudness;
        newest_interference_ = pkt.interference;

        if (restart)
        {
            begin_utterance(pkt.seq);
            active_ = pkt;
            active_frame_idx_ = 0;
            expected_seq_ = static_cast<std::uint16_t>(pkt.seq + 1u);
            return true;
        }

        // If we are currently waiting for the active packet to finish, compare relative to next expected seq.
        const std::int32_t ahead = seq_diff(pkt.seq, expected_seq_);
        if (ahead < 0)
            return false; // Duplicate or older than expected.

        if (ahead == 0)
        {
            if (!active_ && pending_plc_frames_ == 0)
            {
                active_ = pkt;
                active_frame_idx_ = 0;
                expected_seq_ = static_cast<std::uint16_t>(pkt.seq + 1u);
                waiting_loss_tick_ = false;
                consecutive_losses_ = 0;
                return true;
            }
            // Active still draining: hold in slot 0 if not already present.
            return insert_slot(pkt);
        }

        if (ahead >= static_cast<std::int32_t>(voice_reorder_slots))
        {
            if (active_ || has_slot(expected_seq_))
                return false; // Expected packet still held/decoding.
            // Expected is lost: jump stream to this packet and reset decoder.
            slots_ = {};
            active_ = pkt;
            active_frame_idx_ = 0;
            expected_seq_ = static_cast<std::uint16_t>(pkt.seq + 1u);
            pending_plc_frames_ = 0;
            waiting_loss_tick_ = false;
            consecutive_losses_ = 0;
            pending_decoder_reset_ = true;
            return true;
        }

        return insert_slot(pkt);
    }

    StepFrame next_frame()
    {
        StepFrame out{};
        if (pending_decoder_reset_)
        {
            out.reset_decoder_before = true;
            pending_decoder_reset_ = false;
        }

        if (pending_plc_frames_ > 0)
        {
            --pending_plc_frames_;
            out.kind = StepFrame::Kind::plc;
            out.loudness = newest_loudness_;
            out.interference = newest_interference_;
            return out;
        }

        if (!active_)
        {
            if (!promote_expected_or_conceal())
                return out;
            if (pending_decoder_reset_)
            {
                out.reset_decoder_before = true;
                pending_decoder_reset_ = false;
            }
            if (pending_plc_frames_ > 0)
            {
                --pending_plc_frames_;
                out.kind = StepFrame::Kind::plc;
                out.loudness = newest_loudness_;
                out.interference = newest_interference_;
                return out;
            }
            if (!active_)
                return out;
        }

        last_encoded_ = std::move(active_->frames[active_frame_idx_]);
        out.kind = StepFrame::Kind::encoded;
        out.encoded = &last_encoded_;
        out.loudness = active_->loudness;
        out.interference = active_->interference;
        ++active_frame_idx_;
        consecutive_losses_ = 0;

        if (active_frame_idx_ >= active_->frames.size())
        {
            if ((active_->flags & voice_flag_end) != 0)
            {
                out.utterance_end = true;
                out.reset_decoder_after = true;
            }
            active_.reset();
            active_frame_idx_ = 0;
        }
        return out;
    }

private:
    void begin_utterance(std::uint16_t seq)
    {
        stream_open_ = true;
        expected_seq_ = seq;
        active_.reset();
        last_encoded_.clear();
        active_frame_idx_ = 0;
        slots_ = {};
        waiting_loss_tick_ = false;
        pending_plc_frames_ = 0;
        consecutive_losses_ = 0;
        pending_decoder_reset_ = true;

        const float raw_ms = std::clamp(voice_depth_min_ms + jitter_ms_ + 2.0f * smooth_frame_ms_,
                                        voice_depth_min_ms, voice_depth_max_ms);
        target_depth_frames_ = static_cast<std::size_t>(std::ceil(raw_ms / static_cast<float>(voice_frame_ms)));
        target_depth_frames_ = std::clamp<std::size_t>(target_depth_frames_, 4u, 12u);
    }

    bool has_slot(std::uint16_t seq) const
    {
        for (const auto& s : slots_)
            if (s && s->seq == seq)
                return true;
        return false;
    }

    bool insert_slot(const VoicePacket& pkt)
    {
        if (has_slot(pkt.seq))
            return false;
        for (auto& s : slots_)
        {
            if (!s)
            {
                s = pkt;
                return true;
            }
        }
        return false;
    }

    bool promote_expected_or_conceal()
    {
        for (auto& s : slots_)
        {
            if (s && s->seq == expected_seq_)
            {
                active_ = std::move(*s);
                s.reset();
                active_frame_idx_ = 0;
                expected_seq_ = static_cast<std::uint16_t>(active_->seq + 1u);
                waiting_loss_tick_ = false;
                return true;
            }
        }

        // Check if any later packet is held.
        std::size_t oldest_idx = voice_reorder_slots;
        std::int32_t oldest_ahead = 1 << 30;
        for (std::size_t i = 0; i < voice_reorder_slots; ++i)
        {
            if (!slots_[i])
                continue;
            const std::int32_t d = seq_diff(slots_[i]->seq, expected_seq_);
            if (d > 0 && d < oldest_ahead)
            {
                oldest_ahead = d;
                oldest_idx = i;
            }
        }
        if (oldest_idx == voice_reorder_slots)
            return false;

        if (!waiting_loss_tick_)
        {
            waiting_loss_tick_ = true;
            return false;
        }
        waiting_loss_tick_ = false;

        if (consecutive_losses_ >= 1u)
        {
            // Second consecutive loss: reset decoder and jump to oldest held packet.
            active_ = std::move(*slots_[oldest_idx]);
            slots_[oldest_idx].reset();
            active_frame_idx_ = 0;
            expected_seq_ = static_cast<std::uint16_t>(active_->seq + 1u);
            consecutive_losses_ = 0;
            pending_decoder_reset_ = true;
            return true;
        }

        // First missing packet: emit 2 PLC frames and advance expected_seq.
        ++consecutive_losses_;
        expected_seq_ = static_cast<std::uint16_t>(expected_seq_ + 1u);
        pending_plc_frames_ = voice_frames_per_packet;
        return true;
    }

    bool stream_open_ = false;
    std::uint16_t expected_seq_ = 0;
    std::uint16_t last_seq_ = 0;
    std::optional<VoicePacket> active_;
    std::vector<std::uint8_t> last_encoded_;
    std::size_t active_frame_idx_ = 0;
    std::array<std::optional<VoicePacket>, voice_reorder_slots> slots_{};
    bool waiting_loss_tick_ = false;
    std::size_t pending_plc_frames_ = 0;
    std::uint32_t consecutive_losses_ = 0;
    bool pending_decoder_reset_ = false;
    std::uint64_t last_arrival_ms_ = 0;
    std::uint32_t last_pkt_audio_ms_ = 0;
    float jitter_ms_ = 0.0f;
    float smooth_frame_ms_ = 16.67f;
    std::size_t target_depth_frames_ = 4u;
    std::uint8_t newest_loudness_ = 0;
    std::uint8_t newest_interference_ = 0;
};

class VoicePathSelector
{
public:
    struct Weights
    {
        float direct = 1.0f;
        float radio = 0.0f;
    };

    static float compute_direct_level(float dist, float range, float rolloff, float occlusion)
    {
        const float r = std::max(range, 3.0f);
        const float lin = std::clamp((r - dist) / (r - 2.0f), 0.0f, 1.0f);
        const float clamped_dist = std::clamp(dist, 2.0f, r);
        const float ro = std::max(rolloff, 0.0f);
        const float inv = 2.0f / (2.0f + ro * (clamped_dist - 2.0f));
        return std::clamp(lin * inv * std::clamp(occlusion, 0.0f, 1.0f), 0.0f, 1.0f);
    }

    void reset()
    {
        on_radio_ = false;
        pending_switch_ = false;
        pending_target_radio_ = false;
        dwell_ms_ = 0;
        fading_ = false;
        fade_elapsed_ms_ = 0;
    }

    bool on_radio() const { return on_radio_; }
    bool is_fading() const { return fading_; }

    // Returns true on the tick where a path switch starts.
    bool update(bool radio_rule, bool located, float direct_level, bool playing,
                bool closing_squelch, bool has_content, std::uint32_t dt_ms)
    {
        if (fading_)
        {
            fade_elapsed_ms_ += dt_ms;
            if (fade_elapsed_ms_ >= voice_crossfade_ms)
            {
                fading_ = false;
                fade_elapsed_ms_ = voice_crossfade_ms;
            }
            return false;
        }

        if (closing_squelch || !has_content)
        {
            pending_switch_ = false;
            dwell_ms_ = 0;
            return false;
        }

        bool want_radio = false;
        if (radio_rule)
        {
            if (!located)
                want_radio = true;
            else if (on_radio_)
                want_radio = !(direct_level > voice_radio_leave_level);
            else
                want_radio = (direct_level < voice_radio_enter_level);
        }

        if (want_radio == on_radio_)
        {
            pending_switch_ = false;
            dwell_ms_ = 0;
            return false;
        }

        const bool immediate = !playing || !located || !radio_rule;
        if (!immediate)
        {
            if (!pending_switch_ || pending_target_radio_ != want_radio)
            {
                pending_switch_ = true;
                pending_target_radio_ = want_radio;
                dwell_ms_ = 0;
            }
            dwell_ms_ += dt_ms;
            if (dwell_ms_ < voice_path_dwell_ms)
                return false;
        }

        pending_switch_ = false;
        dwell_ms_ = 0;
        on_radio_ = want_radio;
        if (playing)
        {
            fading_ = true;
            fade_elapsed_ms_ = 0;
        }
        else
        {
            fading_ = false;
            fade_elapsed_ms_ = 0;
        }
        return true;
    }

    Weights weights() const
    {
        if (!fading_)
            return on_radio_ ? Weights{0.0f, 1.0f} : Weights{1.0f, 0.0f};
        const float t = std::clamp(static_cast<float>(fade_elapsed_ms_) / static_cast<float>(voice_crossfade_ms),
                                   0.0f, 1.0f);
        return on_radio_ ? Weights{1.0f - t, t} : Weights{t, 1.0f - t};
    }

private:
    bool on_radio_ = false;
    bool pending_switch_ = false;
    bool pending_target_radio_ = false;
    std::uint32_t dwell_ms_ = 0;
    bool fading_ = false;
    std::uint32_t fade_elapsed_ms_ = 0;
};
} // namespace xrr
