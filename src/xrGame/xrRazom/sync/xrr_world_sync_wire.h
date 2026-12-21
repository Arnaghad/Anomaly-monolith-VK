#pragma once

#include "../core/xrr_wire.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace xrr
{
inline constexpr std::size_t max_interactables_per_packet = 512;
inline constexpr std::size_t max_logic_section_len = 128;
inline constexpr std::size_t max_task_id_len = 128;
inline constexpr std::size_t max_task_text_len = 256;
inline constexpr std::size_t max_tasks_per_bulk = 128;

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
}
