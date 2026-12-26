#pragma once

#include "xrr_player_combat.h"

namespace xrr
{
using EmoteSendFn = bool (*)(const char* base, GestureEdge edge, const char* sound);
using EmoteSessionActiveFn = bool (*)();

void set_emote_hooks(EmoteSendFn send_fn, EmoteSessionActiveFn session_active_fn);
void emote_start(pcstr base, pcstr sound, bool low);
void emote_stop();
void emote_frame();
void emote_reset();
} // namespace xrr
