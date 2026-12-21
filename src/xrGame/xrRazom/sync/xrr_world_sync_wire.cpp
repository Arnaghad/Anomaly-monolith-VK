#include "xrr_world_sync_wire.h"
#include "../core/xrr_id_space.h"
#include "../net/xrr_messages.h"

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
        valid_optional_text(task.descr, max_task_text_len);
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
    if (!reader.good())
        return std::unexpected("Truncated xrRazom task entry");
    task.task_id.assign(task_id);
    task.title.assign(title);
    task.descr.assign(descr);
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
}
