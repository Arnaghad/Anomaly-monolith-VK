#include "sync/xrr_stage10_voice_wire.h"
#include "voice/xrr_voice_codec.h"
#include "voice/xrr_voice_radio.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <string>
#include <vector>

namespace
{
int failures = 0;

void check(bool cond, const char* msg)
{
    if (!cond)
    {
        std::cerr << "FAIL: " << msg << '\n';
        ++failures;
    }
}

void fill_sine(std::array<std::int16_t, xrr::voice_frame_samples>& pcm, float hz, float amp, std::size_t offset = 0)
{
    constexpr double two_pi = 2.0 * std::numbers::pi_v<double>;
    for (std::size_t i = 0; i < pcm.size(); ++i)
    {
        const double t = static_cast<double>(offset + i) / static_cast<double>(xrr::voice_sample_rate);
        const double s = std::sin(two_pi * static_cast<double>(hz) * t) * static_cast<double>(amp);
        pcm[i] = static_cast<std::int16_t>(std::lround(std::clamp(s, -32767.0, 32767.0)));
    }
}

double compute_rms(std::span<const std::int16_t> pcm)
{
    if (pcm.empty())
        return 0.0;
    double sum = 0.0;
    for (const std::int16_t s : pcm)
    {
        const double v = static_cast<double>(s) / 32768.0;
        sum += v * v;
    }
    return std::sqrt(sum / static_cast<double>(pcm.size()));
}

void test_wire_roundtrip_and_rejections()
{
    xrr::VoicePacket pkt;
    pkt.speaker_id = 0x0102030405060708ull;
    pkt.seq = 65535u;
    pkt.flags = xrr::voice_flag_end;
    pkt.loudness = 123u;
    pkt.interference = 77u;
    pkt.frames.push_back(std::vector<std::uint8_t>(20, 0xAB));
    pkt.frames.push_back(std::vector<std::uint8_t>(32, 0xCD));

    const auto enc = xrr::encode_voice_packet(pkt);
    check(enc.has_value(), "encode valid PLAYER_VOICE");
    if (!enc)
        return;

    const auto dec = xrr::decode_voice_packet(*enc);
    check(dec.has_value(), "decode valid PLAYER_VOICE");
    check(dec && *dec == pkt, "PLAYER_VOICE round-trip equality");

    // Wrong message type
    auto bad_type = *enc;
    bad_type[0] = static_cast<std::uint8_t>(xrr::MessageType::PLAYER_CHAT);
    check(!xrr::decode_voice_packet(bad_type).has_value(), "reject wrong message type");

    // Reserved flag bit
    xrr::VoicePacket bad_flags = pkt;
    bad_flags.flags = 0x02u;
    check(!xrr::encode_voice_packet(bad_flags).has_value(), "encode rejects reserved flag");
    auto bad_flags_wire = *enc;
    bad_flags_wire[11] = 0x02u;
    check(!xrr::decode_voice_packet(bad_flags_wire).has_value(), "decode rejects reserved flag");

    // Frame count 0 and 7
    xrr::VoicePacket count0 = pkt;
    count0.frames.clear();
    check(!xrr::encode_voice_packet(count0).has_value(), "encode rejects 0 frames");
    auto wire_count0 = *enc;
    wire_count0[14] = 0u;
    check(!xrr::decode_voice_packet(wire_count0).has_value(), "decode rejects 0 frames");

    xrr::VoicePacket count7 = pkt;
    count7.frames.assign(7, std::vector<std::uint8_t>(4, 0x11));
    check(!xrr::encode_voice_packet(count7).has_value(), "encode rejects 7 frames");

    // Frame length 0 and 97
    xrr::VoicePacket len0 = pkt;
    len0.frames = {{}};
    check(!xrr::encode_voice_packet(len0).has_value(), "encode rejects empty frame");
    xrr::VoicePacket len97 = pkt;
    len97.frames = {std::vector<std::uint8_t>(xrr::voice_max_frame_bytes + 1u, 0x11)};
    check(!xrr::encode_voice_packet(len97).has_value(), "encode rejects frame > 96 B");

    // Trailing byte
    auto trailing = *enc;
    trailing.push_back(0x00);
    check(!xrr::decode_voice_packet(trailing).has_value(), "decode rejects trailing bytes");

    // Payload > 600 bytes (6 frames of 96 B = 14 + 6*97 = 596 ok; oversize raw rejected)
    xrr::VoicePacket max_ok = pkt;
    max_ok.frames.assign(6, std::vector<std::uint8_t>(xrr::voice_max_frame_bytes, 0x5A));
    const auto max_enc = xrr::encode_voice_packet(max_ok);
    check(max_enc.has_value() && max_enc->size() - 1u <= xrr::voice_max_payload_bytes,
          "encode accepts max 6x96B packet within 600B payload");
    std::vector<std::uint8_t> oversize(xrr::voice_max_payload_bytes + 2u, 0);
    oversize[0] = static_cast<std::uint8_t>(xrr::MessageType::PLAYER_VOICE);
    check(!xrr::decode_voice_packet(oversize).has_value(), "decode rejects payload > 600B");

    // Truncated packet
    auto truncated = *enc;
    truncated.pop_back();
    check(!xrr::decode_voice_packet(truncated).has_value(), "decode rejects truncated frame");
}

void test_loudness()
{
    std::array<std::int16_t, xrr::voice_frame_samples> silence{};
    check(xrr::compute_voice_loudness(silence) == 0, "silence loudness is 0");

    // Full-scale sine RMS is 0.7071 (-3.01 dBFS), should be near 255
    std::array<std::int16_t, xrr::voice_frame_samples> loud{};
    fill_sine(loud, 1000.0f, 32767.0f);
    const std::uint8_t loud_val = xrr::compute_voice_loudness(loud);
    check(loud_val >= 240u && loud_val <= 255u, "full-scale sine loudness near 255");

    // -45 dBFS sine: amplitude = sqrt(2) * 10^(-45/20) * 32768 ~= 260.7
    std::array<std::int16_t, xrr::voice_frame_samples> quiet{};
    const float amp_m45 = static_cast<float>(std::sqrt(2.0) * std::pow(10.0, -45.0 / 20.0) * 32768.0);
    fill_sine(quiet, 440.0f, amp_m45);
    const std::uint8_t q_val = xrr::compute_voice_loudness(quiet);
    check(q_val >= 60u && q_val <= 70u, "-45 dBFS loudness ~ 65");

    // Below -60 dBFS floor -> 0
    std::array<std::int16_t, xrr::voice_frame_samples> floor_pcm{};
    fill_sine(floor_pcm, 440.0f, 20.0f);
    check(xrr::compute_voice_loudness(floor_pcm) == 0, "sub-floor loudness is 0");
}

void test_opus_roundtrip_and_plc()
{
    xrr::VoiceEncoder enc;
    xrr::VoiceDecoder dec;
    check(enc.init() && enc.ok(), "Opus encoder init");
    check(dec.init() && dec.ok(), "Opus decoder init");
    if (!enc.ok() || !dec.ok())
        return;

    std::array<std::int16_t, xrr::voice_frame_samples> src{};
    std::uint8_t wire[xrr::voice_max_frame_bytes]{};
    std::size_t wire_len = 0;
    std::array<std::int16_t, xrr::voice_frame_samples> dst{};

    double last_rms = 0.0;
    for (std::size_t f = 0; f < 6; ++f)
    {
        fill_sine(src, 440.0f, 12000.0f, f * xrr::voice_frame_samples);
        check(enc.encode(src, wire, wire_len), "Opus encode frame");
        check(wire_len > 0 && wire_len <= xrr::voice_max_frame_bytes, "Opus frame byte cap");
        check(dec.decode(std::span<const std::uint8_t>(wire, wire_len), dst), "Opus decode frame");
        last_rms = compute_rms(dst);
    }
    check(last_rms > 0.05, "Opus decoded sine preserves energy");

    std::array<std::int16_t, xrr::voice_frame_samples> plc{};
    check(dec.decode_plc(plc), "Opus decode_plc succeeds");
    check(compute_rms(plc) > 0.005, "Opus PLC produces non-silent concealment");

    enc.reset();
    dec.reset();
    check(enc.ok() && dec.ok(), "Opus reset keeps codec valid");
}

void test_rnnoise_and_open_mic_gate()
{
    xrr::VoiceDenoiser den;
    check(xrr::VoiceDenoiser::has_rnnoise(), "RNNoise linked in build");
    check(den.init() && den.ok(), "RNNoise denoiser init");

    std::array<std::int16_t, xrr::voice_frame_samples> raw{};
    fill_sine(raw, 440.0f, 10000.0f);
    const auto processed = xrr::voice_process_capture_frame(den, raw, true, true, 200);
    check(processed.vad_prob_0 >= 0.0f && processed.vad_prob_0 <= 1.0f, "RNNoise VAD half 0 in [0,1]");
    check(processed.vad_prob_1 >= 0.0f && processed.vad_prob_1 <= 1.0f, "RNNoise VAD half 1 in [0,1]");

    // Gain saturation check at 300%
    std::array<std::int16_t, xrr::voice_frame_samples> loud{};
    fill_sine(loud, 1000.0f, 30000.0f);
    const auto saturated = xrr::voice_process_capture_frame(den, loud, false, false, 300);
    std::int16_t max_abs = 0;
    for (const std::int16_t s : saturated.pcm)
        max_abs = std::max<std::int16_t>(max_abs, static_cast<std::int16_t>(s == -32768 ? 32767 : std::abs(s)));
    check(max_abs == 32767, "300% mic volume saturates cleanly to 16-bit max");

    den.reset();

    // Open-mic gate thresholds
    check(std::fabs(xrr::VoiceOpenMicGate::open_threshold(0) - 0.9f) < 1e-4f, "sensitivity 0 -> open 0.9");
    check(std::fabs(xrr::VoiceOpenMicGate::open_threshold(50) - 0.6f) < 1e-4f, "sensitivity 50 -> open 0.6");
    check(std::fabs(xrr::VoiceOpenMicGate::open_threshold(100) - 0.3f) < 1e-4f, "sensitivity 100 -> open 0.3");
    check(std::fabs(xrr::VoiceOpenMicGate::close_threshold(50) - 0.3f) < 1e-4f, "sensitivity 50 -> close 0.3");

    xrr::VoiceOpenMicGate gate;
    std::array<std::int16_t, xrr::voice_frame_samples> f0{}, f1{}, f2{}, f_quiet{};
    f0.fill(10);
    f1.fill(20);
    f2.fill(30);
    f_quiet.fill(1);

    // Feed 2 quiet frames for pre-roll
    auto r = gate.process(0.0f, 0.0f, 50, f0);
    check(!r.gate_open && r.emit_count == 0, "gate stays closed on quiet frame 0");
    r = gate.process(0.0f, 0.0f, 50, f1);
    check(!r.gate_open && r.emit_count == 0, "gate stays closed on quiet frame 1");

    // 1 loud half must NOT open (requires 2 consecutive halves)
    r = gate.process(0.8f, 0.0f, 50, f_quiet);
    check(!r.gate_open && r.emit_count == 0, "gate ignores single above-threshold half");

    // 2 consecutive loud halves open gate and flush 2 pre-roll frames + current = 3 frames
    r = gate.process(0.8f, 0.8f, 50, f2);
    check(r.emit_open && r.gate_open && r.emit_count == 3u, "gate opens with 2 pre-roll + trigger frame");
    check(r.frames[0][0] == 20 && r.frames[1][0] == 1 && r.frames[2][0] == 30, "pre-roll emitted oldest-first");

    // Hangover: 19 frames of 2 quiet halves = 38 halves -> still open
    bool closed_early = false;
    for (int i = 0; i < 19; ++i)
    {
        r = gate.process(0.0f, 0.0f, 50, f_quiet);
        if (!r.gate_open)
            closed_early = true;
    }
    check(!closed_early && gate.is_open(), "gate stays open for 38 quiet halves");

    // 20th frame (40th quiet half) closes gate and emits END frame
    r = gate.process(0.0f, 0.0f, 50, f_quiet);
    check(r.emit_close && !r.gate_open && r.emit_count == 1u, "gate closes on 40th quiet half");
}

void test_radio_dsp_and_interference()
{
    // Peak cap <= makeup_gain (with slight headroom for integer rounding)
    xrr::VoiceRadioState st;
    xrr::voice_radio_begin(st, 0x12345678u);
    std::array<std::int16_t, xrr::voice_frame_samples> pcm{};
    fill_sine(pcm, 1000.0f, 32767.0f);
    xrr::voice_radio_process(st, pcm, 0.0f, 0.0f);
    float peak_norm = 0.0f;
    for (const std::int16_t s : pcm)
        peak_norm = std::max(peak_norm, std::fabs(static_cast<float>(s) / 32768.0f));
    check(peak_norm <= xrr::voice_radio_makeup_gain + 0.02f, "radio peak capped by makeup gain");

    // noise_scale = 0 vs 1 with silence and 0 interference (skip open squelch)
    xrr::VoiceRadioState s0, s1;
    xrr::voice_radio_begin(s0, 0x11111111u);
    xrr::voice_radio_begin(s1, 0x11111111u);
    std::array<std::int16_t, xrr::voice_frame_samples> z0{}, z1{};
    for (int i = 0; i < 4; ++i)
    {
        z0.fill(0);
        z1.fill(0);
        xrr::voice_radio_process(s0, z0, 0.0f, 0.0f);
        xrr::voice_radio_process(s1, z1, 0.0f, 1.0f);
    }
    const double rms_n0 = compute_rms(z0);
    const double rms_n1 = compute_rms(z1);
    check(rms_n0 < 0.001, "noise_scale=0 yields near-silent baseline hiss");
    check(rms_n1 > rms_n0 * 5.0 && rms_n1 > 0.005, "noise_scale=1 adds baseline hiss");

    // Interference hiss must remain present even when noise_scale = 0
    xrr::VoiceRadioState si;
    xrr::voice_radio_begin(si, 0x22222222u);
    std::array<std::int16_t, xrr::voice_frame_samples> zi{};
    for (int i = 0; i < 4; ++i)
    {
        zi.fill(0);
        xrr::voice_radio_process(si, zi, 1.0f, 0.0f);
    }
    check(compute_rms(zi) > 0.02, "interference hiss unaffected by noise_scale=0");

    // Closing squelch bursts when noise_scale=1 and is silent when noise_scale=0
    xrr::VoiceRadioState sq0, sq1;
    xrr::voice_radio_begin(sq0, 0x33333333u);
    xrr::voice_radio_begin(sq1, 0x33333333u);
    for (int i = 0; i < 3; ++i)
    {
        zi.fill(0);
        xrr::voice_radio_process(sq0, zi, 0.0f, 0.0f);
        zi.fill(0);
        xrr::voice_radio_process(sq1, zi, 0.0f, 1.0f);
    }
    xrr::voice_radio_arm_close(sq0);
    xrr::voice_radio_arm_close(sq1);
    z0.fill(0);
    z1.fill(0);
    xrr::voice_radio_process(sq0, z0, 0.0f, 0.0f);
    xrr::voice_radio_process(sq1, z1, 0.0f, 1.0f);
    check(compute_rms(z0) < 0.001, "closing squelch silent at noise_scale=0");
    check(compute_rms(z1) > 0.02, "closing squelch audible at noise_scale=1");

    // High interference (1.0) triggers dropouts over 60 frames
    xrr::VoiceRadioState sd;
    xrr::voice_radio_begin(sd, 0x44444444u);
    bool saw_dropout = false;
    for (int i = 0; i < 60; ++i)
    {
        std::array<std::int16_t, xrr::voice_frame_samples> f{};
        fill_sine(f, 1000.0f, 20000.0f, static_cast<std::size_t>(i) * xrr::voice_frame_samples);
        xrr::voice_radio_process(sd, f, 1.0f, 0.0f);
        if (sd.dropout_gain < 0.5f)
            saw_dropout = true;
    }
    check(saw_dropout, "high interference causes speech dropouts");

    // Denormal safety: repeated zero processing stays finite
    xrr::VoiceRadioState sn;
    xrr::voice_radio_begin(sn, 0x55555555u);
    for (int i = 0; i < 10; ++i)
    {
        z0.fill(0);
        xrr::voice_radio_process(sn, z0, 0.0f, 0.0f);
    }
    check(std::isfinite(sn.hp.z1) && std::isfinite(sn.lp.z1), "radio filter state finite on silence");
}

void test_reorder_buffer()
{
    xrr::VoiceReorderBuffer buf;
    buf.observe_tick_dt(16.67f);

    auto make_pkt = [](std::uint16_t seq, std::uint8_t tag, std::uint8_t flags = 0) {
        xrr::VoicePacket p;
        p.speaker_id = 2u;
        p.seq = seq;
        p.flags = flags;
        p.loudness = 100u;
        p.frames.push_back({tag, 1});
        p.frames.push_back({tag, 2});
        return p;
    };

    // Start utterance with seq 10
    check(buf.push(make_pkt(10, 10), 1000), "push seq 10");
    check(buf.target_depth_frames() >= 4u && buf.target_depth_frames() <= 12u, "target depth within 80..240ms");

    // Out-of-order: seq 12 arrives before 11
    check(buf.push(make_pkt(12, 12), 1040), "push out-of-order seq 12");
    check(!buf.push(make_pkt(12, 12), 1041), "reject duplicate seq 12");
    check(buf.push(make_pkt(11, 11), 1060), "push late seq 11");

    // Drain 10, 11, 12 in order
    for (std::uint8_t expected_tag : {std::uint8_t{10}, std::uint8_t{11}, std::uint8_t{12}})
    {
        for (int j = 0; j < 2; ++j)
        {
            const auto sf = buf.next_frame();
            check(sf.kind == xrr::VoiceReorderBuffer::StepFrame::Kind::encoded && sf.encoded &&
                  (*sf.encoded)[0] == expected_tag,
                  "reorder drains in sequence order");
        }
    }

    // Single loss (seq 13 missing, 14 arrives): 1 wait tick, then 2 PLC frames, then 14
    check(buf.push(make_pkt(14, 14), 1120), "push seq 14 with 13 missing");
    const auto wait_sf = buf.next_frame();
    check(wait_sf.kind == xrr::VoiceReorderBuffer::StepFrame::Kind::none, "1st loss waits one tick");
    const auto plc1 = buf.next_frame();
    const auto plc2 = buf.next_frame();
    check(plc1.kind == xrr::VoiceReorderBuffer::StepFrame::Kind::plc &&
          plc2.kind == xrr::VoiceReorderBuffer::StepFrame::Kind::plc,
          "1st loss emits 2 PLC frames");
    const auto f14a = buf.next_frame();
    check(f14a.kind == xrr::VoiceReorderBuffer::StepFrame::Kind::encoded && f14a.encoded &&
          (*f14a.encoded)[0] == 14,
          "resumes cleanly at seq 14 frame 0 after PLC");
    const auto f14b = buf.next_frame();
    check(f14b.kind == xrr::VoiceReorderBuffer::StepFrame::Kind::encoded && f14b.encoded &&
          (*f14b.encoded)[0] == 14,
          "resumes cleanly at seq 14 frame 1 after PLC");

    // Two consecutive losses (missing 11 and 12 without any decoded frame in between):
    // 1st missing packet (11) waits one tick then emits 2 PLC frames;
    // 2nd consecutive missing packet (12) waits one tick then jumps to seq 13 & resets decoder.
    buf.reset();
    check(buf.push(make_pkt(10, 10), 2000), "push seq 10 for consecutive loss test");
    check(buf.next_frame().kind == xrr::VoiceReorderBuffer::StepFrame::Kind::encoded, "drain 10a");
    check(buf.next_frame().kind == xrr::VoiceReorderBuffer::StepFrame::Kind::encoded, "drain 10b");
    check(buf.push(make_pkt(13, 13, xrr::voice_flag_end), 2060), "push seq 13 (missing 11 and 12)");
    check(buf.next_frame().kind == xrr::VoiceReorderBuffer::StepFrame::Kind::none, "wait tick before 1st loss PLC");
    check(buf.next_frame().kind == xrr::VoiceReorderBuffer::StepFrame::Kind::plc, "1st loss PLC 1");
    check(buf.next_frame().kind == xrr::VoiceReorderBuffer::StepFrame::Kind::plc, "1st loss PLC 2");
    check(buf.next_frame().kind == xrr::VoiceReorderBuffer::StepFrame::Kind::none, "wait tick before 2nd consecutive loss jump");
    const auto jump_f = buf.next_frame();
    check(jump_f.kind == xrr::VoiceReorderBuffer::StepFrame::Kind::encoded &&
          jump_f.reset_decoder_before && jump_f.encoded && (*jump_f.encoded)[0] == 13,
          "2nd consecutive loss jumps & resets decoder");
    const auto end_f = buf.next_frame();
    check(end_f.utterance_end && end_f.reset_decoder_after, "END flag signals utterance end and decoder reset");

    // 1000 ms restart resets stream cleanly
    check(buf.push(make_pkt(300, 99), 3300), "1000 ms gap restarts stream");
    const auto restart_f = buf.next_frame();
    check(restart_f.reset_decoder_before && restart_f.encoded && (*restart_f.encoded)[0] == 99,
          "restart resets decoder before first frame");
}

void test_path_selector()
{
    xrr::VoicePathSelector sel;
    check(!sel.on_radio(), "selector starts direct");

    // Playing + located + below enter threshold (0.12): holds for 300 ms dwell
    check(!sel.update(true, true, 0.05f, true, false, true, 100), "dwell 100ms no switch");
    check(!sel.update(true, true, 0.05f, true, false, true, 100), "dwell 200ms no switch");
    check(sel.update(true, true, 0.05f, true, false, true, 100), "dwell 300ms switches to radio");
    check(sel.on_radio() && sel.is_fading(), "crossfade active after switch");

    // Linear crossfade over 200 ms
    auto w = sel.weights();
    check(std::fabs(w.direct - 1.0f) < 1e-4f && std::fabs(w.radio - 0.0f) < 1e-4f, "crossfade starts at direct=1");
    sel.update(true, true, 0.05f, true, false, true, 100);
    w = sel.weights();
    check(std::fabs(w.direct - 0.5f) < 1e-4f && std::fabs(w.radio - 0.5f) < 1e-4f, "crossfade midpoint 0.5/0.5");
    sel.update(true, true, 0.05f, true, false, true, 100);
    check(!sel.is_fading(), "crossfade completes at 200ms");
    w = sel.weights();
    check(std::fabs(w.direct - 0.0f) < 1e-4f && std::fabs(w.radio - 1.0f) < 1e-4f, "crossfade ends at radio=1");

    // Hysteresis deadband (0.15 between 0.12 and 0.20) must NOT switch back
    check(!sel.update(true, true, 0.15f, true, false, true, 500), "deadband keeps radio active");
    check(sel.on_radio(), "still on radio inside deadband");

    // Above leave threshold (0.20) switches back after 300ms dwell
    check(!sel.update(true, true, 0.30f, true, false, true, 200), "leave dwell 200ms");
    check(sel.update(true, true, 0.30f, true, false, true, 100), "leave dwell 300ms switches direct");
    check(!sel.on_radio(), "switched back to direct");

    // Finish fade, then verify unlocated waiver switches immediately
    sel.update(true, true, 0.30f, true, false, true, 200);
    check(sel.update(true, false, 0.0f, true, false, true, 16), "unlocated waives dwell");
    check(sel.on_radio(), "on radio immediately when unlocated");

    // Rule off waiver switches immediately
    sel.update(true, false, 0.0f, true, false, true, 200);
    check(sel.update(false, false, 0.0f, true, false, true, 16), "radio_rule=false waives dwell");
    check(!sel.on_radio(), "on direct immediately when radio rule disabled");

    // Closing squelch freezes switching
    sel.reset();
    check(!sel.update(true, true, 0.0f, true, true, true, 500), "closing squelch blocks switching");
    check(!sel.on_radio(), "still direct during closing squelch");
}

void test_rate_limiter_and_mutes()
{
    xrr::VoiceRateLimiter rl;
    for (std::uint32_t i = 0; i < xrr::voice_host_max_packets_per_s; ++i)
        check(rl.allow(2u, 1000u + i * 5u), "rate limiter allows up to 60 pkt/s");
    check(!rl.allow(2u, 1400u), "rate limiter caps 61st packet in same second");
    check(rl.capped() == 1u, "rate limiter increments capped count");
    check(rl.allow(3u, 1400u), "rate limiter is per-peer");
    check(rl.allow(2u, 2000u), "rate limiter resets after 1000 ms");

    xrr::VoiceMuteTable mutes;
    for (std::uint64_t id = 1; id <= xrr::voice_max_mutes; ++id)
        check(mutes.mute(id), "mute fills table");
    check(mutes.count() == xrr::voice_max_mutes, "mute table at max 16");
    check(!mutes.mute(1u), "duplicate mute ignored");
    check(mutes.mute(99u), "17th mute evicts oldest");
    check(!mutes.is_muted(1u) && mutes.is_muted(2u) && mutes.is_muted(99u), "FIFO eviction drops id 1");
    check(mutes.unmute(99u) && !mutes.is_muted(99u), "unmute removes id");
    check(!mutes.unmute(99u), "double unmute returns false");
}
} // namespace

int main()
{
    test_wire_roundtrip_and_rejections();
    test_loudness();
    test_opus_roundtrip_and_plc();
    test_rnnoise_and_open_mic_gate();
    test_radio_dsp_and_interference();
    test_reorder_buffer();
    test_path_selector();
    test_rate_limiter_and_mutes();

    if (failures != 0)
    {
        std::cerr << "xrr_voice_contract: " << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "xrr_voice_contract: ALL PASS\n";
    return 0;
}
