#pragma once

#include "../core/xrr_wire.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <span>
#include <string>
#include <unordered_set>
#include <variant>
#include <vector>

namespace xrr
{
inline constexpr std::size_t max_interactables_per_packet = 512;
inline constexpr std::size_t max_logic_section_len = 128;
inline constexpr std::size_t max_task_id_len = 128;
inline constexpr std::size_t max_task_text_len = 1024;
inline constexpr std::size_t max_task_icon_len = 128;
inline constexpr std::size_t max_task_spot_len = 64;
inline constexpr std::size_t max_tasks_per_bulk = 128;
inline constexpr std::size_t max_quest_list_ids = 64;
inline constexpr std::size_t max_quest_reward_items = 32;
inline constexpr std::size_t max_quest_item_len = 64;
inline constexpr std::int32_t max_quest_reward_money = 100'000'000;

enum class InteractKind : std::uint8_t { campfire = 1 };

struct InteractEvent
{
    std::uint16_t entity_id = 0xffff;
    InteractKind kind = InteractKind::campfire;
    std::uint8_t state = 0;

    bool operator==(const InteractEvent&) const = default;
};

struct JoinInteractables
{
    std::vector<InteractEvent> entries;

    bool operator==(const JoinInteractables&) const = default;
};

struct LogicSectionEvent
{
    std::uint16_t entity_id = 0xffff;
    std::string section;

    bool operator==(const LogicSectionEvent&) const = default;
};

struct TaskSnapshotEntry
{
    std::string task_id;
    std::uint16_t stage = 0;
    std::uint16_t target_id = 0xffff;
    std::uint16_t giver_id = 0xffff;
    std::string title;
    std::string descr;
    std::string icon;
    std::string spot;
    std::uint16_t target_gvid = 0xffff;
    float target_x = 0.0f;
    float target_y = 0.0f;
    float target_z = 0.0f;

    bool operator==(const TaskSnapshotEntry&) const = default;
};

struct JoinTaskBulk
{
    std::vector<TaskSnapshotEntry> tasks;

    bool operator==(const JoinTaskBulk&) const = default;
};

struct TaskUpdate
{
    TaskSnapshotEntry task;

    bool operator==(const TaskUpdate&) const = default;
};

enum class ForcedTaskStatus : std::uint8_t { completed = 1, failed = 2, cancelled = 3 };

struct ForcedTaskEvent
{
    std::string task_id;
    ForcedTaskStatus status = ForcedTaskStatus::completed;

    bool operator==(const ForcedTaskEvent&) const = default;
};

using TaskSyncEvent = std::variant<JoinTaskBulk, TaskUpdate, ForcedTaskEvent>;

struct QuestListRequest
{
    std::uint16_t npc_id = 0xffff;

    bool operator==(const QuestListRequest&) const = default;
};

struct QuestListResponse
{
    std::uint16_t npc_id = 0xffff;
    std::vector<std::string> available_task_ids;
    std::vector<std::string> ongoing_task_ids;

    bool operator==(const QuestListResponse&) const = default;
};

struct QuestAccept
{
    std::uint16_t npc_id = 0xffff;
    std::string task_id;
    std::uint32_t request_id = 0;

    bool operator==(const QuestAccept&) const = default;
};

struct QuestSkip
{
    std::uint16_t npc_id = 0xffff;
    std::string task_id;
    std::uint32_t request_id = 0;

    bool operator==(const QuestSkip&) const = default;
};

struct QuestReward
{
    std::uint32_t run_id = 0;
    std::uint16_t part_index = 0;
    std::string task_id;
    std::int32_t money = 0;
    std::vector<std::string> items;

    bool operator==(const QuestReward&) const = default;
};

// Bounded idempotency ledger for QUEST_REWARD keyed by (task_id, run_id, part_index).
class QuestRewardLedger
{
public:
    static constexpr std::size_t max_entries = 512;

    static std::string make_key(std::string_view task_id, std::uint32_t run_id, std::uint16_t part_index)
    {
        return std::string(task_id) + '#' + std::to_string(run_id) + '#' + std::to_string(part_index);
    }

    bool claim(std::string_view task_id, std::uint32_t run_id, std::uint16_t part_index)
    {
        if (task_id.empty() || run_id == 0)
            return false;
        std::string key = make_key(task_id, run_id, part_index);
        if (seen_.contains(key))
            return false;
        while (order_.size() >= max_entries)
        {
            seen_.erase(order_.front());
            order_.pop_front();
        }
        seen_.insert(key);
        order_.push_back(std::move(key));
        return true;
    }

    bool has(std::string_view task_id, std::uint32_t run_id, std::uint16_t part_index) const
    {
        return seen_.contains(make_key(task_id, run_id, part_index));
    }

    std::vector<std::string> export_keys() const
    {
        return {order_.begin(), order_.end()};
    }

    void seed(const std::vector<std::string>& keys)
    {
        for (const auto& key : keys)
        {
            if (key.empty() || key.size() > max_task_id_len + 32 || key.find('\0') != std::string::npos)
                continue;
            if (seen_.contains(key))
                continue;
            while (order_.size() >= max_entries)
            {
                seen_.erase(order_.front());
                order_.pop_front();
            }
            seen_.insert(key);
            order_.push_back(key);
        }
    }

    static bool parse_key_run(std::string_view key, std::string& out_task_id, std::uint32_t& out_run_id)
    {
        const auto last_hash = key.rfind('#');
        if (last_hash == std::string_view::npos || last_hash == 0)
            return false;
        const auto prev_hash = key.rfind('#', last_hash - 1);
        if (prev_hash == std::string_view::npos || prev_hash == 0)
            return false;
        const auto run_sv = key.substr(prev_hash + 1, last_hash - prev_hash - 1);
        if (run_sv.empty())
            return false;
        std::uint32_t run_id = 0;
        for (const char ch : run_sv)
        {
            if (ch < '0' || ch > '9')
                return false;
            const std::uint32_t digit = static_cast<std::uint32_t>(ch - '0');
            if (run_id > (0xffffffffu - digit) / 10u)
                return false;
            run_id = run_id * 10u + digit;
        }
        if (run_id == 0)
            return false;
        out_task_id.assign(key.substr(0, prev_hash));
        out_run_id = run_id;
        return !out_task_id.empty();
    }

    void clear()
    {
        seen_.clear();
        order_.clear();
    }

    std::size_t size() const { return seen_.size(); }

private:
    std::unordered_set<std::string> seen_;
    std::deque<std::string> order_;
};

std::expected<WireBytes, const char*> encode_join_interactables(const JoinInteractables& bulk);
std::expected<JoinInteractables, const char*> decode_join_interactables(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_interact(const InteractEvent& event);
std::expected<InteractEvent, const char*> decode_interact(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_logic_section(const LogicSectionEvent& event);
std::expected<LogicSectionEvent, const char*> decode_logic_section(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_join_task_bulk(const JoinTaskBulk& bulk);
std::expected<JoinTaskBulk, const char*> decode_join_task_bulk(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_task_update(const TaskUpdate& update);
std::expected<TaskUpdate, const char*> decode_task_update(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_forced_task(const ForcedTaskEvent& event);
std::expected<ForcedTaskEvent, const char*> decode_forced_task(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_quest_list_request(const QuestListRequest& req);
std::expected<QuestListRequest, const char*> decode_quest_list_request(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_quest_list_response(const QuestListResponse& rsp);
std::expected<QuestListResponse, const char*> decode_quest_list_response(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_quest_accept(const QuestAccept& req);
std::expected<QuestAccept, const char*> decode_quest_accept(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_quest_skip(const QuestSkip& req);
std::expected<QuestSkip, const char*> decode_quest_skip(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_quest_reward(const QuestReward& reward);
std::expected<QuestReward, const char*> decode_quest_reward(std::span<const std::uint8_t> packet);
}
