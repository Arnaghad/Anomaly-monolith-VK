#include "../../StdAfx.h"
#include "../bridge/xrr_bridge_creatures.h"
#include "../bridge/xrr_bridge_world.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"

namespace xrr
{
bool blocks_local_creature(CSE_Abstract& object)
{
    return is_lan_guest() && (smart_cast<CSE_ALifeCreatureAbstract*>(&object) ||
        smart_cast<CSE_ALifeOnlineOfflineGroup*>(&object) || smart_cast<CSE_ALifeGroupAbstract*>(&object));
}
}
