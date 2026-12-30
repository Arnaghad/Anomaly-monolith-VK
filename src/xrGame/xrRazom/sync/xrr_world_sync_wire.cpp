#include "xrr_world_sync_wire.h"
#include "../core/xrr_id_space.h"
#include "../net/xrr_messages.h"

#include <cmath>
#include <string_view>

namespace xrr
{
namespace
{
bool valid_nonempty_text(std::string_view text, std::size_t max_len)
{
    return !text.empty() && text.size() <= max_len && text.find('\0') == std::string_view::npos;
}

bool valid_optional_text(std::string_view text, std::size_t max_len)
{
    return text.size() <= max_len && text.find('\0') == std::string_view::npos;
}

bool valid_task_entity_id(std::uint16_t id)
{
    return id == no_entity_id || id == 0 || is_leasable_id(id);
}

bool valid_interact_event(const InteractEvent& ev)
{
    return is_leasable_id(ev.entity_id) && ev.kind == InteractKind::campfire && ev.state <= 1;
}

bool valid_logic_section(const LogicSectionEvent& ev)
{
    return is_leasable_id(ev.entity_id) && valid_nonempty_text(ev.section, max_logic_section_len);
}

bool valid_task_entry(const TaskSnapshotEntry& task)
{
    return valid_nonempty_text(task.task_id, max_task_id_len) &&
        valid_task_entity_id(task.target_id) &&
        valid_task_entity_id(task.giver_id) &&
        valid_optional_text(task.title, max_task_text_len) &&
        valid_optional_text(task.descr, max_task_text_len) &&
        valid_optional_text(task.icon, max_task_icon_len) &&
        valid_optional_text(task.spot, max_task_spot_len) &&
        std::isfinite(task.target_x) &&
        std::isfinite(task.target_y) &&
        std::isfinite(task.target_z);
}

bool valid_string_list(const std::vector<std::string>& list, std::size_t max_count, std::size_t max_len)
{
    if (list.size() > max_count)
        return false;
    for (const auto& entry : list)
        if (!valid_nonempty_text(entry, max_len))
            return false;
    return true;
}

bool valid_quest_list_response(const QuestListResponse& rsp)
{
    return is_leasable_id(rsp.npc_id) &&
        valid_string_list(rsp.available_task_ids, max_quest_list_ids, max_task_id_len) &&
        valid_string_list(rsp.ongoing_task_ids, max_quest_list_ids, max_task_id_len);
}

bool valid_quest_reward(const QuestReward& reward)
{
    return reward.run_id != 0 &&
        valid_nonempty_text(reward.task_id, max_task_id_len) &&
        reward.money >= -max_quest_reward_money && reward.money <= max_quest_reward_money &&
        valid_string_list(reward.items, max_quest_reward_items, max_quest_item_len);
}

bool valid_forced_task(const ForcedTaskEvent& ev)
{
    return valid_nonempty_text(ev.task_id, max_task_id_len) &&
        (ev.status == ForcedTaskStatus::completed ||
         ev.status == ForcedTaskStatus::failed ||
         ev.status == ForcedTaskStatus::cancelled);
}

void write_task_entry(WireWriter& writer, const TaskSnapshotEntry& task)
{
    writer.string(task.task_id);
    writer.u16(task.stage);
    writer.u16(task.target_id);
    writer.u16(task.giver_id);
    writer.string(task.title);
    writer.string(task.descr);
    writer.string(task.icon);
    writer.string(task.spot);
    writer.u16(task.target_gvid);
    writer.f32(task.target_x);
    writer.f32(task.target_y);
    writer.f32(task.target_z);
}

std::expected<TaskSnapshotEntry, const char*> read_task_entry(WireReader& reader)
{
    TaskSnapshotEntry task;
    const auto task_id = reader.string();
    task.stage = reader.u16();
    task.target_id = reader.u16();
    task.giver_id = reader.u16();
    const auto title = reader.string();
    const auto descr = reader.string();
    const auto icon = reader.string();
    const auto spot = reader.string();
    task.target_gvid = reader.u16();
    task.target_x = reader.f32();
    task.target_y = reader.f32();
    task.target_z = reader.f32();
    if (!reader.good())
        return std::unexpected("Truncated xrRazom task entry");
    task.task_id.assign(task_id);
    task.title.assign(title);
    task.descr.assign(descr);
    task.icon.assign(icon);
    task.spot.assign(spot);
    if (!valid_task_entry(task))
        return std::unexpected("Invalid xrRazom task entry fields");
    return task;
}
}

std::expected<WireBytes, const char*> encode_join_interactables(const JoinInteractables& bulk)
{
    if (bulk.entries.empty() || bulk.entries.size() > max_interactables_per_packet)
        return std::unexpected("Invalid xrRazom JOIN_INTERACTABLES count");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::JOIN_INTERACTABLES));
    writer.u16(static_cast<std::uint16_t>(bulk.entries.size()));
    for (const auto& ev : bulk.entries)
    {
        if (!valid_interact_event(ev))
            return std::unexpected("Invalid xrRazom JOIN_INTERACTABLES entry");
        writer.u16(ev.entity_id);
        writer.u8(static_cast<std::uint8_t>(ev.kind));
        writer.u8(ev.state);
    }
    if (!writer.good())
        return std::unexpected("xrRazom JOIN_INTERACTABLES exceeds wire limit");
    return std::move(writer).take();
}

std::expected<JoinInteractables, const char*> decode_join_interactables(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::JOIN_INTERACTABLES))
        return std::unexpected("Expected an xrRazom JOIN_INTERACTABLES packet");
    const auto count = reader.u16();
    if (!reader.good() || count == 0 || count > max_interactables_per_packet)
        return std::unexpected("Invalid xrRazom JOIN_INTERACTABLES count");
    JoinInteractables bulk;
    bulk.entries.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        InteractEvent ev;
        ev.entity_id = reader.u16();
        ev.kind = static_cast<InteractKind>(reader.u8());
        ev.state = reader.u8();
        if (!reader.good() || !valid_interact_event(ev))
            return std::unexpected("Invalid xrRazom JOIN_INTERACTABLES entry");
        bulk.entries.push_back(ev);
    }
    if (!reader.finished())
        return std::unexpected("Trailing bytes in xrRazom JOIN_INTERACTABLES");
    return bulk;
}

std::expected<WireBytes, const char*> encode_interact(const InteractEvent& event)
{
    if (!valid_interact_event(event))
        return std::unexpected("Invalid xrRazom INTERACT");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::INTERACT));
    writer.u16(event.entity_id);
    writer.u8(static_cast<std::uint8_t>(event.kind));
    writer.u8(event.state);
    if (!writer.good())
        return std::unexpected("xrRazom INTERACT exceeds wire limit");
    return std::move(writer).take();
}

std::expected<InteractEvent, const char*> decode_interact(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::INTERACT))
        return std::unexpected("Expected an xrRazom INTERACT packet");
    InteractEvent ev;
    ev.entity_id = reader.u16();
    ev.kind = static_cast<InteractKind>(reader.u8());
    ev.state = reader.u8();
    if (!reader.finished() || !valid_interact_event(ev))
        return std::unexpected("Invalid xrRazom INTERACT fields");
    return ev;
}

std::expected<WireBytes, const char*> encode_logic_section(const LogicSectionEvent& event)
{
    if (!valid_logic_section(event))
        return std::unexpected("Invalid xrRazom LOGIC_SECTION");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::LOGIC_SECTION));
    writer.u16(event.entity_id);
    writer.string(event.section);
    if (!writer.good())
        return std::unexpected("xrRazom LOGIC_SECTION exceeds wire limit");
    return std::move(writer).take();
}

std::expected<LogicSectionEvent, const char*> decode_logic_section(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::LOGIC_SECTION))
        return std::unexpected("Expected an xrRazom LOGIC_SECTION packet");
    const auto entity_id = reader.u16();
    const auto section = reader.string();
    if (!reader.finished())
        return std::unexpected("Invalid xrRazom LOGIC_SECTION framing");
    LogicSectionEvent ev{entity_id, std::string(section)};
    if (!valid_logic_section(ev))
        return std::unexpected("Invalid xrRazom LOGIC_SECTION fields");
    return ev;
}

std::expected<WireBytes, const char*> encode_join_task_bulk(const JoinTaskBulk& bulk)
{
    if (bulk.tasks.empty() || bulk.tasks.size() > max_tasks_per_bulk)
        return std::unexpected("Invalid xrRazom JOIN_TASK_BULK count");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::JOIN_TASK_BULK));
    writer.u16(static_cast<std::uint16_t>(bulk.tasks.size()));
    for (const auto& task : bulk.tasks)
    {
        if (!valid_task_entry(task))
            return std::unexpected("Invalid xrRazom JOIN_TASK_BULK entry");
        write_task_entry(writer, task);
    }
    if (!writer.good())
        return std::unexpected("xrRazom JOIN_TASK_BULK exceeds wire limit");
    return std::move(writer).take();
}

std::expected<JoinTaskBulk, const char*> decode_join_task_bulk(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::JOIN_TASK_BULK))
        return std::unexpected("Expected an xrRazom JOIN_TASK_BULK packet");
    const auto count = reader.u16();
    if (!reader.good() || count == 0 || count > max_tasks_per_bulk)
        return std::unexpected("Invalid xrRazom JOIN_TASK_BULK count");
    JoinTaskBulk bulk;
    bulk.tasks.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        auto task = read_task_entry(reader);
        if (!task)
            return std::unexpected(task.error());
        bulk.tasks.push_back(std::move(*task));
    }
    if (!reader.finished())
        return std::unexpected("Trailing bytes in xrRazom JOIN_TASK_BULK");
    return bulk;
}

std::expected<WireBytes, const char*> encode_task_update(const TaskUpdate& update)
{
    if (!valid_task_entry(update.task))
        return std::unexpected("Invalid xrRazom TASK_UPDATE");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::TASK_UPDATE));
    write_task_entry(writer, update.task);
    if (!writer.good())
        return std::unexpected("xrRazom TASK_UPDATE exceeds wire limit");
    return std::move(writer).take();
}

std::expected<TaskUpdate, const char*> decode_task_update(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::TASK_UPDATE))
        return std::unexpected("Expected an xrRazom TASK_UPDATE packet");
    auto task = read_task_entry(reader);
    if (!task)
        return std::unexpected(task.error());
    if (!reader.finished())
        return std::unexpected("Trailing bytes in xrRazom TASK_UPDATE");
    return TaskUpdate{std::move(*task)};
}

std::expected<WireBytes, const char*> encode_forced_task(const ForcedTaskEvent& event)
{
    if (!valid_forced_task(event))
        return std::unexpected("Invalid xrRazom FORCED_TASK");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::FORCED_TASK));
    writer.string(event.task_id);
    writer.u8(static_cast<std::uint8_t>(event.status));
    if (!writer.good())
        return std::unexpected("xrRazom FORCED_TASK exceeds wire limit");
    return std::move(writer).take();
}

std::expected<ForcedTaskEvent, const char*> decode_forced_task(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::FORCED_TASK))
        return std::unexpected("Expected an xrRazom FORCED_TASK packet");
    const auto task_id = reader.string();
    const auto status_raw = reader.u8();
    if (!reader.finished())
        return std::unexpected("Invalid xrRazom FORCED_TASK framing");
    ForcedTaskEvent ev{std::string(task_id), static_cast<ForcedTaskStatus>(status_raw)};
    if (!valid_forced_task(ev))
        return std::unexpected("Invalid xrRazom FORCED_TASK fields");
    return ev;
}

std::expected<WireBytes, const char*> encode_quest_list_request(const QuestListRequest& req)
{
    if (!is_leasable_id(req.npc_id))
        return std::unexpected("Invalid xrRazom QUEST_LIST_REQUEST");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::QUEST_LIST_REQUEST));
    writer.u16(req.npc_id);
    if (!writer.good())
        return std::unexpected("xrRazom QUEST_LIST_REQUEST exceeds wire limit");
    return std::move(writer).take();
}

std::expected<QuestListRequest, const char*> decode_quest_list_request(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::QUEST_LIST_REQUEST))
        return std::unexpected("Expected an xrRazom QUEST_LIST_REQUEST packet");
    QuestListRequest req{reader.u16()};
    if (!reader.finished() || !is_leasable_id(req.npc_id))
        return std::unexpected("Invalid xrRazom QUEST_LIST_REQUEST");
    return req;
}

std::expected<WireBytes, const char*> encode_quest_list_response(const QuestListResponse& rsp)
{
    if (!valid_quest_list_response(rsp))
        return std::unexpected("Invalid xrRazom QUEST_LIST_RESPONSE");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::QUEST_LIST_RESPONSE));
    writer.u16(rsp.npc_id);
    writer.u8(static_cast<std::uint8_t>(rsp.available_task_ids.size()));
    for (const auto& id : rsp.available_task_ids)
        writer.string(id);
    writer.u8(static_cast<std::uint8_t>(rsp.ongoing_task_ids.size()));
    for (const auto& id : rsp.ongoing_task_ids)
        writer.string(id);
    if (!writer.good())
        return std::unexpected("xrRazom QUEST_LIST_RESPONSE exceeds wire limit");
    return std::move(writer).take();
}

std::expected<QuestListResponse, const char*> decode_quest_list_response(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::QUEST_LIST_RESPONSE))
        return std::unexpected("Expected an xrRazom QUEST_LIST_RESPONSE packet");
    QuestListResponse rsp;
    rsp.npc_id = reader.u16();
    const auto avail = reader.u8();
    if (!reader.good() || avail > max_quest_list_ids)
        return std::unexpected("Invalid xrRazom QUEST_LIST_RESPONSE available count");
    rsp.available_task_ids.reserve(avail);
    for (std::uint8_t i = 0; i < avail; ++i)
    {
        const auto id = reader.string();
        if (!reader.good() || !valid_nonempty_text(id, max_task_id_len))
            return std::unexpected("Invalid xrRazom QUEST_LIST_RESPONSE available id");
        rsp.available_task_ids.emplace_back(id);
    }
    const auto ongoing = reader.u8();
    if (!reader.good() || ongoing > max_quest_list_ids)
        return std::unexpected("Invalid xrRazom QUEST_LIST_RESPONSE ongoing count");
    rsp.ongoing_task_ids.reserve(ongoing);
    for (std::uint8_t i = 0; i < ongoing; ++i)
    {
        const auto id = reader.string();
        if (!reader.good() || !valid_nonempty_text(id, max_task_id_len))
            return std::unexpected("Invalid xrRazom QUEST_LIST_RESPONSE ongoing id");
        rsp.ongoing_task_ids.emplace_back(id);
    }
    if (!reader.finished() || !valid_quest_list_response(rsp))
        return std::unexpected("Invalid xrRazom QUEST_LIST_RESPONSE framing");
    return rsp;
}

std::expected<WireBytes, const char*> encode_quest_accept(const QuestAccept& req)
{
    if (!is_leasable_id(req.npc_id) || !req.request_id || !valid_nonempty_text(req.task_id, max_task_id_len))
        return std::unexpected("Invalid xrRazom QUEST_ACCEPT");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::QUEST_ACCEPT));
    writer.u16(req.npc_id);
    writer.u32(req.request_id);
    writer.string(req.task_id);
    if (!writer.good())
        return std::unexpected("xrRazom QUEST_ACCEPT exceeds wire limit");
    return std::move(writer).take();
}

std::expected<QuestAccept, const char*> decode_quest_accept(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::QUEST_ACCEPT))
        return std::unexpected("Expected an xrRazom QUEST_ACCEPT packet");
    const auto npc_id = reader.u16();
    const auto request_id = reader.u32();
    const auto task_id = reader.string();
    if (!reader.finished() || !is_leasable_id(npc_id) || !request_id ||
        !valid_nonempty_text(task_id, max_task_id_len))
        return std::unexpected("Invalid xrRazom QUEST_ACCEPT framing");
    return QuestAccept{npc_id, std::string(task_id), request_id};
}

std::expected<WireBytes, const char*> encode_quest_skip(const QuestSkip& req)
{
    if (!is_leasable_id(req.npc_id) || !req.request_id || !valid_nonempty_text(req.task_id, max_task_id_len))
        return std::unexpected("Invalid xrRazom QUEST_SKIP");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::QUEST_SKIP));
    writer.u16(req.npc_id);
    writer.u32(req.request_id);
    writer.string(req.task_id);
    if (!writer.good())
        return std::unexpected("xrRazom QUEST_SKIP exceeds wire limit");
    return std::move(writer).take();
}

std::expected<QuestSkip, const char*> decode_quest_skip(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::QUEST_SKIP))
        return std::unexpected("Expected an xrRazom QUEST_SKIP packet");
    const auto npc_id = reader.u16();
    const auto request_id = reader.u32();
    const auto task_id = reader.string();
    if (!reader.finished() || !is_leasable_id(npc_id) || !request_id ||
        !valid_nonempty_text(task_id, max_task_id_len))
        return std::unexpected("Invalid xrRazom QUEST_SKIP framing");
    return QuestSkip{npc_id, std::string(task_id), request_id};
}

std::expected<WireBytes, const char*> encode_quest_reward(const QuestReward& reward)
{
    if (!valid_quest_reward(reward))
        return std::unexpected("Invalid xrRazom QUEST_REWARD");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::QUEST_REWARD));
    writer.u32(reward.run_id);
    writer.u16(reward.part_index);
    writer.string(reward.task_id);
    writer.s32(reward.money);
    writer.u8(static_cast<std::uint8_t>(reward.items.size()));
    for (const auto& item : reward.items)
        writer.string(item);
    if (!writer.good())
        return std::unexpected("xrRazom QUEST_REWARD exceeds wire limit");
    return std::move(writer).take();
}

std::expected<QuestReward, const char*> decode_quest_reward(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::QUEST_REWARD))
        return std::unexpected("Expected an xrRazom QUEST_REWARD packet");
    QuestReward reward;
    reward.run_id = reader.u32();
    reward.part_index = reader.u16();
    const auto task_id = reader.string();
    reward.money = reader.s32();
    const auto count = reader.u8();
    if (!reader.good() || count > max_quest_reward_items || !valid_nonempty_text(task_id, max_task_id_len))
        return std::unexpected("Invalid xrRazom QUEST_REWARD header");
    reward.task_id.assign(task_id);
    reward.items.reserve(count);
    for (std::uint8_t i = 0; i < count; ++i)
    {
        const auto item = reader.string();
        if (!reader.good() || !valid_nonempty_text(item, max_quest_item_len))
            return std::unexpected("Invalid xrRazom QUEST_REWARD item");
        reward.items.emplace_back(item);
    }
    if (!reader.finished() || !valid_quest_reward(reward))
        return std::unexpected("Invalid xrRazom QUEST_REWARD framing");
    return reward;
}
}
