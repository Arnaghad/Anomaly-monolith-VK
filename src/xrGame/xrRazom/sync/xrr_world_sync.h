#pragma once

#include "xrr_world_sync_wire.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace xrr
{
void set_world_sync_active(bool active);
void reset_world_sync();

std::vector<JoinInteractables> capture_host_interactables();
std::vector<InteractEvent> take_local_interact_events();
void apply_remote_interact(const InteractEvent& event);

void queue_local_logic_section(std::uint16_t entity_id, std::string_view section);
std::vector<LogicSectionEvent> capture_host_logic_sections();
std::vector<LogicSectionEvent> take_local_logic_sections();
void apply_remote_logic_section(const LogicSectionEvent& event);

void queue_local_task_update(TaskSnapshotEntry entry);
void queue_local_forced_task(ForcedTaskEvent event);
std::vector<JoinTaskBulk> capture_host_task_bulks();
std::vector<TaskSyncEvent> take_local_task_events();
void apply_remote_task_event(const TaskSyncEvent& event, bool is_host);

QuestListResponse capture_host_quest_list(std::uint16_t npc_id);
bool apply_host_quest_accept(std::uint16_t npc_id, std::string_view task_id);
bool apply_host_quest_skip(std::uint16_t npc_id, std::string_view task_id);
void apply_guest_quest_list(const QuestListResponse& rsp);
void apply_guest_quest_reward(const QuestReward& reward);
}
