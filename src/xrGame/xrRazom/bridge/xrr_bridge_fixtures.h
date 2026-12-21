#pragma once

class CSE_Abstract;
class CSE_ALifeDynamicObject;

namespace xrr
{
void on_fixture_registered(CSE_ALifeDynamicObject& object);
void on_fixture_unregistered(CSE_ALifeDynamicObject& object);
bool is_fixture_mirror(const CSE_Abstract& object);
}
