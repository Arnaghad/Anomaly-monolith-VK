#pragma once

#include <cstdint>

class CSE_Abstract;
class CSE_ALifeDynamicObject;

namespace xrr
{
void include_shared_item_in_cut(const CSE_ALifeDynamicObject& object);
void remember_guest_shared_item(const CSE_ALifeDynamicObject& object);
bool intercept_guest_item_take(CSE_Abstract& entity);
bool intercept_guest_item_reject(CSE_Abstract& parent, CSE_Abstract& entity);
void on_item_ownership_changed(CSE_Abstract& entity, std::uint16_t new_parent);
void on_item_registered(CSE_ALifeDynamicObject& object);
void on_item_unregistered(CSE_ALifeDynamicObject& object);
void on_item_condition_set(std::uint16_t item_id, float condition);
}
