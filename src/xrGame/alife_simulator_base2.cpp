////////////////////////////////////////////////////////////////////////////
//	Module 		: alife_simulator_base2.cpp
//	Created 	: 25.12.2002
//  Modified 	: 12.05.2004
//	Author		: Dmitriy Iassenev
//	Description : ALife Simulator base class
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "alife_simulator_base.h"
#include "relation_registry.h"
#include "alife_registry_wrappers.h"
#include "xrServer_Objects_ALife_Items.h"
#include "alife_graph_registry.h"
#include "alife_object_registry.h"
#include "alife_story_registry.h"
#include "alife_schedule_registry.h"
#include "alife_smart_terrain_registry.h"
#include "alife_group_registry.h"
#ifdef XRAY_ENABLE_XRRAZOM
#include "xrRazom/bridge/xrr_bridge_creatures.h"
#include "xrRazom/bridge/xrr_bridge_fixtures.h"
#include "xrRazom/bridge/xrr_bridge_items.h"
#include "xrRazom/bridge/xrr_bridge_physics.h"
#endif

using namespace ALife;

void CALifeSimulatorBase::register_object(CSE_ALifeDynamicObject* object, bool add_object)
{
	object->on_before_register();

	if (add_object)
		objects().add(object);

	graph().update(object);
	scheduled().add(object);
	story_objects().add(object->m_story_id, object);
	smart_terrains().add(object);
	groups().add(object);

	setup_simulator(object);

	CSE_ALifeInventoryItem* item = smart_cast<CSE_ALifeInventoryItem*>(object);
	if (item && item->attached())
	{
		CSE_ALifeDynamicObject* II = objects().object(item->base()->ID_Parent);

#ifdef DEBUG
		if (std::find(II->children.begin(),II->children.end(),item->base()->ID) != II->children.end()) {
			Msg							("[LSS] Specified item [%s][%d] is already attached to the specified object [%s][%d]",item->base()->name_replace(),item->base()->ID,II->name_replace(),II->ID);
			FATAL						("[LSS] Cannot recover from the previous error!");
		}
#endif

		II->children.push_back(item->base()->ID);
		II->attach(item, true, false);
	}

#ifdef XRAY_ENABLE_XRRAZOM
	if (add_object)
	{
		xrr::on_alife_entity_spawned_id(object->ID);
		xrr::on_fixture_registered(*object);
		xrr::on_item_registered(*object);
	}
#endif
	if (can_register_objects())
		object->on_register();
}

void CALifeSimulatorBase::unregister_object(CSE_ALifeDynamicObject* object, bool alife_query)
{
#ifdef XRAY_ENABLE_XRRAZOM
	xrr::on_creature_released(*object);
	xrr::on_fixture_unregistered(*object);
	xrr::on_item_unregistered(*object);
	xrr::on_world_object_released(*object);
#endif
	object->on_unregister();
#ifdef XRAY_ENABLE_XRRAZOM
	xrr::forget_creature_mirror(*object);
#endif

	CSE_ALifeInventoryItem* item = smart_cast<CSE_ALifeInventoryItem*>(object);
	if (item && item->attached())
		graph().detach(*objects().object(item->base()->ID_Parent), item,
		               objects().object(item->base()->ID_Parent)->m_tGraphID, alife_query);

	objects().remove(object->ID);
	story_objects().remove(object->m_story_id);
	smart_terrains().remove(object);
	groups().remove(object);

	if (!object->m_bOnline)
	{
		graph().remove(object, object->m_tGraphID);
		scheduled().remove(object);
	}
	else if (object->ID_Parent == 0xffff)
	{
		//			if (object->used_ai_locations())
		graph().level().remove(object, !object->used_ai_locations());
	}
}

void CALifeSimulatorBase::on_death(CSE_Abstract* killed, CSE_Abstract* killer)
{
	typedef CSE_ALifeOnlineOfflineGroup::MEMBER GROUP_MEMBER;

	CSE_ALifeCreatureAbstract* creature = smart_cast<CSE_ALifeCreatureAbstract*>(killed);
	if (creature)
		creature->on_death(killer);
#ifdef XRAY_ENABLE_XRRAZOM
	if (killed)
	{
		xrr::on_creature_died(*killed, killer ? killer->ID : u16(0xffff));
		xrr::on_corpse_died(killed->ID);
	}
#endif

	GROUP_MEMBER* member = smart_cast<GROUP_MEMBER*>(killed);
	if (!member)
		return;

	if (member->m_group_id == 0xffff)
		return;

	groups().object(member->m_group_id).notify_on_member_death(member);
}
