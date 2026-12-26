#include "../../StdAfx.h"
#include "xrr_emote.h"
#include "xrr_phased_gesture.h"
#include "../bridge/xrr_bridge_player.h"

#include "../../Actor.h"
#include "../../ActorEffector.h"
#include "../../Level.h"
#include "../../PostprocessAnimator.h"
#include "../../UIGameCustom.h"
#include "../../ai_space.h"
#include "../../actor_defs.h"
#include "../../cameralook.h"
#include "xrServerEntities/script_engine.h"
#include "../../xr_level_controller.h"
#include "Include/xrRender/KinematicsAnimated.h"

extern "C"
{
#include "lua.h"
}

extern bool g_bDisableAllInput;

namespace xrr
{
namespace
{
constexpr float VIEW_DISTANCE = 2.5f;
constexpr float VIEW_YAW_OFFSET = 0.5f;
constexpr float VIEW_PITCH = 0.15f;
constexpr float LOW_VIEW_DROP = 0.6f;
constexpr float DROP_RATE = 4.f;
constexpr float GLIDE_TIME = 0.5f;
constexpr float IN_HEAD_RADIUS = 0.35f;
constexpr int FADE_EFFECT_ID = 8800;
constexpr pcstr FADE_EFFECT = "camera_effects\\xrr_emote_fade.ppe";

struct EmoteView
{
    bool on{ false };
    bool leaving{ false };
    bool low{ false };
    bool in_head{ false };
    shared_str base;
    float old_distance{ 0.f };
    float glide{ 0.f };
    float drop{ 0.f };
    float orbit_yaw{ 0.f };
    float orbit_pitch{ 0.f };
};

EmoteView s_view;
XrrPhasedGesture s_local_gesture;
ref_sound s_emote_sound;
EmoteSendFn s_send_fn = nullptr;
EmoteSessionActiveFn s_session_active_fn = nullptr;

CCameraLook* free_look(CActor* actor)
{
    return static_cast<CCameraLook*>(actor->xrr_cam_free_look());
}

bool drives_camera(CActor* actor)
{
    return s_view.on && actor && actor == g_actor && actor->active_cam() == eacFreeLook;
}

void notify_view(bool on)
{
    lua_State* L = ai().script_engine().lua();
    if (!L)
        return;
    const int top = lua_gettop(L);
    lua_getglobal(L, "xrr_on_emote_view");
    if (lua_isfunction(L, -1))
    {
        lua_pushboolean(L, on ? 1 : 0);
        if (lua_pcall(L, 1, 0, 0) != 0)
            Msg("![xrRazom][emote] xrr_on_emote_view error: %s", lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

void play_fade()
{
    if (!g_pGameLevel)
        return;
    string_path full;
    if (!FS.exist(full, "$game_anims$", FADE_EFFECT))
        return;
    if (Level().Cameras().GetPPEffector(EEffectorPPType(FADE_EFFECT_ID)))
        return;
    CPostprocessAnimator* effect = xr_new<CPostprocessAnimator>(FADE_EFFECT_ID, false);
    effect->Load(FADE_EFFECT);
    Level().Cameras().AddPPEffector(effect);
}

void enter_view(CActor* actor)
{
    const CCameraBase* eye = actor->cam_FirstEye();
    const float yaw = eye ? eye->yaw : 0.f;

    actor->cam_Set(eacFreeLook);
    if (CCameraLook* cam = free_look(actor))
    {
        cam->Set(yaw + VIEW_YAW_OFFSET, VIEW_PITCH, 0.f);
        s_view.old_distance = cam->xrr_swap_distance(VIEW_DISTANCE);
        s_view.orbit_yaw = cam->yaw;
        s_view.orbit_pitch = cam->pitch;
    }
    s_view.on = true;
    s_view.leaving = false;
    s_view.in_head = true;
    s_view.glide = 0.f;
    s_view.drop = 0.f;
    play_fade();
    notify_view(true);
}

void cut_view()
{
    if (!s_view.on)
        return;
    s_view.on = false;
    s_view.leaving = false;

    CActor* actor = g_pGameLevel ? Actor() : nullptr;
    if (actor)
    {
        if (CCameraLook* cam = free_look(actor))
            cam->xrr_swap_distance(s_view.old_distance);
    }
    if (actor && actor->active_cam() == eacFreeLook && actor->g_Alive())
    {
        CCameraBase* eye = actor->cam_FirstEye();
        const float yaw = eye ? eye->yaw : 0.f;
        const float pitch = eye ? eye->pitch : 0.f;
        actor->cam_Set(eacFirstEye);
        if (eye)
            eye->Set(yaw, pitch, 0.f);
    }
    if (g_pGameLevel)
    {
        Level().Cameras().RemovePPEffector(EEffectorPPType(FADE_EFFECT_ID));
        notify_view(false);
    }
}

bool can_start(CActor* actor)
{
    if (!s_session_active_fn || !s_session_active_fn() || !actor || !actor->g_Alive())
        return false;
    if (emote_playing(actor))
        return true;
    return (actor->active_cam() == eacFirstEye || drives_camera(actor))
        && actor->cam_freelook == ACTOR_DEFS::eflDisabled
        && !actor->m_FPCam
        && !actor->Holder()
        && !actor->IsTalking()
        && !(actor->MovingState() & ACTOR_DEFS::mcClimb)
        && !is_local_actor_incapacitated();
}
} // namespace

void set_emote_hooks(EmoteSendFn send_fn, EmoteSessionActiveFn session_active_fn)
{
    s_send_fn = send_fn;
    s_session_active_fn = session_active_fn;
}

void emote_start(pcstr base, pcstr sound, bool low)
{
    CActor* actor = g_pGameLevel ? Actor() : nullptr;
    if (!base || !base[0] || !can_start(actor) || s_local_gesture.plays(base))
        return;

    IKinematicsAnimated* ka = smart_cast<IKinematicsAnimated*>(actor->Visual());
    s_local_gesture.on_edge(ka, actor->ID(), base, GestureEdge::enter, actor->MovingState());
    if (!s_local_gesture.plays(base))
        return;

    const char* snd_name = sound ? sound : "";
    if (s_send_fn)
        s_send_fn(base, GestureEdge::enter, snd_name);

    if (snd_name[0])
    {
        string_path fn;
        if (FS.exist(fn, "$game_sounds$", snd_name, ".ogg"))
        {
            s_emote_sound.destroy();
            s_emote_sound.create(snd_name, st_Effect, sg_SourceType);
            s_emote_sound.play_at_pos(actor, actor->Position());
        }
    }

    s_view.base = base;
    s_view.low = low;
    s_view.leaving = false;
    if (!s_view.on)
        enter_view(actor);
}

void emote_stop()
{
    CActor* actor = g_pGameLevel ? Actor() : nullptr;
    if (!emote_playing(actor))
        return;
    const shared_str base = s_view.base;
    if (s_send_fn)
        s_send_fn(base.c_str(), GestureEdge::exit, "");
    IKinematicsAnimated* ka = actor ? smart_cast<IKinematicsAnimated*>(actor->Visual()) : nullptr;
    s_local_gesture.on_edge(ka, actor ? actor->ID() : u16(-1), base.c_str(),
                            GestureEdge::exit, actor ? actor->MovingState() : 0u);
}

void emote_frame()
{
    if (!s_view.on)
        return;
    CActor* actor = g_pGameLevel ? Actor() : nullptr;
    if (!actor || !actor->g_Alive() || actor->Holder())
    {
        cut_view();
        return;
    }
    if (emote_playing(actor))
        return;
    if (!s_view.leaving)
    {
        s_view.leaving = true;
        play_fade();
    }
    if (s_view.glide <= 0.f || !drives_camera(actor))
        cut_view();
}

void emote_reset()
{
    cut_view();
    s_local_gesture.reset();
    s_emote_sound.destroy();
}

MotionID local_full_body_motion(const CActor* actor, const MotionID& current_legs)
{
    if (!actor || actor != g_actor)
        return MotionID();
    IKinematicsAnimated* ka = smart_cast<IKinematicsAnimated*>(const_cast<CActor*>(actor)->Visual());
    return s_local_gesture.resolve(ka, current_legs, actor->MovingState(), is_local_actor_incapacitated());
}

bool emote_playing(const CActor* actor)
{
    return s_view.on && actor && actor == g_actor && s_local_gesture.plays(s_view.base.c_str());
}

float emote_pivot_drop(CActor* actor)
{
    return drives_camera(actor) ? s_view.drop : 0.f;
}

bool emote_camera_in_head(CActor* actor)
{
    return drives_camera(actor) && s_view.in_head;
}

void emote_glide_camera(CActor* actor, float dt)
{
    if (!drives_camera(actor))
        return;
    CCameraBase* eye = actor->cam_FirstEye();
    CCameraBase* cam = actor->xrr_cam_free_look();
    if (!eye || !cam)
        return;

    s_view.glide += (s_view.leaving ? -dt : dt) / GLIDE_TIME;
    clamp(s_view.glide, 0.f, 1.f);
    const float target_drop = s_view.low ? LOW_VIEW_DROP : 0.f;
    s_view.drop += (target_drop - s_view.drop) * _min(dt * DROP_RATE, 1.f);

    if (s_view.leaving)
    {
        eye->yaw += cam->yaw - s_view.orbit_yaw;
        eye->pitch += cam->pitch - s_view.orbit_pitch;
        clamp(eye->pitch, eye->lim_pitch[0], eye->lim_pitch[1]);
    }
    s_view.orbit_yaw = cam->yaw;
    s_view.orbit_pitch = cam->pitch;

    const float share = s_view.glide * s_view.glide * (3.f - 2.f * s_view.glide);
    if (share < 1.f)
    {
        float eye_yaw, eye_pitch, cam_yaw, cam_pitch;
        eye->vDirection.getHP(eye_yaw, eye_pitch);
        cam->vDirection.getHP(cam_yaw, cam_pitch);
        cam->vDirection.setHP(angle_lerp(eye_yaw, cam_yaw, share),
                              angle_lerp(eye_pitch, cam_pitch, share));
        cam->vNormal.lerp(eye->vNormal, Fvector(cam->vNormal), share);
        cam->vPosition.lerp(eye->vPosition, Fvector(cam->vPosition), share);
    }
    s_view.in_head = cam->vPosition.distance_to(eye->vPosition) < IN_HEAD_RADIUS;
}

void emote_keypress()
{
    if (!can_start(g_pGameLevel ? Actor() : nullptr))
        return;
    lua_State* L = ai().script_engine().lua();
    if (!L)
        return;
    const int top = lua_gettop(L);
    lua_getglobal(L, "xrr_open_emote_wheel");
    if (lua_isfunction(L, -1))
    {
        if (lua_pcall(L, 0, 0, 0) != 0)
            Msg("![xrRazom][emote] xrr_open_emote_wheel error: %s", lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

bool emote_takes_key(int action)
{
    if (!emote_playing(g_actor))
        return false;
    if (Device.Paused() || g_bDisableAllInput)
        return false;
    if (CurrentGameUI() && CurrentGameUI()->TopInputReceiver())
        return false;

    switch (action)
    {
    case kFWD:
    case kBACK:
    case kL_STRAFE:
    case kR_STRAFE:
    case kLEFT:
    case kRIGHT:
    case kUP:
    case kDOWN:
    case kCAM_ZOOM_IN:
    case kCAM_ZOOM_OUT:
    case kPAUSE:
    case kCONSOLE:
    case kEDITOR:
    case kSCREENSHOT:
    case kQUICK_SAVE:
    case kQUICK_LOAD:
    case kXRR_VOICE_PTT:
    case kXRR_SET_CAMP:
    case kXRR_EMOTE:
    case kCHAT:
    case kCHAT_TEAM:
        return false;
    default:
        break;
    }

    emote_stop();
    return true;
}
} // namespace xrr
