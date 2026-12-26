#pragma once

#include "../bridge/xrr_bridge_voice.h"
#include "../sync/xrr_stage10_voice_wire.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

class CObject;

namespace xrr
{
struct VoiceTickContext
{
    bool session_active = false;
    bool is_host = false;
    bool world_live = false;
    bool has_live_peer = false;
    bool radio_rule = true;
    bool interference_rule = true;
    float voice_range = 30.0f;
    std::uint64_t host_wire_id = 0;
    std::uint32_t now_ms = 0;
    float dt_ms = 16.67f;

    std::function<CObject*(std::uint64_t player_id)> resolve_avatar;
    std::function<void(const VoicePacket& pkt)> on_host_local_packet;
    std::function<bool(const VoicePacket& pkt)> send_to_host;
};

struct VoiceStatusSnapshot
{
    bool enabled = false;
    bool encoder_ok = false;
    bool denoiser_rnnoise = false;
    bool capture_open = false;
    bool selftest_active = false;
    bool mic_muted = false;
    std::uint32_t device_gen = 0;
    std::uint8_t mic_state = 0;
    float interference = 0.0f;
    std::size_t mute_count = 0;
};

void voice_tick(const VoiceTickContext& ctx,
                const std::vector<TimedVoicePacket>& inbound_packets);
void voice_selftest_tick(std::uint32_t now_ms, float dt_ms, bool session_active);
void voice_play_host_packet(const VoicePacket& pkt, std::uint32_t now_ms);

void voice_set_emission(bool is_psi, bool active);
void voice_interference_tick(bool rule_enabled, std::uint32_t now_ms);
float voice_own_interference();
void voice_interference_reset();

void voice_on_peer_left(std::uint64_t player_id);
void voice_end_session();

bool voice_is_muted(std::uint64_t player_id);
bool voice_set_muted(std::uint64_t player_id, bool muted);
std::uint8_t voice_mic_state();

std::vector<std::string> voice_list_capture_devices();
std::string voice_selftest_set(bool on, bool session_active);
std::string_view voice_selftest_status();
bool voice_selftest_active();

VoiceStatusSnapshot voice_status_snapshot();
} // namespace xrr
