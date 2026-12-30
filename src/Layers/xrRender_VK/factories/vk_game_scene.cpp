#include "../../xrCore/xrCore.h"
#ifndef ENGINE_API
#define ENGINE_API
#endif
#include "../../xrEngine/IRender.h"
#include "../../Include/xrRender/Kinematics.h"
#include "../../Include/xrRender/RenderVisual.h"

#include "factories/vk_game_scene.h"
#include "factories/vk_render_context.h"
#include "postprocess/vk_taa.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace xray::render::vulkan
{
namespace
{
struct reader_closer
{
    void operator()(IReader* reader) const noexcept { FS.r_close(reader); }
};
using level_reader = std::unique_ptr<IReader, reader_closer>;

void record_upload_stat(vk_game_scene::prep_profile& profile, char const* kind,
    std::string const& name, u64 bytes, double elapsed_ms) noexcept
{
    profile.upload_ms = elapsed_ms;
    profile.upload_kb = static_cast<u32>(bytes / 1024ull);
    std::string const tag = std::string(kind) + ":" + name;
    std::string const tail = (tag.size() <= 47) ? tag : (std::string(kind) + ":.." + tag.substr(tag.size() - 43));
    std::snprintf(profile.upload_tag, sizeof(profile.upload_tag), "%s", tail.c_str());
}

u64 estimate_ogf_bytes(ogf_model const& model) noexcept
{
    u64 bytes = 0;
    for (auto const& sm : model.meshes)
    {
        auto const& inds = sm.raw_indices.empty() ? sm.indices : sm.raw_indices;
        bytes += sm.vertices.size() * sizeof(scene_vertex)
            + inds.size() * sizeof(u16)
            + sm.skeletal_vertices.size() * sizeof(ogf_skeletal_vertex);
    }
    return bytes;
}

float terrain_detail_scale(std::string const& texture)
{
    constexpr u32 detail_extension = 0x0815; // THM_CHUNK_DETAIL_EXT
    string_path filename;
    if (!FS.exist(filename, "$level$", texture.c_str(), ".thm")
        && !FS.exist(filename, "$game_textures$", texture.c_str(), ".thm"))
        return 0.0f;
    level_reader reader(FS.r_open(filename));
    if (!reader)
        return 0.0f;
    level_reader detail(reader->open_chunk(detail_extension));
    if (!detail)
        return 0.0f;
    auto const* text = static_cast<char const*>(detail->pointer());
    auto const* name_end = static_cast<char const*>(std::memchr(text, '\0', detail->length()));
    if (!name_end || size_t(name_end - text) + 1u + sizeof(float) > detail->length())
        return 0.0f;
    float scale;
    std::memcpy(&scale, name_end + 1, sizeof(scale));
    return std::isfinite(scale) && scale > 0.0f ? scale : 0.0f;
}
}

void vk_game_scene::instance_queue::clear() noexcept
{
    submissions.clear();
    instances.clear();
    previous_instances.clear();
    instance_slots.clear();
    previous_slots.clear();
    poses.clear();
    skin_reused.clear();
    snapshot_entry_indices.clear();
}

struct vk_game_scene::preloaded_entry
{
    ogf_model model;
};

struct vk_game_scene::preloaded_tex_entry
{
    vk_render_context::decoded_vfs_dds dds;
};

u32 vk_game_scene::instance_queue::update(vk_render_context& ctx,
    std::unordered_map<std::string, gpu_ogf_model>& models,
    std::function<bool(std::string const&, gpu_ogf_model&)> const& try_take_preloaded,
    std::function<int(std::string const&, gpu_ogf_model&)> const& step_async_ready,
    std::function<void(std::string const&)> const& request_async)
{
    previous_instances.swap(instances);
    previous_slots.swap(instance_slots);
    instances.clear();
    instance_slots.clear();
    poses.clear();

    u32 uploads = 0;

    for (auto const& draw : submissions)
    {
        auto const name = draw.visual->getDebugName();
        if (!*name || !**name)
            continue;
        auto it = models.find(*name);
        if (it == models.end())
        {
            if (step_async_ready)
            {
                gpu_ogf_model loaded;
                int st = 0;
                try
                {
                    st = step_async_ready(std::string(*name), loaded);
                }
                catch (std::exception const& error)
                {
                    Msg("! R5: model '%s': %s", *name, error.what());
                    it = models.emplace(*name, gpu_ogf_model{}).first;
                    st = 2;
                }
                if (it == models.end())
                {
                    if (st == 2)
                    {
                        it = models.emplace(*name, std::move(loaded)).first;
                        ++uploads;
                    }
                    else if (st == 1)
                    {
                        continue;
                    }
                    else
                    {
                        if (request_async)
                            request_async(std::string(*name));
                        continue;
                    }
                }
            }
            else
            {
                auto [entry, inserted] = models.try_emplace(*name);
                if (inserted)
                {
                    try
                    {
                        if (!try_take_preloaded || !try_take_preloaded(entry->first, entry->second))
                            entry->second = ctx.upload_vfs_ogf(*name);
                        ++uploads;
                    }
                    catch (std::exception const& error)
                    {
                        Msg("! R5: model '%s': %s", *name, error.what());
                    }
                }
                it = entry;
            }
        }
        if (it->second.submeshes.empty())
            continue;

        uintptr_t const visual_key = reinterpret_cast<uintptr_t>(draw.visual);
        instance_slots.try_emplace(visual_key, instances.size());
        auto previous = previous_slots.find(visual_key);
        if (previous != previous_slots.end())
        {
            instances.push_back(std::move(previous_instances[previous->second]));
            previous_slots.erase(previous);
        }
        else
        {
            instances.emplace_back();
        }
        auto& target = instances.back();
        target.model = &it->second;
        target.hemi_factor = draw.hemi_factor;
        target.sun_factor = draw.sun_factor;
        target.has_hemi_cube = draw.has_hemi_cube;
        target.owner = draw.owner;
        target.sky_bounce = draw.sky_bounce;
        std::copy_n(draw.hemi_cube, 6, target.hemi_cube);
        for (size_t row = 0; row < 4; ++row)
            for (size_t col = 0; col < 4; ++col)
                target.world[row * 4 + col] = draw.world.m[col][row];
        poses.push_back(PKinematics(draw.visual));
    }
    return uploads;
}

u32 vk_game_scene::instance_queue::update_from_snapshot(
    vk_render_context& ctx,
    std::unordered_map<std::string, gpu_ogf_model>& models,
    std::vector<vk_ogf_snapshot_entry> const& entries,
    std::vector<char> const& name_arena,
    std::vector<std::string>* out_newly_uploaded,
    std::function<bool(std::string const&, gpu_ogf_model&)> const& try_take_preloaded,
    std::function<int(std::string const&, gpu_ogf_model&)> const& step_async_ready,
    std::function<void(std::string const&)> const& request_async)
{
    previous_instances.swap(instances);
    previous_slots.swap(instance_slots);
    instances.clear();
    instance_slots.clear();
    poses.clear();
    snapshot_entry_indices.clear();

    u32 uploads = 0;
    std::string key_buf;

    for (u32 ei = 0; ei < static_cast<u32>(entries.size()); ++ei)
    {
        auto const& draw = entries[ei];
        if (draw.name_len == 0 || size_t(draw.name_offset) + size_t(draw.name_len) > name_arena.size())
            continue;
        key_buf.assign(name_arena.data() + draw.name_offset, draw.name_len);
        auto it = models.find(key_buf);
        if (it == models.end())
        {
            if (step_async_ready)
            {
                gpu_ogf_model loaded;
                int st = 0;
                try
                {
                    st = step_async_ready(key_buf, loaded);
                }
                catch (std::exception const& error)
                {
                    Msg("! R5: model '%s': %s", key_buf.c_str(), error.what());
                    it = models.emplace(key_buf, gpu_ogf_model{}).first;
                    st = 2;
                }
                if (it == models.end())
                {
                    if (st == 2)
                    {
                        bool const has_sub = !loaded.submeshes.empty();
                        it = models.emplace(key_buf, std::move(loaded)).first;
                        if (has_sub && out_newly_uploaded)
                            out_newly_uploaded->push_back(it->first);
                        ++uploads;
                    }
                    else if (st == 1)
                    {
                        continue;
                    }
                    else
                    {
                        if (request_async)
                            request_async(key_buf);
                        continue;
                    }
                }
            }
            else
            {
                auto [entry, inserted] = models.try_emplace(key_buf);
                if (inserted)
                {
                    try
                    {
                        if (!try_take_preloaded || !try_take_preloaded(entry->first, entry->second))
                            entry->second = ctx.upload_vfs_ogf(key_buf.c_str());
                        if (!entry->second.submeshes.empty() && out_newly_uploaded)
                            out_newly_uploaded->push_back(entry->first);
                        ++uploads;
                    }
                    catch (std::exception const& error)
                    {
                        Msg("! R5: model '%s': %s", key_buf.c_str(), error.what());
                    }
                }
                it = entry;
            }
        }
        if (it->second.submeshes.empty())
            continue;

        instance_slots.try_emplace(draw.visual_key, instances.size());
        auto previous = previous_slots.find(draw.visual_key);
        if (previous != previous_slots.end())
        {
            instances.push_back(std::move(previous_instances[previous->second]));
            previous_slots.erase(previous);
        }
        else
        {
            instances.emplace_back();
        }
        auto& target = instances.back();
        target.model = &it->second;
        target.hemi_factor = draw.hemi_factor;
        target.sun_factor = draw.sun_factor;
        target.has_hemi_cube = draw.has_hemi_cube;
        target.owner = draw.owner;
        target.sky_bounce = draw.sky_bounce;
        std::copy_n(draw.hemi_cube, 6, target.hemi_cube);
        std::copy_n(draw.world, 16, target.world);
        poses.push_back(draw.has_pose ? reinterpret_cast<IKinematics*>(uintptr_t(1)) : nullptr);
        snapshot_entry_indices.push_back(ei);
    }
    return uploads;
}

bool vk_game_scene::instance_queue::has_poses() const noexcept
{
    return std::any_of(poses.begin(), poses.end(), [](IKinematics const* pose) { return pose != nullptr; });
}

void vk_game_scene::instance_queue::reserve_reused_skinning(vk_render_context& ctx, bool exact_bones,
    bool already_calculated)
{
    skin_reused.assign(instances.size(), 0u);
    for (size_t i = 0; i < instances.size(); ++i)
    {
        if (poses[i] && ctx.try_reuse_ogf_skinning(instances[i], *poses[i], exact_bones, already_calculated))
            skin_reused[i] = 1u;
    }
}

void vk_game_scene::instance_queue::prepare_skinning(vk_render_context& ctx, bool exact_bones, bool reserved,
    bool manage_batch)
{
    if (manage_batch)
        ctx.scene.begin_skinning_batch();
    try
    {
        for (size_t i = 0; i < instances.size(); ++i)
        {
            if (!poses[i])
                continue;
            if (reserved && i < skin_reused.size() && skin_reused[i])
                continue;
            ctx.prepare_ogf_skinning(instances[i], *poses[i], exact_bones, reserved);
        }
    }
    catch (...)
    {
        if (manage_batch)
            ctx.scene.end_skinning_batch();
        throw;
    }
    if (manage_batch)
        ctx.scene.end_skinning_batch();
}

namespace
{
struct upload_batch_guard
{
    vulkan_backend& backend;
    explicit upload_batch_guard(vulkan_backend& b) : backend(b) { backend.begin_upload_batch(); }
    ~upload_batch_guard() { try { backend.end_upload_batch(); } catch (...) {} }
};
} // namespace

void vk_game_scene::start_preload_worker()
{
    std::lock_guard<std::mutex> lock(m_preload_mutex);
    if (m_preload_thread.joinable())
        return;
    m_preload_stop = false;
    m_preload_thread = std::thread([this]()
    {
        std::unordered_set<std::string> decoded_tex_keys;
        while (true)
        {
            std::string name;
            std::string tex_name;
            std::vector<std::unique_ptr<preloaded_tex_entry>> retired_textures;
            {
                std::unique_lock<std::mutex> lk(m_preload_mutex);
                m_preload_cv.wait(lk, [this]()
                {
                    return m_preload_stop || !m_retired_ready_textures.empty()
                        || !m_pending_textures.empty() || !m_pending_models.empty();
                });
                if (!m_retired_ready_textures.empty())
                    retired_textures.swap(m_retired_ready_textures);
                if (m_preload_stop)
                    break;
                if (!m_pending_textures.empty())
                {
                    tex_name = std::move(m_pending_textures.front());
                    m_pending_textures.pop_front();
                }
                else if (!m_pending_models.empty())
                {
                    name = std::move(m_pending_models.front());
                    m_pending_models.pop_front();
                }
            }
            retired_textures.clear();

            if (!m_context.initialized || (tex_name.empty() && name.empty()))
                continue;

            if (!tex_name.empty())
            {
                std::string const raw_tkey = vk_render_context::canonical_vfs_dds_key(tex_name);
                try
                {
                    vk_render_context::decoded_vfs_dds decoded;
                    if (m_context.decode_vfs_dds(tex_name, false, decoded))
                    {
                        std::string const tkey = vk_render_context::canonical_vfs_dds_key(decoded.key);
                        bool const is_bump = tkey.ends_with("_bump") || tkey.ends_with("_bump#");
                        if (is_bump)
                            decoded.dds.cached_cutout_alpha = 0;
                        else
                            (void)decoded.dds.has_cutout_alpha();
                        auto tentry = std::make_unique<preloaded_tex_entry>();
                        tentry->dds = std::move(decoded);
                        std::lock_guard<std::mutex> lk(m_preload_mutex);
                        if (m_preload_stop)
                            break;
                        m_ready_textures.try_emplace(tkey, std::move(tentry));
                        m_enqueued_textures.erase(raw_tkey);
                        m_enqueued_textures.erase(tkey);
                    }
                    else
                    {
                        std::lock_guard<std::mutex> lk(m_preload_mutex);
                        if (m_preload_stop)
                            break;
                        m_ready_missing_textures.push_back(raw_tkey);
                        m_enqueued_textures.erase(raw_tkey);
                    }
                }
                catch (...)
                {
                    std::lock_guard<std::mutex> lk(m_preload_mutex);
                    if (!m_preload_stop)
                    {
                        m_ready_missing_textures.push_back(raw_tkey);
                        m_enqueued_textures.erase(raw_tkey);
                    }
                }
                continue;
            }

            try
            {
                auto decoded = m_context.decode_vfs_ogf(name.c_str(), &decoded_tex_keys);
                if (!decoded.valid)
                {
                    std::lock_guard<std::mutex> lk(m_preload_mutex);
                    if (!m_preload_stop)
                        m_ready_failed_models.push_back(std::move(name));
                    continue;
                }
                auto entry = std::make_unique<preloaded_entry>();
                entry->model = std::move(decoded.model);
                std::lock_guard<std::mutex> lk(m_preload_mutex);
                if (m_preload_stop)
                    break;
                for (auto& tex : decoded.textures)
                {
                    std::string const tkey = vk_render_context::canonical_vfs_dds_key(tex.key);
                    auto tentry = std::make_unique<preloaded_tex_entry>();
                    tentry->dds = std::move(tex);
                    m_ready_textures.try_emplace(tkey, std::move(tentry));
                }
                for (auto& mkey : decoded.missing_textures)
                    m_ready_missing_textures.push_back(std::move(mkey));
                if (m_ready_models.try_emplace(name, std::move(entry)).second)
                {
                    m_ready_order.push_back(std::move(name));
                    m_has_ready_models.store(true, std::memory_order_release);
                }
            }
            catch (...)
            {
                std::lock_guard<std::mutex> lk(m_preload_mutex);
                if (!m_preload_stop)
                    m_ready_failed_models.push_back(std::move(name));
            }
        }
    });
}

void vk_game_scene::stop_preload_worker() noexcept
{
    {
        std::lock_guard<std::mutex> lock(m_preload_mutex);
        m_preload_stop = true;
    }
    m_preload_cv.notify_all();
    if (m_preload_thread.joinable())
        m_preload_thread.join();
    std::lock_guard<std::mutex> lock(m_preload_mutex);
    m_preload_stop = false;
    m_has_ready_models.store(false, std::memory_order_release);
    m_pending_models.clear();
    m_pending_textures.clear();
    m_ready_models.clear();
    m_ready_textures.clear();
    m_retired_ready_textures.clear();
    m_ready_missing_textures.clear();
    m_ready_failed_models.clear();
    m_ready_order.clear();
    m_enqueued_models.clear();
    m_enqueued_textures.clear();
}

void vk_game_scene::enqueue_model_preload(char const* name)
{
    if (!name || !*name || !m_context.initialized)
        return;
    std::string key(name);
    bool need_start = false;
    {
        std::lock_guard<std::mutex> lock(m_preload_mutex);
        if (m_preload_stop || !m_enqueued_models.insert(key).second)
            return;
        m_pending_models.push_back(std::move(key));
        need_start = !m_preload_thread.joinable();
    }
    if (need_start)
        start_preload_worker();
    m_preload_cv.notify_one();
}

void vk_game_scene::enqueue_model_preload_priority(char const* name)
{
    if (!name || !*name || !m_context.initialized)
        return;
    std::string key(name);
    bool need_start = false;
    {
        std::lock_guard<std::mutex> lock(m_preload_mutex);
        if (m_preload_stop)
            return;
        if (m_enqueued_models.insert(key).second)
        {
            m_pending_models.push_front(std::move(key));
        }
        else if (auto it = std::find(m_pending_models.begin(), m_pending_models.end(), key);
            it != m_pending_models.end() && it != m_pending_models.begin())
        {
            std::string moved = std::move(*it);
            m_pending_models.erase(it);
            m_pending_models.push_front(std::move(moved));
        }
        need_start = !m_preload_thread.joinable();
    }
    if (need_start)
        start_preload_worker();
    m_preload_cv.notify_one();
}

void vk_game_scene::enqueue_texture_preload(std::string const& raw_name)
{
    if (raw_name.empty() || !m_context.initialized)
        return;
    std::string const tkey = vk_render_context::canonical_vfs_dds_key(raw_name);
    if (tkey.empty())
        return;
    bool need_start = false;
    {
        std::lock_guard<std::mutex> lock(m_preload_mutex);
        if (m_preload_stop)
            return;
        if (m_ready_textures.find(tkey) != m_ready_textures.end())
            return;
        if (!m_enqueued_textures.insert(tkey).second)
            return;
        m_pending_textures.push_back(raw_name);
        need_start = !m_preload_thread.joinable();
    }
    if (need_start)
        start_preload_worker();
    m_preload_cv.notify_one();
}

vk_game_scene::ready_model_status vk_game_scene::step_ready_model_upload(
    std::string const& name, gpu_ogf_model& out_model, bool& did_gpu_work)
{
    if (!m_has_ready_models.load(std::memory_order_acquire))
        return ready_model_status::not_ready;

    ogf_model const* peek_model = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_preload_mutex);
        auto it = m_ready_models.find(name);
        if (it == m_ready_models.end() || !it->second)
            return ready_model_status::not_ready;
        peek_model = &it->second->model;
    }

    auto ensure_tex_step = [&](std::string const& raw_name) -> bool
    {
        if (raw_name.empty())
            return true;
        std::string const tkey = vk_render_context::canonical_vfs_dds_key(raw_name);
        managed_texture cached;
        if (m_context.textures.find_cached(tkey, cached))
            return true;
        if (m_context.is_missing_vfs_dds(tkey))
            return true;
        if (did_gpu_work)
            return false;

        std::unique_ptr<preloaded_tex_entry> ready_tex;
        {
            std::lock_guard<std::mutex> lock(m_preload_mutex);
            if (auto it = m_ready_textures.find(tkey); it != m_ready_textures.end())
            {
                ready_tex = std::move(it->second);
                m_ready_textures.erase(it);
            }
        }
        if (ready_tex)
        {
            auto const ut0 = std::chrono::steady_clock::now();
            u64 tex_bytes = 0;
            for (auto const& mip : ready_tex->dds.dds.mips)
                tex_bytes += mip.size();
            try
            {
                m_context.textures.upload_decoded_dds(
                    ready_tex->dds.key, ready_tex->dds.dds, {}, ready_tex->dds.level_scoped);
                did_gpu_work = true;
            }
            catch (std::exception const& error)
            {
                Msg("! R5: preloaded texture '%s': %s", ready_tex->dds.key.c_str(), error.what());
            }
            auto const ut1 = std::chrono::steady_clock::now();
            record_upload_stat(m_prep_profile, "T", ready_tex->dds.key, tex_bytes,
                std::chrono::duration<double, std::milli>(ut1 - ut0).count());
            {
                std::lock_guard<std::mutex> lock(m_preload_mutex);
                m_retired_ready_textures.push_back(std::move(ready_tex));
            }
            m_preload_cv.notify_one();
            return false;
        }
        enqueue_texture_preload(raw_name);
        return false;
    };

    for (auto const& mesh : peek_model->meshes)
    {
        if (!ensure_tex_step(mesh.texture))
            return ready_model_status::in_progress;
        if (!mesh.texture.empty() && !ensure_tex_step(mesh.texture + "_bump"))
            return ready_model_status::in_progress;
    }

    if (did_gpu_work)
        return ready_model_status::in_progress;

    std::unique_ptr<preloaded_entry> entry;
    {
        std::lock_guard<std::mutex> lock(m_preload_mutex);
        auto it = m_ready_models.find(name);
        if (it == m_ready_models.end())
            return ready_model_status::not_ready;
        entry = std::move(it->second);
        m_ready_models.erase(it);
        if (m_ready_models.empty())
            m_has_ready_models.store(false, std::memory_order_release);
    }
    if (!entry)
        return ready_model_status::not_ready;
    {
        auto const um0 = std::chrono::steady_clock::now();
        u64 const model_bytes = estimate_ogf_bytes(entry->model);
        out_model = m_context.scene.upload_ogf(entry->model);
        auto const um1 = std::chrono::steady_clock::now();
        record_upload_stat(m_prep_profile, "M", name, model_bytes,
            std::chrono::duration<double, std::milli>(um1 - um0).count());
    }
    did_gpu_work = true;
    return ready_model_status::uploaded;
}

gpu_ogf_model vk_game_scene::upload_ogf_with_preloaded_textures(ogf_model const& model)
{
    auto ensure_texture = [&](std::string const& raw_name)
    {
        if (raw_name.empty())
            return;
        std::string const tkey = vk_render_context::canonical_vfs_dds_key(raw_name);
        managed_texture cached;
        if (m_context.textures.find_cached(tkey, cached))
            return;

        std::unique_ptr<preloaded_tex_entry> ready_tex;
        {
            std::lock_guard<std::mutex> lock(m_preload_mutex);
            if (auto it = m_ready_textures.find(tkey); it != m_ready_textures.end())
            {
                ready_tex = std::move(it->second);
                m_ready_textures.erase(it);
            }
        }
        if (ready_tex)
        {
            try
            {
                m_context.textures.upload_decoded_dds(
                    ready_tex->dds.key, ready_tex->dds.dds, {}, ready_tex->dds.level_scoped);
                return;
            }
            catch (std::exception const& error)
            {
                Msg("! R5: preloaded texture '%s': %s", ready_tex->dds.key.c_str(), error.what());
            }
        }
        // Fallback guarantees existing shared textures are never left missing and bound as white.
        m_context.load_vfs_dds(raw_name);
    };

    for (auto const& mesh : model.meshes)
    {
        ensure_texture(mesh.texture);
        if (!mesh.texture.empty())
            ensure_texture(mesh.texture + "_bump");
    }
    return m_context.scene.upload_ogf(model);
}

bool vk_game_scene::try_upload_ready_model(std::string const& name, gpu_ogf_model& out_model)
{
    if (!m_has_ready_models.load(std::memory_order_acquire))
        return false;
    std::unique_ptr<preloaded_entry> entry;
    {
        std::lock_guard<std::mutex> lock(m_preload_mutex);
        auto it = m_ready_models.find(name);
        if (it == m_ready_models.end())
            return false;
        entry = std::move(it->second);
        m_ready_models.erase(it);
        if (m_ready_models.empty())
            m_has_ready_models.store(false, std::memory_order_release);
    }
    if (!entry)
        return false;
    out_model = upload_ogf_with_preloaded_textures(entry->model);
    return true;
}

u32 vk_game_scene::drain_preloaded_models(double budget_ms)
{
    if (!m_context.initialized || !m_has_ready_models.load(std::memory_order_acquire))
        return 0;
    // Speculative background warming runs on every 16th frame (visible models upload immediately on demand).
    if (budget_ms > 0.0 && ((++m_drain_tick) & 15u) != 0u)
        return 0;

    // Drain any missing texture keys discovered by the preload worker so we never re-probe VFS on the main thread.
    {
        std::vector<std::string> missing;
        {
            std::lock_guard<std::mutex> lock(m_preload_mutex);
            if (!m_ready_missing_textures.empty())
                missing.swap(m_ready_missing_textures);
        }
        for (auto const& mk : missing)
            m_context.mark_missing_vfs_dds(mk);
    }

    auto const start = std::chrono::steady_clock::now();
    auto budget_exceeded = [&]() -> bool
    {
        if (budget_ms <= 0.0)
            return false;
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count() >= budget_ms;
    };

    u32 uploaded = 0;
    bool did_gpu_work = false;
    while (!budget_exceeded())
    {
        std::string name;
        ogf_model const* peek_model = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_preload_mutex);
            while (!m_ready_order.empty())
            {
                auto const& front_name = m_ready_order.front();
                if (m_models.find(front_name) != m_models.end())
                {
                    m_ready_models.erase(front_name);
                    m_ready_order.pop_front();
                    continue;
                }
                auto it = m_ready_models.find(front_name);
                if (it == m_ready_models.end() || !it->second)
                {
                    m_ready_order.pop_front();
                    continue;
                }
                name = front_name;
                peek_model = &it->second->model;
                break;
            }
            if (!peek_model)
            {
                if (m_ready_models.empty())
                {
                    m_has_ready_models.store(false, std::memory_order_release);
                    if (m_pending_models.empty())
                        m_ready_textures.clear();
                }
                break;
            }
        }

        // Upload at most 1 preloaded texture per speculative tick so frame time stays flat.
        bool textures_ready = true;
        auto upload_one_tex = [&](std::string const& raw_name) -> bool
        {
            if (raw_name.empty())
                return true;
            std::string const tkey = vk_render_context::canonical_vfs_dds_key(raw_name);
            managed_texture cached;
            if (m_context.textures.find_cached(tkey, cached))
                return true;
            if (m_context.is_missing_vfs_dds(tkey))
                return true;
            if (budget_ms > 0.0 && did_gpu_work)
                return false;

            std::unique_ptr<preloaded_tex_entry> ready_tex;
            {
                std::lock_guard<std::mutex> lock(m_preload_mutex);
                if (auto it = m_ready_textures.find(tkey); it != m_ready_textures.end())
                {
                    ready_tex = std::move(it->second);
                    m_ready_textures.erase(it);
                }
            }
            if (ready_tex)
            {
                auto const ut0 = std::chrono::steady_clock::now();
                u64 tex_bytes = 0;
                for (auto const& mip : ready_tex->dds.dds.mips)
                    tex_bytes += mip.size();
                try
                {
                    m_context.textures.upload_decoded_dds(
                        ready_tex->dds.key, ready_tex->dds.dds, {}, ready_tex->dds.level_scoped);
                    did_gpu_work = true;
                }
                catch (std::exception const& error)
                {
                    Msg("! R5: preloaded texture '%s': %s", ready_tex->dds.key.c_str(), error.what());
                }
                auto const ut1 = std::chrono::steady_clock::now();
                record_upload_stat(m_prep_profile, "T", ready_tex->dds.key, tex_bytes,
                    std::chrono::duration<double, std::milli>(ut1 - ut0).count());
                {
                    std::lock_guard<std::mutex> lock(m_preload_mutex);
                    m_retired_ready_textures.push_back(std::move(ready_tex));
                }
                m_preload_cv.notify_one();
            }
            else if (budget_ms <= 0.0)
            {
                m_context.load_vfs_dds(raw_name);
                did_gpu_work = true;
            }
            return !(budget_ms > 0.0) || !budget_exceeded();
        };

        for (auto const& mesh : peek_model->meshes)
        {
            if (!upload_one_tex(mesh.texture))
            {
                textures_ready = false;
                break;
            }
            if (!mesh.texture.empty() && !upload_one_tex(mesh.texture + "_bump"))
            {
                textures_ready = false;
                break;
            }
        }
        if (!textures_ready)
            break;
        if (budget_ms > 0.0 && did_gpu_work)
            break;

        std::unique_ptr<preloaded_entry> entry;
        {
            std::lock_guard<std::mutex> lock(m_preload_mutex);
            if (!m_ready_order.empty() && m_ready_order.front() == name)
                m_ready_order.pop_front();
            if (auto it = m_ready_models.find(name); it != m_ready_models.end())
            {
                entry = std::move(it->second);
                m_ready_models.erase(it);
            }
            if (m_ready_models.empty())
                m_has_ready_models.store(false, std::memory_order_release);
        }
        if (!entry)
            continue;

        if (m_models.find(name) == m_models.end())
        {
            auto const um0 = std::chrono::steady_clock::now();
            u64 const model_bytes = estimate_ogf_bytes(entry->model);
            try
            {
                m_models.emplace(name, m_context.scene.upload_ogf(entry->model));
                m_newly_uploaded_models.push_back(name);
                ++uploaded;
                did_gpu_work = true;
            }
            catch (std::exception const& error)
            {
                Msg("! R5: preload upload '%s': %s", name.c_str(), error.what());
            }
            auto const um1 = std::chrono::steady_clock::now();
            record_upload_stat(m_prep_profile, "M", name, model_bytes,
                std::chrono::duration<double, std::milli>(um1 - um0).count());
        }
        if (budget_ms > 0.0 && did_gpu_work)
            break;
    }
    return uploaded;
}

vk_game_scene::vk_game_scene(vk_render_context& context) : m_context(context) {}

vk_game_scene::~vk_game_scene()
{
    unload();
}

void vk_game_scene::unload()
{
    stop_preload_worker();
    m_world.clear();
    m_shadow_only.clear();
    m_hud.clear();
    m_cam.clear();
    m_ui3d.clear();
    for (auto& [name, model] : m_models)
        m_context.scene.destroy_ogf(model);
    m_models.clear();
    m_bar_guard_door = nullptr;
    m_context.scene.destroy_level(m_level);
    m_context.clear_terrain_details();
    m_context.textures.evict_level_scoped();
    m_context.clear_missing_vfs_dds();
    m_visible.batches.clear();
    m_cull_bounds.clear();
    m_cull_clusters.clear();
    m_unavailable_textures.clear();
    m_grass_level = {};
    m_grass_window = {};
    m_has_grass = false;
    m_grass_snap_cache.clear();
    m_grass_cells = {};
    m_grass_any_visible = false;
    m_sky0 = {};
    m_sky1 = {};
    if (m_context.initialized)
    {
        m_context.grass.set_models({}, {});
        m_context.wallmarks.clear();
        m_context.shadow_atlas.reset_tiles();
        m_context.taa.invalidate();
    }
    m_shadow_casters.clear();
    m_shadow_casters_far.clear();
    m_shadow_casters_far_dyn.clear();
    if (m_context.initialized && m_sun_far_static_cache != RHI_INVALID_HANDLE)
    {
        m_context.backend.destroy_texture(m_sun_far_static_cache);
        m_sun_far_static_cache = RHI_INVALID_HANDLE;
        m_sun_far_static_cache_size = 0;
    }
    m_sun_grid = {};
    m_sun_far_valid = false;
    m_sun_far_atlas = RHI_INVALID_HANDLE;
    m_sun_far_updated_at = {};
    for (auto& b : m_buckets)
        b.clear();
    m_recorded_cmds.clear();
    m_bone_parallel_tasks.clear();
    m_bone_serial_tasks.clear();
    m_bone_seen.clear();
    m_skin_transpose_tasks.clear();
    m_skin_bone_scratch.clear();
    m_capture_batch_indices.clear();
    m_capture_cull_opaque.clear();
    m_capture_cull_other.clear();
    m_capture_worker_opaque.clear();
    m_capture_worker_other.clear();
    m_capture_grass_window = {};
    m_capture_grass_cells = {};
    std::memset(m_capture_grass_cell_grid, 0, sizeof(m_capture_grass_cell_grid));
    m_capture_skin_cache.clear();
    m_known_uploaded_models.clear();
    m_newly_uploaded_models.clear();
    m_capture_gen += 2u;
    if (m_capture_gen == 0u)
        m_capture_gen = 1u;
}

void vk_game_scene::set_level_details(grass_level_data&& details)
{
    upload_batch_guard batch(m_context.backend);
    m_grass_level = std::move(details);
    std::vector<rhi::rhi_texture_handle> textures;
    textures.reserve(m_grass_level.models.size());
    auto const atlas = texture("build_details", true).handle;
    for (auto const& model : m_grass_level.models)
    {
        auto const material = texture(model.texture.c_str(), true).handle;
        textures.push_back(material != RHI_INVALID_HANDLE ? material : atlas);
    }
    m_context.grass.set_models(m_grass_level.models, textures);
    m_grass_window = {};
    m_capture_grass_window = {};
    m_grass_snap_cache.clear();
    m_has_grass = !m_grass_level.slots.empty() && m_context.grass.model_count() > 0;
}

u32 vk_game_scene::upload_level(level_data const& input, shared_str const& level_name)
{
    unload();
    {
        upload_batch_guard batch(m_context.backend);
        std::unordered_set<std::string> seen_bumps;
        std::vector<terrain_detail_textures> details(input.shaders.size());
        for (size_t id = 0; id < input.shaders.size(); ++id)
        {
            auto const& shader = input.shaders[id];
            texture(shader.texture.c_str(), true);
            if (!shader.texture.empty() && seen_bumps.insert(shader.texture).second)
                texture((shader.texture + "_bump").c_str(), true);
            texture(shader.lmap1.c_str(), true);
            texture(shader.lmap2.c_str(), true);
            if ((vk_scene_renderer::is_terrain_material(shader.shader, shader.texture) || !shader.terrain_details[0].empty()) &&
                texture((shader.texture + "_mask").c_str(), true).handle != RHI_INVALID_HANDLE)
                details[id] = m_context.load_terrain_details(shader.terrain_details);
        }
        m_level = m_context.scene.upload_level(input, {}, details);

        // Cache the variant for bar_dolg_guard_door0000 before the worker
        // starts. The same OGF is also used by two green doors on Cordon.
        managed_texture gate;
        if (level_name == "l05_bar" && m_context.textures.find_cached("prop\\prop_door7", gate))
        {
            constexpr char door[] = "dynamics\\door\\door_old_wood_120x240_01";
            ogf_model model;
            if (vk_render_context::read_vfs_ogf(door, model) && match_bar_guard_door(model))
            {
                auto gpu = upload_ogf_with_preloaded_textures(model);
                if (!gpu.submeshes.empty())
                {
                    m_models.emplace(door, std::move(gpu));
                    m_enqueued_models.insert(door);
                    m_known_uploaded_models.insert(door);
                    m_bar_guard_door = door;
                }
            }
        }
    }
    if (m_level.batches.empty())
        throw std::runtime_error("the level has no Vulkan geometry batches");
    m_context.backend.warm_streaming_pools();
    {
        float min_x = 1e30f, max_x = -1e30f, min_z = 1e30f, max_z = -1e30f;
        for (auto const& b : m_level.batches)
        {
            if (b.bbox_min[0] <= b.bbox_max[0] && b.bbox_min[1] <= b.bbox_max[1] && b.bbox_min[2] <= b.bbox_max[2])
            {
                float const cx = 0.5f * (b.bbox_min[0] + b.bbox_max[0]);
                float const cz = 0.5f * (b.bbox_min[2] + b.bbox_max[2]);
                min_x = std::min(min_x, cx);
                max_x = std::max(max_x, cx);
                min_z = std::min(min_z, cz);
                max_z = std::max(max_z, cz);
            }
        }
        float const inv_x = (max_x > min_x) ? (1023.0f / (max_x - min_x)) : 0.0f;
        float const inv_z = (max_z > min_z) ? (1023.0f / (max_z - min_z)) : 0.0f;
        auto split10 = [](u32 v) noexcept -> u32
        {
            v = (v | (v << 16)) & 0x030000ffu;
            v = (v | (v << 8)) & 0x0300f00fu;
            v = (v | (v << 4)) & 0x030c30c3u;
            v = (v | (v << 2)) & 0x09249249u;
            return v;
        };
        std::vector<std::pair<u32, u32>> order;
        order.reserve(m_level.batches.size());
        for (u32 i = 0; i < u32(m_level.batches.size()); ++i)
        {
            auto const& b = m_level.batches[i];
            bool const valid = (b.bbox_min[0] <= b.bbox_max[0]
                && b.bbox_min[1] <= b.bbox_max[1]
                && b.bbox_min[2] <= b.bbox_max[2]);
            u32 key = 0xffffffffu;
            if (valid)
            {
                float const cx = 0.5f * (b.bbox_min[0] + b.bbox_max[0]);
                float const cz = 0.5f * (b.bbox_min[2] + b.bbox_max[2]);
                u32 const qx = static_cast<u32>(std::clamp((cx - min_x) * inv_x, 0.0f, 1023.0f));
                u32 const qz = static_cast<u32>(std::clamp((cz - min_z) * inv_z, 0.0f, 1023.0f));
                key = split10(qx) | (split10(qz) << 1);
            }
            order.push_back({key, i});
        }
        std::sort(order.begin(), order.end(), [](auto const& a, auto const& b) { return a.first < b.first; });
        m_cull_bounds.resize(m_level.batches.size());
        for (size_t i = 0; i < order.size(); ++i)
        {
            u32 const orig_idx = order[i].second;
            auto const& b = m_level.batches[orig_idx];
            auto& cb = m_cull_bounds[i];
            cb.bounds[0] = b.bbox_min[0]; cb.bounds[1] = b.bbox_min[1]; cb.bounds[2] = b.bbox_min[2];
            cb.bounds[3] = b.bbox_max[0]; cb.bounds[4] = b.bbox_max[1]; cb.bounds[5] = b.bbox_max[2];
            cb.cx = 0.5f * (b.bbox_min[0] + b.bbox_max[0]);
            cb.cy = 0.5f * (b.bbox_min[1] + b.bbox_max[1]);
            cb.cz = 0.5f * (b.bbox_min[2] + b.bbox_max[2]);
            cb.batch_idx = orig_idx;
            bool const valid = (b.bbox_min[0] <= b.bbox_max[0]
                && b.bbox_min[1] <= b.bbox_max[1]
                && b.bbox_min[2] <= b.bbox_max[2]);
            cb.valid_aabb = valid ? 1u : 0u;
            if (valid)
            {
                float const ex = b.bbox_max[0] - b.bbox_min[0];
                float const ey = b.bbox_max[1] - b.bbox_min[1];
                float const ez = b.bbox_max[2] - b.bbox_min[2];
                cb.diag = std::sqrt(ex * ex + ey * ey + ez * ez);
            }
            else
            {
                cb.diag = 0.0f;
            }
            cb.is_opaque_non_decal = (b.pass == scene_material_pass::opaque && b.decal_bias_mode == 0) ? 1u : 0u;
        }
    }
    m_cull_clusters.clear();
    constexpr u32 k_cluster_size = 32u;
    for (u32 start = 0; start < u32(m_cull_bounds.size()); start += k_cluster_size)
    {
        u32 const cnt = std::min(k_cluster_size, u32(m_cull_bounds.size()) - start);
        level_cull_cluster cl = {};
        cl.start = start;
        cl.count = cnt;
        cl.valid_aabb = 1u;
        cl.bounds[0] = cl.bounds[1] = cl.bounds[2] = 1e30f;
        cl.bounds[3] = cl.bounds[4] = cl.bounds[5] = -1e30f;
        for (u32 j = 0; j < cnt; ++j)
        {
            auto const& cb = m_cull_bounds[start + j];
            if (!cb.valid_aabb)
            {
                cl.valid_aabb = 0u;
                break;
            }
            for (int k = 0; k < 3; ++k)
            {
                cl.bounds[k] = std::min(cl.bounds[k], cb.bounds[k]);
                cl.bounds[3 + k] = std::max(cl.bounds[3 + k], cb.bounds[3 + k]);
            }
        }
        m_cull_clusters.push_back(cl);
    }
    start_preload_worker();
    return u32(m_level.batches.size());
}

void vk_game_scene::clear_submissions()
{
    m_world.submissions.clear();
    m_shadow_only.submissions.clear();
    m_hud.submissions.clear();
    m_cam.submissions.clear();
}

void vk_game_scene::clear_shadow_submissions()
{
    m_shadow_only.submissions.clear();
}

void vk_game_scene::submit(IRenderVisual& visual, Fmatrix const& world, float hemi_factor, float sun_factor,
    float const* hemi_cube, IRenderable const* owner, float sky_bounce)
{
    submission s{&visual, world, hemi_factor, sun_factor};
    s.owner = owner;
    s.sky_bounce = sky_bounce;
    if (hemi_cube)
    {
        s.has_hemi_cube = true;
        std::copy_n(hemi_cube, 6, s.hemi_cube);
        // The exterior jambs average 49/255 in lmap#12_2. Match only
        // world +Z so the opening leaf still turns into the room's shade.
        if (*m_bar_guard_door && visual.getDebugName() == m_bar_guard_door)
            s.hemi_cube[4] = 49.f / 255.f;
    }
    m_world.submissions.push_back(s);
}

void vk_game_scene::submit_shadow_caster(IRenderVisual& visual, Fmatrix const& world, IRenderable const* owner)
{
    submission s{&visual, world};
    s.owner = owner;
    m_shadow_only.submissions.push_back(s);
}

void vk_game_scene::submit_hud(IRenderVisual& visual, Fmatrix const& world, bool cam_attached, float hemi_factor,
    float sun_factor, float const* hemi_cube, float sky_bounce)
{
    submission s{&visual, world, hemi_factor, sun_factor};
    s.sky_bounce = sky_bounce;
    if (hemi_cube)
    {
        s.has_hemi_cube = true;
        std::copy_n(hemi_cube, 6, s.hemi_cube);
    }
    (cam_attached ? m_cam : m_hud).submissions.push_back(s);
}

void vk_game_scene::submit_ui3d(IRenderVisual& visual, Fmatrix const& world)
{
    m_ui3d.submissions.push_back({&visual, world});
}

void vk_game_scene::clear_ui3d_submissions()
{
    m_ui3d.submissions.clear();
}

vk_game_scene::frame_counts vk_game_scene::counts() const
{
    auto const animated = std::count_if(m_world.poses.begin(), m_world.poses.end(), [](IKinematics const* pose)
    {
        return pose != nullptr;
    });
    return {u32(m_visible.batches.size()), u32(m_world.instances.size()), u32(animated),
        m_has_grass ? m_context.grass.instance_count() : 0u};
}

level_data vk_game_scene::read_level(IReader& reader)
{
    auto const original_position = reader.tell();
    reader.seek(0);
    auto const* data = static_cast<u8 const*>(reader.pointer());
    reader.seek(original_position);

    level_data parsed;
    if (!parse_level_file_bytes(data, reader.length(), parsed))
        throw std::runtime_error("could not read the level layout");
    level_reader geometry(FS.r_open("$level$", "level.geom"));
    if (!geometry || !parse_level_geom_bytes(static_cast<u8 const*>(geometry->pointer()), geometry->length(), parsed.geom))
        throw std::runtime_error("could not read level.geom");
    for (auto& shader : parsed.shaders)
        if (vk_scene_renderer::is_terrain_material(shader.shader, shader.texture))
            shader.terrain_detail_scale = terrain_detail_scale(shader.texture);
    return parsed;
}

managed_texture vk_game_scene::load_texture(char const* name, bool local)
{
    return texture(name, local);
}

managed_texture vk_game_scene::texture(char const* name, bool local)
{
    if (!name || !*name || m_unavailable_textures.contains(name))
        return {};
    try
    {
        auto result = m_context.load_vfs_dds(name, local);
        if (result.handle != RHI_INVALID_HANDLE)
            return result;
    }
    catch (std::exception const& error)
    {
        Msg("! R5: texture '%s': %s", name, error.what());
    }
    m_unavailable_textures.insert(name);
    return {};
}

void vk_game_scene::cull_level_into(CFrustum const& frustum, occ_visible_fn const& occ_visible, float const* cam_pos,
    int opt_static,
    std::vector<std::pair<float, u32>>& opaque_indices,
    std::vector<u32>& other_indices,
    std::vector<std::vector<std::pair<float, u32>>>& worker_opaque,
    std::vector<std::vector<u32>>& worker_other,
    std::vector<u32>& out_batch_indices)
{
    out_batch_indices.clear();
    opaque_indices.clear();
    other_indices.clear();
    float const opt_ratio = opt_static > 0 ? (0.008f * static_cast<float>(opt_static)) : 0.0f;
    float const opt_ratio_sq = opt_ratio * opt_ratio;
    auto const base_mask = frustum.getMask();
    bool const have_cam = (cam_pos != nullptr);
    float const cam_x = have_cam ? cam_pos[0] : 0.0f;
    float const cam_y = have_cam ? cam_pos[1] : 0.0f;
    float const cam_z = have_cam ? cam_pos[2] : 0.0f;

    auto cull_cluster = [&](size_t cl_idx,
        std::vector<std::pair<float, u32>>& out_opaque,
        std::vector<u32>& out_other)
    {
        auto const& cl = m_cull_clusters[cl_idx];
        bool fully_inside = false;
        if (cl.valid_aabb)
        {
            auto cl_mask = base_mask;
            EFC_Visible const cl_vis = frustum.testAABB(cl.bounds, cl_mask);
            if (cl_vis == fcvNone)
                return;
            if (occ_visible)
            {
                bool test_cl_hom = true;
                if (have_cam)
                {
                    float d2 = 0.0f;
                    if (cam_x < cl.bounds[0]) { float const d = cl.bounds[0] - cam_x; d2 += d * d; }
                    else if (cam_x > cl.bounds[3]) { float const d = cam_x - cl.bounds[3]; d2 += d * d; }
                    if (cam_y < cl.bounds[1]) { float const d = cl.bounds[1] - cam_y; d2 += d * d; }
                    else if (cam_y > cl.bounds[4]) { float const d = cam_y - cl.bounds[4]; d2 += d * d; }
                    if (cam_z < cl.bounds[2]) { float const d = cl.bounds[2] - cam_z; d2 += d * d; }
                    else if (cam_z > cl.bounds[5]) { float const d = cam_z - cl.bounds[5]; d2 += d * d; }
                    if (d2 < 36.0f)
                        test_cl_hom = false;
                }
                if (test_cl_hom && !occ_visible(cl.bounds, cl.bounds + 3))
                    return;
            }
            fully_inside = (cl_vis == fcvFully);
        }

        u32 const end_idx = cl.start + cl.count;
        for (u32 i = cl.start; i < end_idx; ++i)
        {
            auto const& cb = m_cull_bounds[i];
            if (!fully_inside)
            {
                auto mask = base_mask;
                if (frustum.testAABB(cb.bounds, mask) == fcvNone)
                    continue;
            }
            if (opt_ratio > 0.0f && have_cam && cb.valid_aabb && cb.diag < 8.0f)
            {
                float const dx = cb.cx - cam_x;
                float const dy = cb.cy - cam_y;
                float const dz = cb.cz - cam_z;
                float const d2 = dx * dx + dy * dy + dz * dz;
                if (d2 > 1225.0f && (cb.diag * cb.diag) < opt_ratio_sq * d2)
                    continue;
            }
            if (occ_visible && cb.valid_aabb)
            {
                bool test_hom = true;
                if (have_cam)
                {
                    float d2 = 0.0f;
                    if (cam_x < cb.bounds[0]) { float const d = cb.bounds[0] - cam_x; d2 += d * d; }
                    else if (cam_x > cb.bounds[3]) { float const d = cam_x - cb.bounds[3]; d2 += d * d; }
                    if (cam_y < cb.bounds[1]) { float const d = cb.bounds[1] - cam_y; d2 += d * d; }
                    else if (cam_y > cb.bounds[4]) { float const d = cam_y - cb.bounds[4]; d2 += d * d; }
                    if (cam_z < cb.bounds[2]) { float const d = cb.bounds[2] - cam_z; d2 += d * d; }
                    else if (cam_z > cb.bounds[5]) { float const d = cam_z - cb.bounds[5]; d2 += d * d; }
                    if (d2 < 36.0f)
                        test_hom = false;
                }
                if (test_hom && !occ_visible(cb.bounds, cb.bounds + 3))
                    continue;
            }
            if (cb.is_opaque_non_decal)
            {
                float d2 = 0.0f;
                if (have_cam)
                {
                    float const dx = cb.cx - cam_x;
                    float const dy = cb.cy - cam_y;
                    float const dz = cb.cz - cam_z;
                    d2 = dx * dx + dy * dy + dz * dz;
                }
                out_opaque.emplace_back(d2, cb.batch_idx);
            }
            else
            {
                out_other.push_back(cb.batch_idx);
            }
        }
    };

    size_t const cluster_count = m_cull_clusters.size();
    u32 const worker_count = m_context.secondary_recorder.is_initialized()
        ? m_context.secondary_recorder.worker_count()
        : 1u;
    if (worker_count > 1u && cluster_count >= 16u)
    {
        if (worker_opaque.size() < worker_count)
        {
            worker_opaque.resize(worker_count);
            worker_other.resize(worker_count);
        }
        for (u32 w = 0; w < worker_count; ++w)
        {
            worker_opaque[w].clear();
            worker_other[w].clear();
        }
        m_context.secondary_recorder.dispatch_parallel_tasks(
            cluster_count,
            [&](size_t cl_idx, u32 worker_idx)
            {
                cull_cluster(cl_idx, worker_opaque[worker_idx], worker_other[worker_idx]);
            },
            4u);
        size_t total_opaque = 0, total_other = 0;
        for (u32 w = 0; w < worker_count; ++w)
        {
            total_opaque += worker_opaque[w].size();
            total_other += worker_other[w].size();
        }
        opaque_indices.reserve(total_opaque);
        other_indices.reserve(total_other);
        for (u32 w = 0; w < worker_count; ++w)
        {
            auto const& wo = worker_opaque[w];
            opaque_indices.insert(opaque_indices.end(), wo.begin(), wo.end());
            auto const& wt = worker_other[w];
            other_indices.insert(other_indices.end(), wt.begin(), wt.end());
        }
    }
    else
    {
        for (size_t cl_idx = 0; cl_idx < cluster_count; ++cl_idx)
            cull_cluster(cl_idx, opaque_indices, other_indices);
    }

    if (have_cam && opaque_indices.size() > 1)
    {
        std::sort(opaque_indices.begin(), opaque_indices.end(),
            [](std::pair<float, u32> const& a, std::pair<float, u32> const& b) noexcept
            {
                if (a.first != b.first)
                    return a.first < b.first;
                return a.second < b.second;
            });
    }
    else if (opaque_indices.size() > 1)
    {
        std::sort(opaque_indices.begin(), opaque_indices.end(),
            [](std::pair<float, u32> const& a, std::pair<float, u32> const& b) noexcept
            {
                return a.second < b.second;
            });
    }

    if (other_indices.size() > 1)
        std::sort(other_indices.begin(), other_indices.end());

    out_batch_indices.reserve(opaque_indices.size() + other_indices.size());
    for (auto const& [d2, idx] : opaque_indices)
        out_batch_indices.push_back(idx);
    for (u32 idx : other_indices)
        out_batch_indices.push_back(idx);
}

void vk_game_scene::cull_level(CFrustum const& frustum, occ_visible_fn const& occ_visible, float const* cam_pos)
{
    m_visible.batches.clear();
    cull_level_into(frustum, occ_visible, cam_pos, m_opt_static,
        m_cull_opaque_indices, m_cull_other_indices,
        m_cull_worker_opaque, m_cull_worker_other, m_capture_batch_indices);
    m_visible.batches.reserve(m_capture_batch_indices.size());
    for (u32 idx : m_capture_batch_indices)
        m_visible.batches.push_back(m_level.batches[idx]);
}

bool vk_game_scene::begin_frame(scene_camera const& camera, scene_lighting const& lighting,
    CFrustum const& frustum, char const* sky0_name, char const* sky1_name)
{
    cull_level(frustum);
    m_world.update(m_context, m_models);
    if (!m_context.begin_frame())
        return false;
    auto& backend = m_context.backend;
    backend.end_render_pass();
    m_world.prepare_skinning(m_context);
    backend.begin_presentation_pass();
    m_context.scene.render_direct(camera, lighting, texture(sky0_name), texture(sky1_name),
        &m_visible, m_world.instances);
    return true;
}

float vk_game_scene::compute_grass_window_instances(
    float const cam_pos[3],
    grass_snap_fn const& snap_y,
    float spacing,
    float height_scale,
    float clamped_radius,
    std::array<grass_cell_bound, 256>& out_cells,
    float (&out_cell_grid)[4],
    std::vector<grass_instance_desc>& out_active)
{
    out_cells = {};
    out_cell_grid[0] = out_cell_grid[1] = out_cell_grid[2] = out_cell_grid[3] = 0.0f;
    out_active.clear();
    if (clamped_radius <= 0.0f)
        return 0.0f;

    float coverage = clamped_radius + grass_window::max_travel;
    float const radius_sq = coverage * coverage;
    float const slot_radius_sq = (coverage + 2.0f) * (coverage + 2.0f);
    size_t const max_active = (clamped_radius > 90.0f) ? 49152u : 24576u;
    bool grass_capped = false;
    struct candidate
    {
        float distance_sq;
        float y_height;
        grass_instance_desc instance;
    };
    std::vector<candidate> candidates;
    candidates.reserve(max_active);
    auto const keep_nearest = [&]()
    {
        if (candidates.size() <= max_active)
            return;
        grass_capped = true;
        std::nth_element(candidates.begin(), candidates.begin() + max_active, candidates.end(),
            [](candidate const& left, candidate const& right) { return left.distance_sq < right.distance_sq; });
        candidates.resize(max_active);
    };
    if (m_context.secondary_recorder.is_initialized()
        && m_context.secondary_recorder.worker_count() > 1
        && m_grass_level.slots.size() >= 256)
    {
        constexpr size_t k_chunk_slots = 128;
        size_t const slot_count = m_grass_level.slots.size();
        size_t const chunk_count = (slot_count + k_chunk_slots - 1) / k_chunk_slots;
        std::vector<std::vector<candidate>> chunk_candidates(chunk_count);
        m_context.secondary_recorder.dispatch_parallel_tasks(chunk_count, [&](size_t chunk_idx, u32)
        {
            size_t const begin = chunk_idx * k_chunk_slots;
            size_t const end = std::min(begin + k_chunk_slots, slot_count);
            auto& local = chunk_candidates[chunk_idx];
            std::vector<grass_instance_desc> scatter;
            for (size_t s = begin; s < end; ++s)
            {
                auto const& slot = m_grass_level.slots[s];
                float const sx = float(slot.x) * 2.0f + 1.0f - cam_pos[0];
                float const sz = float(slot.z) * 2.0f + 1.0f - cam_pos[2];
                if (sx * sx + sz * sz > slot_radius_sq
                    || slot.y_base > cam_pos[1] + 52.0f || slot.y_base + slot.y_height < cam_pos[1] - 52.0f)
                    continue;
                scatter.clear();
                scatter_grass_slot(slot, m_grass_level.models, spacing, height_scale, scatter);
                for (auto const& instance : scatter)
                {
                    float const ix = instance.pos_scale[0] - cam_pos[0];
                    float const iz = instance.pos_scale[2] - cam_pos[2];
                    float const distance = ix * ix + iz * iz;
                    if (distance <= radius_sq)
                        local.push_back({distance, slot.y_height, instance});
                }
            }
        });
        for (auto& local : chunk_candidates)
        {
            if (local.empty())
                continue;
            candidates.insert(candidates.end(),
                std::make_move_iterator(local.begin()), std::make_move_iterator(local.end()));
            if (candidates.size() >= 2 * max_active)
                keep_nearest();
        }
    }
    else
    {
        std::vector<grass_instance_desc> scatter;
        for (auto const& slot : m_grass_level.slots)
        {
            float const sx = float(slot.x) * 2.0f + 1.0f - cam_pos[0];
            float const sz = float(slot.z) * 2.0f + 1.0f - cam_pos[2];
            if (sx * sx + sz * sz > slot_radius_sq
                || slot.y_base > cam_pos[1] + 52.0f || slot.y_base + slot.y_height < cam_pos[1] - 52.0f)
                continue;
            scatter.clear();
            scatter_grass_slot(slot, m_grass_level.models, spacing, height_scale, scatter);
            for (auto const& instance : scatter)
            {
                float const ix = instance.pos_scale[0] - cam_pos[0];
                float const iz = instance.pos_scale[2] - cam_pos[2];
                float const distance = ix * ix + iz * iz;
                if (distance <= radius_sq)
                    candidates.push_back({distance, slot.y_height, instance});
            }
            if (candidates.size() >= 2 * max_active)
                keep_nearest();
        }
    }
    keep_nearest();
    if (grass_capped && !candidates.empty())
    {
        float max_d2 = 0.0f;
        for (auto const& c : candidates)
            max_d2 = std::max(max_d2, c.distance_sq);
        coverage = std::sqrt(max_d2);
    }

    out_active.reserve(candidates.size());
    if (snap_y && m_grass_snap_cache.size() != k_grass_snap_cache_size)
        m_grass_snap_cache.assign(k_grass_snap_cache_size, {});

    auto make_snap_key = [](float x, float z, float y_base, float y_height,
        int32_t& qx, int32_t& qz, int32_t& qy, int32_t& qh) -> size_t
    {
        qx = static_cast<int32_t>(std::lround(x * 16.0f));
        qz = static_cast<int32_t>(std::lround(z * 16.0f));
        qy = static_cast<int32_t>(std::lround(y_base * 16.0f));
        qh = static_cast<int32_t>(std::lround(y_height * 16.0f));
        u64 h = (static_cast<u64>(static_cast<u32>(qx)) * 0x9e3779b185ebca87ull)
              ^ (static_cast<u64>(static_cast<u32>(qz)) * 0xc2b2ae3d27d4eb4full)
              ^ (static_cast<u64>(static_cast<u32>(qy)) * 0x165667b19e3779f9ull)
              ^ (static_cast<u64>(static_cast<u32>(qh)) * 0x85ebca77c2b2ae63ull);
        h ^= h >> 33;
        return static_cast<size_t>(h & (k_grass_snap_cache_size - 1u));
    };

    if (snap_y && m_context.secondary_recorder.is_initialized()
        && m_context.secondary_recorder.worker_count() > 1
        && candidates.size() >= 512)
    {
        constexpr size_t k_snap_chunk = 256;
        size_t const total = candidates.size();
        size_t const chunks = (total + k_snap_chunk - 1) / k_snap_chunk;
        struct snap_miss_write
        {
            size_t slot;
            grass_snap_cache_entry entry;
        };
        std::vector<std::vector<grass_instance_desc>> chunk_active(chunks);
        std::vector<std::vector<snap_miss_write>> chunk_misses(chunks);
        auto const* cache = m_grass_snap_cache.data();
        m_context.secondary_recorder.dispatch_parallel_tasks(chunks, [&](size_t chunk_idx, u32)
        {
            size_t const begin = chunk_idx * k_snap_chunk;
            size_t const end = std::min(begin + k_snap_chunk, total);
            auto& local = chunk_active[chunk_idx];
            auto& misses = chunk_misses[chunk_idx];
            local.reserve(end - begin);
            for (size_t i = begin; i < end; ++i)
            {
                auto instance = candidates[i].instance;
                int32_t qx = 0, qz = 0, qy = 0, qh = 0;
                size_t const slot = make_snap_key(instance.pos_scale[0], instance.pos_scale[2],
                    instance.pos_scale[1], candidates[i].y_height, qx, qz, qy, qh);
                auto const& ce = cache[slot];
                if (ce.state != 0 && ce.qx == qx && ce.qz == qz && ce.qy == qy && ce.qh == qh)
                {
                    if (ce.state == 1)
                    {
                        instance.pos_scale[1] = ce.snapped_y;
                        local.push_back(instance);
                    }
                    continue;
                }
                float snapped_y = instance.pos_scale[1];
                bool const hit = snap_y(instance.pos_scale[0], instance.pos_scale[2], instance.pos_scale[1],
                    candidates[i].y_height, snapped_y);
                misses.push_back({slot, {qx, qz, qy, qh, snapped_y, static_cast<u8>(hit ? 1 : 2)}});
                if (hit)
                {
                    instance.pos_scale[1] = snapped_y;
                    local.push_back(instance);
                }
            }
        });
        for (size_t c = 0; c < chunks; ++c)
        {
            for (auto const& m : chunk_misses[c])
                m_grass_snap_cache[m.slot] = m.entry;
            auto& local = chunk_active[c];
            if (!local.empty())
                out_active.insert(out_active.end(), local.begin(), local.end());
        }
    }
    else
    {
        for (auto& candidate : candidates)
        {
            auto& instance = candidate.instance;
            if (snap_y)
            {
                int32_t qx = 0, qz = 0, qy = 0, qh = 0;
                size_t const slot = make_snap_key(instance.pos_scale[0], instance.pos_scale[2],
                    instance.pos_scale[1], candidate.y_height, qx, qz, qy, qh);
                auto& ce = m_grass_snap_cache[slot];
                if (ce.state != 0 && ce.qx == qx && ce.qz == qz && ce.qy == qy && ce.qh == qh)
                {
                    if (ce.state == 1)
                    {
                        instance.pos_scale[1] = ce.snapped_y;
                        out_active.push_back(instance);
                    }
                    continue;
                }
                float snapped_y = instance.pos_scale[1];
                bool const hit = snap_y(instance.pos_scale[0], instance.pos_scale[2], instance.pos_scale[1],
                    candidate.y_height, snapped_y);
                ce = {qx, qz, qy, qh, snapped_y, static_cast<u8>(hit ? 1 : 2)};
                if (!hit)
                    continue;
                instance.pos_scale[1] = snapped_y;
            }
            out_active.push_back(instance);
        }
    }

    if (!out_active.empty())
    {
        float min_x = 1e30f, min_z = 1e30f, max_x = -1e30f, max_z = -1e30f;
        for (auto const& inst : out_active)
        {
            min_x = std::min(min_x, inst.pos_scale[0]);
            max_x = std::max(max_x, inst.pos_scale[0]);
            min_z = std::min(min_z, inst.pos_scale[2]);
            max_z = std::max(max_z, inst.pos_scale[2]);
        }
        float const inv_span_x = (max_x > min_x + 1e-3f) ? (16.0f / (max_x - min_x)) : 0.0f;
        float const inv_span_z = (max_z > min_z + 1e-3f) ? (16.0f / (max_z - min_z)) : 0.0f;
        out_cell_grid[0] = min_x;
        out_cell_grid[1] = min_z;
        out_cell_grid[2] = inv_span_x;
        out_cell_grid[3] = inv_span_z;
        for (auto const& inst : out_active)
        {
            u32 const cx = std::min<u32>(15u, static_cast<u32>(std::max(0.0f, (inst.pos_scale[0] - min_x) * inv_span_x)));
            u32 const cz = std::min<u32>(15u, static_cast<u32>(std::max(0.0f, (inst.pos_scale[2] - min_z) * inv_span_z)));
            auto& cell = out_cells[cz * 16u + cx];
            float const x = inst.pos_scale[0];
            float const y = inst.pos_scale[1];
            float const z = inst.pos_scale[2];
            float const pad = 1.5f + std::max(inst.pos_scale[3], 1.0f);
            if (!cell.valid)
            {
                cell.valid = true;
                cell.bounds[0] = x - pad; cell.bounds[1] = y - 0.5f; cell.bounds[2] = z - pad;
                cell.bounds[3] = x + pad; cell.bounds[4] = y + pad;  cell.bounds[5] = z + pad;
            }
            else
            {
                cell.bounds[0] = std::min(cell.bounds[0], x - pad);
                cell.bounds[1] = std::min(cell.bounds[1], y - 0.5f);
                cell.bounds[2] = std::min(cell.bounds[2], z - pad);
                cell.bounds[3] = std::max(cell.bounds[3], x + pad);
                cell.bounds[4] = std::max(cell.bounds[4], y + pad);
                cell.bounds[5] = std::max(cell.bounds[5], z + pad);
            }
        }
    }
    return coverage;
}

void vk_game_scene::update_grass_window(float const cam_pos[3], grass_snap_fn const& snap_y,
    float spacing, float height_scale, float radius)
{
    if (!m_has_grass)
        return;
    m_grass_window.update(cam_pos, spacing, height_scale, radius, [&](float clamped_radius)
    {
        std::vector<grass_instance_desc> active;
        float const coverage = compute_grass_window_instances(cam_pos, snap_y, spacing, height_scale,
            clamped_radius, m_grass_cells, m_grass_cell_grid, active);
        m_context.grass.upload_instances(active);
        return coverage;
    });
}

u32 vk_game_scene::compute_visible_grass_cells(
    CFrustum const& frustum,
    occ_visible_fn const& occ_visible,
    float const cam_pos[3],
    std::array<grass_cell_bound, 256> const& cells,
    u32 (&out_mask)[8]) const
{
    std::memset(out_mask, 0, sizeof(out_mask));
    u32 visible_count = 0;
    auto const base_mask = frustum.getMask();
    for (u32 ci = 0; ci < 256u; ++ci)
    {
        auto const& cell = cells[ci];
        if (!cell.valid)
            continue;
        auto mask = base_mask;
        if (frustum.testAABB(cell.bounds, mask) == fcvNone)
            continue;
        if (occ_visible)
        {
            float d2 = 0.0f;
            if (cam_pos[0] < cell.bounds[0]) { float const d = cell.bounds[0] - cam_pos[0]; d2 += d * d; }
            else if (cam_pos[0] > cell.bounds[3]) { float const d = cam_pos[0] - cell.bounds[3]; d2 += d * d; }
            if (cam_pos[1] < cell.bounds[1]) { float const d = cell.bounds[1] - cam_pos[1]; d2 += d * d; }
            else if (cam_pos[1] > cell.bounds[4]) { float const d = cam_pos[1] - cell.bounds[4]; d2 += d * d; }
            if (cam_pos[2] < cell.bounds[2]) { float const d = cell.bounds[2] - cam_pos[2]; d2 += d * d; }
            else if (cam_pos[2] > cell.bounds[5]) { float const d = cam_pos[2] - cell.bounds[5]; d2 += d * d; }
            if (d2 >= 256.0f && !occ_visible(cell.bounds, cell.bounds + 3))
                continue;
        }
        out_mask[ci >> 5] |= (1u << (ci & 31u));
        ++visible_count;
    }
    return visible_count;
}

void vk_game_scene::prepare_frame(CFrustum const& frustum, char const* sky0_name, char const* sky1_name,
    float const cam_pos[3], float time_sec, float wind_strength, grass_snap_fn const& snap_y,
    float grass_spacing, float grass_height,
    char const* env0_name, char const* env1_name,
    char const* clouds0_name, char const* clouds1_name,
    occ_visible_fn const& occ_visible,
    float const* grass_view_proj,
    float grass_radius)
{
    if (!m_context.initialized || !m_context.in_frame)
        return;

    using clock = std::chrono::steady_clock;
    m_prep_profile.upload_tag[0] = '\0';
    m_prep_profile.upload_kb = 0;
    m_prep_profile.upload_ms = 0.0;
    auto const ms = [](clock::time_point a, clock::time_point b) -> double
    {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    auto const t0 = clock::now();

    cull_level(frustum, occ_visible, cam_pos);
    auto& backend = m_context.backend;
    backend.end_render_pass();

    auto const t1 = clock::now();

    m_sky0 = texture(sky0_name);
    m_sky1 = texture(sky1_name);
    m_env0 = (env0_name && *env0_name) ? texture(env0_name) : m_sky0;
    m_env1 = (env1_name && *env1_name) ? texture(env1_name) : m_sky1;
    m_clouds0 = (clouds0_name && *clouds0_name) ? texture(clouds0_name) : managed_texture{};
    m_clouds1 = (clouds1_name && *clouds1_name) ? texture(clouds1_name) : managed_texture{};
    auto const t1_sky = clock::now();

    {
        std::vector<std::string> failed_models;
        std::vector<std::string> missing_textures;
        {
            std::lock_guard<std::mutex> lock(m_preload_mutex);
            if (!m_ready_failed_models.empty())
                failed_models.swap(m_ready_failed_models);
            if (!m_ready_missing_textures.empty())
                missing_textures.swap(m_ready_missing_textures);
        }
        for (auto const& fn : failed_models)
            m_models.try_emplace(fn);
        for (auto const& mk : missing_textures)
            m_context.mark_missing_vfs_dds(mk);
    }

    auto const resolver = [this](std::string const& model_name, gpu_ogf_model& out_model)
    {
        return try_upload_ready_model(model_name, out_model);
    };
    bool did_gpu_work = false;
    auto const step_async = [this, &did_gpu_work](std::string const& model_name, gpu_ogf_model& out_model) -> int
    {
        return static_cast<int>(step_ready_model_upload(model_name, out_model, did_gpu_work));
    };
    auto const async_req = [this](std::string const& model_name)
    {
        enqueue_model_preload_priority(model_name.c_str());
    };
    m_world.update(m_context, m_models, {}, step_async, async_req);
    m_shadow_only.update(m_context, m_models, {}, step_async, async_req);
    m_hud.update(m_context, m_models, resolver);
    m_cam.update(m_context, m_models, resolver);
    auto const t2 = clock::now();

    if (!did_gpu_work)
        drain_preloaded_models(0.25);
    auto const t3 = clock::now();

    update_grass_window(cam_pos, snap_y, grass_spacing, grass_height, grass_radius);
    auto const t4 = clock::now();

    m_bone_parallel_tasks.clear();
    m_bone_serial_tasks.clear();
    m_bone_seen.clear();
    m_skin_transpose_tasks.clear();

    auto collect_bone_queue = [this](instance_queue const& q, bool exact_bones)
    {
        for (size_t i = 0; i < q.instances.size(); ++i)
        {
            IKinematics* pose = q.poses[i];
            if (!pose || !pose->NeedsCalculateBones())
                continue;
            if (!vk_render_context::has_skinned_submesh(q.instances[i]))
                continue;
            if (std::find(m_bone_seen.begin(), m_bone_seen.end(), pose) != m_bone_seen.end())
                continue;
            m_bone_seen.push_back(pose);
            if (pose->CanCalculateBonesParallel())
            {
                pose->PreCalculateBones_MainThread();
                m_bone_parallel_tasks.push_back({pose, exact_bones || (i < q.submissions.size() && q.submissions[i].visual && q.submissions[i].visual->flags.test(IRenderVisualFlags::eIgnoreOptimization))});
            }
            else
            {
                m_bone_serial_tasks.push_back({pose, exact_bones || (i < q.submissions.size() && q.submissions[i].visual && q.submissions[i].visual->flags.test(IRenderVisualFlags::eIgnoreOptimization))});
            }
        }
    };
    collect_bone_queue(m_world, true);
    collect_bone_queue(m_shadow_only, false);

    for (auto const& t : m_bone_serial_tasks)
        t.kinematics->CalculateBones(t.exact ? TRUE : FALSE);

    bool const can_parallel_skin = m_context.secondary_recorder.is_initialized()
        && m_context.secondary_recorder.worker_count() > 1u;
    if (can_parallel_skin && m_bone_parallel_tasks.size() >= 12u)
    {
        m_context.secondary_recorder.dispatch_parallel_tasks(
            m_bone_parallel_tasks.size(),
            [this](size_t idx, u32)
            {
                auto const& t = m_bone_parallel_tasks[idx];
                t.kinematics->CalculateBones(t.exact ? TRUE : FALSE);
            },
            2u);
    }
    else
    {
        for (auto const& t : m_bone_parallel_tasks)
            t.kinematics->CalculateBones(t.exact ? TRUE : FALSE);
    }

    m_world.reserve_reused_skinning(m_context, true, true);
    m_shadow_only.reserve_reused_skinning(m_context, false, true);

    auto collect_transpose_queue = [this](instance_queue& q)
    {
        for (size_t i = 0; i < q.instances.size(); ++i)
        {
            if (!q.poses[i])
                continue;
            if (i < q.skin_reused.size() && q.skin_reused[i])
                continue;
            m_skin_transpose_tasks.push_back({&q.instances[i], q.poses[i], 0});
        }
    };
    collect_transpose_queue(m_world);
    collect_transpose_queue(m_shadow_only);

    if (m_skin_bone_scratch.size() < m_skin_transpose_tasks.size())
        m_skin_bone_scratch.resize(m_skin_transpose_tasks.size());

    if (can_parallel_skin && m_skin_transpose_tasks.size() >= 16u)
    {
        m_context.secondary_recorder.dispatch_parallel_tasks(
            m_skin_transpose_tasks.size(),
            [this](size_t idx, u32)
            {
                auto& t = m_skin_transpose_tasks[idx];
                t.bone_count = vk_render_context::transpose_ogf_bones(*t.kinematics, m_skin_bone_scratch[idx].data());
            },
            4u);
    }
    else
    {
        for (size_t idx = 0; idx < m_skin_transpose_tasks.size(); ++idx)
        {
            auto& t = m_skin_transpose_tasks[idx];
            t.bone_count = vk_render_context::transpose_ogf_bones(*t.kinematics, m_skin_bone_scratch[idx].data());
        }
    }

    m_context.scene.begin_skinning_batch();
    try
    {
        for (size_t idx = 0; idx < m_skin_transpose_tasks.size(); ++idx)
        {
            auto const& t = m_skin_transpose_tasks[idx];
            m_context.dispatch_prepared_ogf_skinning(*t.instance, *t.kinematics,
                m_skin_bone_scratch[idx].data(), t.bone_count);
        }
        m_hud.prepare_skinning(m_context, true, false, false);
        m_cam.prepare_skinning(m_context, true, false, false);
    }
    catch (...)
    {
        m_context.scene.end_skinning_batch();
        throw;
    }
    m_context.scene.end_skinning_batch();
    auto const t5 = clock::now();

    m_grass_any_visible = false;
    if (m_has_grass && m_context.grass.instance_count() > 0 && m_grass_window.visible_radius > 0.0f)
    {
        u32 cell_mask[8] = {};
        m_grass_any_visible = compute_visible_grass_cells(frustum, occ_visible, cam_pos, m_grass_cells, cell_mask) > 0u;
        if (m_grass_any_visible)
            m_context.grass.dispatch_cull_and_wind(cam_pos,
                m_grass_window.visible_radius,
                time_sec, wind_strength, true, grass_view_proj, m_grass_cell_grid, cell_mask);
    }
    auto const t6 = clock::now();

    m_prep_profile.cull_ms = ms(t0, t1);
    m_prep_profile.sky_ms = ms(t1, t1_sky);
    m_prep_profile.update_ms = ms(t1_sky, t2);
    m_prep_profile.drain_ms = ms(t2, t3);
    m_prep_profile.grass_ms = ms(t3, t4) + ms(t5, t6);
    m_prep_profile.skin_ms = ms(t4, t5);
}

void vk_game_scene::sync_uploaded_models_from_render_thread()
{
    if (!m_newly_uploaded_models.empty())
    {
        for (auto& name : m_newly_uploaded_models)
            m_known_uploaded_models.insert(std::move(name));
        m_newly_uploaded_models.clear();
    }
}

void vk_game_scene::invalidate_capture_skin_cache() noexcept
{
    m_capture_gen += 2u;
    if (m_capture_gen == 0u)
        m_capture_gen = 1u;
}

void vk_game_scene::erase_capture_skin_visual(uintptr_t visual_key) noexcept
{
    m_capture_skin_cache.erase(visual_key);
}

void vk_game_scene::capture_scene_snapshot(
    vk_scene_snapshot& out,
    CFrustum const& frustum,
    char const* sky0_name,
    char const* sky1_name,
    float const cam_pos[3],
    float time_sec,
    float wind_strength,
    grass_snap_fn const& snap_y,
    float grass_spacing,
    float grass_height,
    char const* env0_name,
    char const* env1_name,
    char const* clouds0_name,
    char const* clouds1_name,
    occ_visible_fn const& occ_visible,
    float const* grass_view_proj,
    float grass_radius,
    int opt_static)
{
    using clock = std::chrono::steady_clock;
    auto const ms = [](clock::time_point a, clock::time_point b) noexcept -> double
    {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };

    out.clear();
    auto const t0 = clock::now();

    cull_level_into(frustum, occ_visible, cam_pos, opt_static,
        m_capture_cull_opaque, m_capture_cull_other,
        m_capture_worker_opaque, m_capture_worker_other,
        out.visible_level_batches);
    auto const t1 = clock::now();

    if (sky0_name && *sky0_name) out.sky0 = sky0_name;
    if (sky1_name && *sky1_name) out.sky1 = sky1_name;
    out.env0 = (env0_name && *env0_name) ? env0_name : out.sky0;
    out.env1 = (env1_name && *env1_name) ? env1_name : out.sky1;
    if (clouds0_name && *clouds0_name) out.clouds0 = clouds0_name;
    if (clouds1_name && *clouds1_name) out.clouds1 = clouds1_name;

    std::copy_n(cam_pos, 3, out.cam_pos);
    out.time_sec = time_sec;
    out.wind_strength = wind_strength;
    if (grass_view_proj)
    {
        std::copy_n(grass_view_proj, 16, out.grass_view_proj);
        out.has_grass_view_proj = true;
    }

    auto const tg0 = clock::now();
    if (m_has_grass)
    {
        out.grass_window_updated = m_capture_grass_window.update(cam_pos, grass_spacing, grass_height,
            grass_radius, [&](float clamped_radius)
            {
                return compute_grass_window_instances(cam_pos, snap_y, grass_spacing, grass_height,
                    clamped_radius, m_capture_grass_cells, m_capture_grass_cell_grid, out.grass_active_instances);
            });
        out.grass_radius = m_capture_grass_window.radius;
        out.grass_effective_radius = m_capture_grass_window.visible_radius;
        std::copy_n(m_capture_grass_cell_grid, 4, out.grass_cell_grid);
        if (out.grass_effective_radius > 0.0f)
        {
            out.grass_any_visible = compute_visible_grass_cells(
                frustum, occ_visible, cam_pos, m_capture_grass_cells, out.grass_cell_mask) > 0u;
        }
    }
    auto const tg1 = clock::now();

    auto const ts0 = clock::now();
    m_bone_parallel_tasks.clear();
    m_bone_serial_tasks.clear();
    m_bone_seen.clear();
    m_skin_transpose_tasks.clear();

    auto collect_sub_bones = [this](std::vector<submission> const& subs, bool exact_bones, bool always_sync)
    {
        for (auto const& sub : subs)
        {
            IKinematics* pose = PKinematics(sub.visual);
            if (!pose || !pose->NeedsCalculateBones())
                continue;
            if (always_sync)
            {
                pose->CalculateBones(exact_bones ? TRUE : FALSE);
                continue;
            }
            if (std::find(m_bone_seen.begin(), m_bone_seen.end(), pose) != m_bone_seen.end())
                continue;
            m_bone_seen.push_back(pose);
            if (pose->CanCalculateBonesParallel())
            {
                pose->PreCalculateBones_MainThread();
                m_bone_parallel_tasks.push_back({pose, exact_bones || (sub.visual && sub.visual->flags.test(IRenderVisualFlags::eIgnoreOptimization))});
            }
            else
            {
                m_bone_serial_tasks.push_back({pose, exact_bones || (sub.visual && sub.visual->flags.test(IRenderVisualFlags::eIgnoreOptimization))});
            }
        }
    };
    collect_sub_bones(m_world.submissions, true, false);
    collect_sub_bones(m_shadow_only.submissions, false, false);
    collect_sub_bones(m_hud.submissions, true, true);
    collect_sub_bones(m_cam.submissions, true, true);

    for (auto const& t : m_bone_serial_tasks)
        t.kinematics->CalculateBones(t.exact ? TRUE : FALSE);

    bool const can_parallel_skin = m_context.secondary_recorder.is_initialized()
        && m_context.secondary_recorder.worker_count() > 1u;
    if (can_parallel_skin && m_bone_parallel_tasks.size() >= 12u)
    {
        m_context.secondary_recorder.dispatch_parallel_tasks(
            m_bone_parallel_tasks.size(),
            [this](size_t idx, u32)
            {
                auto const& t = m_bone_parallel_tasks[idx];
                t.kinematics->CalculateBones(t.exact ? TRUE : FALSE);
            },
            2u);
    }
    else
    {
        for (auto const& t : m_bone_parallel_tasks)
            t.kinematics->CalculateBones(t.exact ? TRUE : FALSE);
    }

    u32 const prev_gen = m_capture_gen;
    m_capture_gen += 2u;
    if (m_capture_gen == 0u)
        m_capture_gen = 1u;

    auto fnv1a_64 = [](std::string_view sv) noexcept -> u64
    {
        u64 h = 14695981039346656037ull;
        for (unsigned char c : sv)
        {
            h ^= c;
            h *= 1099511628211ull;
        }
        return h;
    };

    std::string model_key_buf;
    auto pack_queue = [&](std::vector<submission> const& subs,
        std::vector<vk_ogf_snapshot_entry>& dst_entries, u32 target_id)
    {
        dst_entries.reserve(subs.size());
        for (auto const& draw : subs)
        {
            auto const name = draw.visual->getDebugName();
            if (!*name || !**name)
                continue;
            std::string_view const name_sv(*name);
            vk_ogf_snapshot_entry e;
            e.visual_key = reinterpret_cast<uintptr_t>(draw.visual);
            e.name_offset = static_cast<u32>(out.name_arena.size());
            e.name_len = static_cast<u32>(name_sv.size());
            out.name_arena.insert(out.name_arena.end(), name_sv.begin(), name_sv.end());
            for (size_t row = 0; row < 4; ++row)
                for (size_t col = 0; col < 4; ++col)
                    e.world[row * 4 + col] = draw.world.m[col][row];
            e.hemi_factor = draw.hemi_factor;
            e.sun_factor = draw.sun_factor;
            e.has_hemi_cube = draw.has_hemi_cube;
            std::copy_n(draw.hemi_cube, 6, e.hemi_cube);
            e.owner = draw.owner;
            e.sky_bounce = draw.sky_bounce;

            if (IKinematics* pose = PKinematics(draw.visual))
            {
                e.has_pose = true;
                e.calc_serial = pose->LL_GetCalcSerial();
                auto const vis = pose->LL_GetBonesVisible128();
                e.vis_lo = vis.low64();
                e.vis_hi = vis.high64();
                u64 const nh = fnv1a_64(name_sv);
                model_key_buf.assign(name_sv);

                auto [it, inserted] = m_capture_skin_cache.try_emplace(e.visual_key);
                bool const can_skip_transpose = !inserted
                    && it->second.last_target_id == static_cast<u8>(target_id)
                    && it->second.last_seen_gen == prev_gen
                    && it->second.name_hash == nh
                    && it->second.calc_serial == e.calc_serial
                    && it->second.vis_lo == e.vis_lo
                    && it->second.vis_hi == e.vis_hi
                    && e.calc_serial != 0u
                    && m_known_uploaded_models.contains(model_key_buf);
                it->second = {nh, e.calc_serial, e.vis_lo, e.vis_hi, m_capture_gen, static_cast<u8>(target_id)};
                if (!can_skip_transpose)
                {
                    u32 const entry_index = static_cast<u32>(dst_entries.size());
                    m_skin_transpose_tasks.push_back({nullptr, pose, target_id, entry_index, 0});
                }
            }
            dst_entries.push_back(e);
        }
    };

    pack_queue(m_world.submissions, out.world_entries, 0u);
    pack_queue(m_shadow_only.submissions, out.shadow_only_entries, 1u);
    pack_queue(m_hud.submissions, out.hud_entries, 2u);
    pack_queue(m_cam.submissions, out.cam_entries, 3u);

    if (m_skin_bone_scratch.size() < m_skin_transpose_tasks.size())
        m_skin_bone_scratch.resize(m_skin_transpose_tasks.size());

    if (can_parallel_skin && m_skin_transpose_tasks.size() >= 16u)
    {
        m_context.secondary_recorder.dispatch_parallel_tasks(
            m_skin_transpose_tasks.size(),
            [this](size_t idx, u32)
            {
                auto& t = m_skin_transpose_tasks[idx];
                t.bone_count = vk_render_context::transpose_ogf_bones(*t.kinematics, m_skin_bone_scratch[idx].data());
            },
            4u);
    }
    else
    {
        for (size_t idx = 0; idx < m_skin_transpose_tasks.size(); ++idx)
        {
            auto& t = m_skin_transpose_tasks[idx];
            t.bone_count = vk_render_context::transpose_ogf_bones(*t.kinematics, m_skin_bone_scratch[idx].data());
        }
    }

    size_t total_bone_floats = 0;
    for (auto const& t : m_skin_transpose_tasks)
        total_bone_floats += size_t(t.bone_count) * 16u;
    out.bone_floats.reserve(total_bone_floats);

    for (size_t idx = 0; idx < m_skin_transpose_tasks.size(); ++idx)
    {
        auto const& t = m_skin_transpose_tasks[idx];
        if (t.bone_count == 0u)
            continue;
        auto& vec = (t.snapshot_target == 0u) ? out.world_entries
            : (t.snapshot_target == 1u) ? out.shadow_only_entries
            : (t.snapshot_target == 2u) ? out.hud_entries
            : out.cam_entries;
        auto& entry = vec[t.entry_index];
        entry.bone_float_offset = static_cast<u32>(out.bone_floats.size());
        entry.bone_count = t.bone_count;
        auto const* src = m_skin_bone_scratch[idx].data();
        out.bone_floats.insert(out.bone_floats.end(), src, src + size_t(t.bone_count) * 16u);
    }

    auto const ts1 = clock::now();
    out.cull_ms = ms(t0, t1);
    out.grass_cpu_ms = ms(tg0, tg1);
    out.skin_cpu_ms = ms(ts0, ts1);
}

void vk_game_scene::prepare_frame_from_snapshot(vk_scene_snapshot const& snap)
{
    if (!m_context.initialized || !m_context.in_frame)
        return;

    using clock = std::chrono::steady_clock;
    m_prep_profile.upload_tag[0] = '\0';
    m_prep_profile.upload_kb = 0;
    m_prep_profile.upload_ms = 0.0;
    auto const ms = [](clock::time_point a, clock::time_point b) noexcept -> double
    {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    auto const t0 = clock::now();

    m_visible.batches.clear();
    m_visible.batches.reserve(snap.visible_level_batches.size());
    for (u32 idx : snap.visible_level_batches)
    {
        if (idx < m_level.batches.size())
            m_visible.batches.push_back(m_level.batches[idx]);
    }
    auto& backend = m_context.backend;
    backend.end_render_pass();
    auto const t1 = clock::now();

    m_sky0 = snap.sky0.empty() ? managed_texture{} : texture(snap.sky0.c_str());
    m_sky1 = snap.sky1.empty() ? managed_texture{} : texture(snap.sky1.c_str());
    m_env0 = snap.env0.empty() ? m_sky0 : texture(snap.env0.c_str());
    m_env1 = snap.env1.empty() ? m_sky1 : texture(snap.env1.c_str());
    m_clouds0 = snap.clouds0.empty() ? managed_texture{} : texture(snap.clouds0.c_str());
    m_clouds1 = snap.clouds1.empty() ? managed_texture{} : texture(snap.clouds1.c_str());
    auto const t1_sky = clock::now();

    {
        std::vector<std::string> failed_models;
        std::vector<std::string> missing_textures;
        {
            std::lock_guard<std::mutex> lock(m_preload_mutex);
            if (!m_ready_failed_models.empty())
                failed_models.swap(m_ready_failed_models);
            if (!m_ready_missing_textures.empty())
                missing_textures.swap(m_ready_missing_textures);
        }
        for (auto const& fn : failed_models)
            m_models.try_emplace(fn);
        for (auto const& mk : missing_textures)
            m_context.mark_missing_vfs_dds(mk);
    }

    auto const resolver = [this](std::string const& model_name, gpu_ogf_model& out_model)
    {
        return try_upload_ready_model(model_name, out_model);
    };
    bool did_gpu_work = false;
    auto const step_async = [this, &did_gpu_work](std::string const& model_name, gpu_ogf_model& out_model) -> int
    {
        return static_cast<int>(step_ready_model_upload(model_name, out_model, did_gpu_work));
    };
    auto const async_req = [this](std::string const& model_name)
    {
        enqueue_model_preload_priority(model_name.c_str());
    };
    // The gameplay streaming budget can skip a whole instance while its textures upload.
    // During loading use the same preloaded-or-synchronous path as the HUD.
    auto update_world = [&](instance_queue& queue, std::vector<vk_ogf_snapshot_entry> const& entries)
    {
        if (snap.require_world_models)
            queue.update_from_snapshot(m_context, m_models, entries, snap.name_arena, &m_newly_uploaded_models, resolver);
        else
            queue.update_from_snapshot(m_context, m_models, entries, snap.name_arena, &m_newly_uploaded_models, {}, step_async, async_req);
    };
    update_world(m_world, snap.world_entries);
    update_world(m_shadow_only, snap.shadow_only_entries);
    m_hud.update_from_snapshot(m_context, m_models, snap.hud_entries, snap.name_arena, &m_newly_uploaded_models, resolver);
    m_cam.update_from_snapshot(m_context, m_models, snap.cam_entries, snap.name_arena, &m_newly_uploaded_models, resolver);
    auto const t2 = clock::now();

    if (!did_gpu_work)
        drain_preloaded_models(0.25);
    auto const t3 = clock::now();

    if (snap.grass_window_updated)
    {
        m_context.grass.upload_instances(snap.grass_active_instances);
    }
    auto const t4 = clock::now();

    // Pass 1: reserve all reused skinning buffers across all queues BEFORE allocating/dispatching any new slots.
    auto reserve_reuse = [this](instance_queue& q, std::vector<vk_ogf_snapshot_entry> const& entries)
    {
        q.skin_reused.assign(q.instances.size(), 0u);
        for (size_t i = 0; i < q.instances.size(); ++i)
        {
            u32 const ei = q.snapshot_entry_indices[i];
            auto const& e = entries[ei];
            if (!e.has_pose || !vk_render_context::has_skinned_submesh(q.instances[i]))
                continue;
            if (m_context.scene.try_reuse_ogf_skinning(q.instances[i], e.calc_serial, e.vis_lo, e.vis_hi))
                q.skin_reused[i] = 1u;
        }
    };
    reserve_reuse(m_world, snap.world_entries);
    reserve_reuse(m_shadow_only, snap.shadow_only_entries);
    reserve_reuse(m_hud, snap.hud_entries);
    reserve_reuse(m_cam, snap.cam_entries);

    // Pass 2: dispatch skinning compute shaders for dirty / new / moved instances.
    m_context.scene.begin_skinning_batch();
    try
    {
        auto dispatch_queue = [this, &snap](instance_queue& q, std::vector<vk_ogf_snapshot_entry> const& entries)
        {
            for (size_t i = 0; i < q.instances.size(); ++i)
            {
                if (i < q.skin_reused.size() && q.skin_reused[i])
                    continue;
                u32 const ei = q.snapshot_entry_indices[i];
                auto const& e = entries[ei];
                if (!e.has_pose || e.bone_count == 0u || !vk_render_context::has_skinned_submesh(q.instances[i]))
                    continue;
                if (size_t(e.bone_float_offset) + size_t(e.bone_count) * 16u > snap.bone_floats.size())
                    continue;
                m_context.scene.prepare_ogf_skinning(
                    q.instances[i],
                    {snap.bone_floats.data() + e.bone_float_offset, size_t(e.bone_count) * 16u},
                    e.vis_lo, e.vis_hi, e.calc_serial);
            }
        };
        dispatch_queue(m_world, snap.world_entries);
        dispatch_queue(m_shadow_only, snap.shadow_only_entries);
        dispatch_queue(m_hud, snap.hud_entries);
        dispatch_queue(m_cam, snap.cam_entries);
    }
    catch (...)
    {
        m_context.scene.end_skinning_batch();
        throw;
    }
    m_context.scene.end_skinning_batch();
    auto const t5 = clock::now();

    m_grass_any_visible = snap.grass_any_visible;
    if (m_has_grass && m_grass_any_visible && m_context.grass.instance_count() > 0 && snap.grass_radius > 0.0f)
    {
        m_context.grass.dispatch_cull_and_wind(
            snap.cam_pos,
            snap.grass_effective_radius,
            snap.time_sec, snap.wind_strength, true,
            snap.has_grass_view_proj ? snap.grass_view_proj : nullptr,
            snap.grass_cell_grid, snap.grass_cell_mask);
    }
    auto const t6 = clock::now();

    m_prep_profile.cull_ms = snap.cull_ms;
    m_prep_profile.sky_ms = ms(t1, t1_sky);
    m_prep_profile.update_ms = ms(t1_sky, t2);
    m_prep_profile.drain_ms = ms(t2, t3);
    m_prep_profile.grass_ms = snap.grass_cpu_ms + ms(t3, t4) + ms(t5, t6);
    m_prep_profile.skin_ms = snap.skin_cpu_ms + ms(t4, t5);
}

void vk_game_scene::render_world_only(scene_camera const& camera, scene_lighting const& lighting)
{
    if (!m_context.initialized || !m_context.in_frame)
        return;
    m_context.scene.render_direct(camera, lighting, m_sky0, m_sky1, &m_visible, m_world.instances);
    render_world_extras(camera, lighting);
}

void vk_game_scene::apply_environment(scene_lighting& lighting) const noexcept
{
    lighting.env0_tex = m_env0.handle;
    lighting.env1_tex = m_env1.handle;
    lighting.env0_bindless_slot = m_env0.bindless_slot;
    lighting.env1_bindless_slot = m_env1.bindless_slot;
    lighting.clouds0_tex = m_clouds0.handle;
    lighting.clouds1_tex = m_clouds1.handle;
}

u32 vk_game_scene::render_sun_shadow(scene_camera const& camera, scene_lighting& lighting, float near_extent,
    bool sun_enabled, IRenderable const* actor_ignore)
{
    lighting.shadow_atlas_tex = RHI_INVALID_HANDLE;
    lighting.shadow_atlas_sampler = RHI_INVALID_HANDLE;
    lighting.local_shadow_mask = 0;
    std::memset(lighting.sun_shadow_params, 0, sizeof(lighting.sun_shadow_params));
    std::memset(lighting.sun_shadow_params1, 0, sizeof(lighting.sun_shadow_params1));
    if (!sun_enabled || !m_context.initialized || !m_context.in_frame)
        return 0;

    float sx = lighting.sun_direction[0];
    float sy = lighting.sun_direction[1];
    float sz = lighting.sun_direction[2];
    float const slen = std::sqrt(sx * sx + sy * sy + sz * sz);
    if (slen > 1e-5f)
    {
        sx /= slen;
        sy /= slen;
        sz /= slen;
    }
    float const sun_luma = std::max({lighting.sun_color[0], lighting.sun_color[1], lighting.sun_color[2]});
    if (sy > -0.08f || sun_luma < 0.02f)
        return 0;

    // Keep the near focus along the actual sight line, including roof-to-street views.
    float const fx = camera.target[0] - camera.position[0];
    float const fy = camera.target[1] - camera.position[1];
    float const fz = camera.target[2] - camera.position[2];
    float const flen = std::max(std::sqrt(fx * fx + fy * fy + fz * fz), 1e-4f);
    auto const& cascades = lighting.sun_cascades;
    float const near_half = std::clamp(near_extent, 12.0f, 30.0f);
    float const far_half = cascades.far_half_extent();
    float const far_depth = std::max(320.0f, 2.0f * (far_half + 32.0f));

    m_sun_grid.update(sx, sy, sz, camera.position);

    constexpr u32 k_atlas_extent = k_scene_shadow_atlas_extent;
    constexpr float k_high_tile_res = static_cast<float>(k_atlas_extent / 2);

    auto build_cascade = [&](float half_extent, float fwd_offset, float tile_res, float depth, float (&out_view)[16], float (&out_proj)[16], float (&out_center)[3])
    {
        float const center[3] = {
            camera.position[0] + fx * fwd_offset / flen,
            camera.position[1] + fy * fwd_offset / flen,
            camera.position[2] + fz * fwd_offset / flen
        };
        float const texel_world = (2.0f * half_extent) / tile_res;
        m_sun_grid.build_view(center, texel_world, depth, out_view, out_center);
        vk_scene_renderer::set_ortho_lh_vk(out_proj, -half_extent, half_extent, -half_extent, half_extent, 1.0f, depth);
    };

    bool const use_gpu_cull = m_context.backend.supports_draw_indirect_count()
        && m_level.gpu_shadow_meta_buf != RHI_INVALID_HANDLE
        && m_level.gpu_shadow_meta_count > 0u;

    float light_view0[16] = {}, light_proj0[16] = {}, center0[3] = {};
    float light_view1[16] = {}, light_proj1[16] = {}, center1[3] = {};
    build_cascade(near_half, near_half * 0.6f, cascades.near_half_res ? (k_high_tile_res * 0.5f) : k_high_tile_res, 320.0f,
        light_view0, light_proj0, center0);
    gpu_shadow_indirect_args gpu_cull0;
    if (use_gpu_cull)
        gpu_cull0 = m_context.scene.dispatch_gpu_shadow_cull(m_level, light_view0, near_half, 320.0f, 0u, true);
    m_context.scene.collect_shadow_casters(&m_level, m_world.instances,
        center0, near_half * 1.6f, m_shadow_casters, cascades.near_small_aref, light_view0, near_half, 320.0f,
        true, actor_ignore, nullptr, &m_shadow_only.instances, gpu_cull0.valid());

    // Sun cascades must stay in the top half (high-tier slots) because render_local_shadows owns the bottom half.
    rhi::rhi_texture_handle const atlas_tex = m_context.shadow_atlas.acquire_atlas_extent(k_atlas_extent);
    vk_shadow_tile tile0 = m_context.shadow_atlas.allocate_or_touch_tile(
        0x53554E01ull, vk_shadow_tile_tier::high, k_atlas_extent, true);
    if (cascades.near_half_res)
    {
        tile0.size /= 2u;
        tile0.uv_scale[0] *= 0.5f;
        tile0.uv_scale[1] *= 0.5f;
    }
    vk_shadow_tile tile1 = {};
    bool render_far = false;
    bool use_far_static_cache = false;
    gpu_shadow_indirect_args gpu_cull1;
    m_shadow_casters_far.clear();
    m_shadow_casters_far_dyn.clear();
    if (cascades.distance > 0.0f)
    {
        // A camera turn must not move the cached distant shadow footprint.
        build_cascade(far_half, 0.0f, cascades.far_half_res ? (k_high_tile_res * 0.5f) : k_high_tile_res, far_depth,
            light_view1, light_proj1, center1);
        tile1 = m_context.shadow_atlas.allocate_or_touch_tile(
            0x53554E02ull, vk_shadow_tile_tier::high, k_atlas_extent, false);
        if (cascades.far_half_res)
        {
            tile1.size /= 2u;
            tile1.uv_scale[0] *= 0.5f;
            tile1.uv_scale[1] *= 0.5f;
        }
        if (m_sun_far_static_cache == RHI_INVALID_HANDLE || m_sun_far_static_cache_size != tile1.size)
        {
            if (m_sun_far_static_cache != RHI_INVALID_HANDLE)
                m_context.backend.destroy_texture(m_sun_far_static_cache);
            rhi::texture_desc cache_desc;
            cache_desc.width = tile1.size;
            cache_desc.height = tile1.size;
            cache_desc.pixel_format = rhi::format::d32_float;
            cache_desc.usage = rhi::texture_usage::depth_stencil;
            m_sun_far_static_cache = m_context.backend.create_texture(cache_desc, {});
            m_sun_far_static_cache_size = (m_sun_far_static_cache != RHI_INVALID_HANDLE) ? tile1.size : 0u;
            m_sun_far_valid = false;
        }
        use_far_static_cache = (m_sun_far_static_cache != RHI_INVALID_HANDLE && m_sun_far_static_cache_size == tile1.size);

        auto const now = std::chrono::steady_clock::now();
        double const far_age_ms = m_sun_far_valid
            ? std::chrono::duration<double, std::milli>(now - m_sun_far_updated_at).count()
            : 1e9;
        bool const same_far = m_sun_far_valid
            && m_sun_far_atlas == atlas_tex
            && m_sun_far_tile_size == tile1.size
            && m_sun_far_small_aref == cascades.far_small_aref
            && m_sun_far_optimized == cascades.optimized
            && std::abs(m_sun_far_half - far_half) < 1e-2f
            && std::abs(m_sun_far_center[0] - center1[0]) < 3.0f
            && std::abs(m_sun_far_center[1] - center1[1]) < 3.0f
            && std::abs(m_sun_far_center[2] - center1[2]) < 3.0f
            && std::abs(m_sun_far_dir[0] - sx) < 1.5e-3f
            && std::abs(m_sun_far_dir[1] - sy) < 1.5e-3f
            && std::abs(m_sun_far_dir[2] - sz) < 1.5e-3f
            && (far_age_ms < (cascades.optimized ? 500.0 : 125.0));
        render_far = !same_far;
        if (render_far)
        {
            static std::vector<ogf_instance> const k_empty_instances;
            if (use_gpu_cull)
                gpu_cull1 = m_context.scene.dispatch_gpu_shadow_cull(m_level, light_view1, far_half, far_depth, 1u, true);
            m_context.scene.collect_shadow_casters(&m_level, k_empty_instances,
                center1, far_half * 1.5f, m_shadow_casters_far, cascades.far_small_aref, light_view1, far_half, far_depth,
                true, actor_ignore, nullptr, nullptr, gpu_cull1.valid());
            std::memcpy(m_sun_far_view1, light_view1, sizeof(m_sun_far_view1));
            std::memcpy(m_sun_far_proj1, light_proj1, sizeof(m_sun_far_proj1));
            vk_taa_renderer::mul_mat4(light_proj1, light_view1, m_sun_far_vp1);
            m_sun_far_valid = true;
            m_sun_far_atlas = atlas_tex;
            m_sun_far_tile_size = tile1.size;
            m_sun_far_small_aref = cascades.far_small_aref;
            m_sun_far_optimized = cascades.optimized;
            m_sun_far_half = far_half;
            std::copy_n(center1, 3, m_sun_far_center);
            m_sun_far_dir[0] = sx;
            m_sun_far_dir[1] = sy;
            m_sun_far_dir[2] = sz;
            m_sun_far_updated_at = now;
        }
        // Always collect dynamic casters (birds, NPCs, props) into the far cascade
        // using the exact light view/proj baked into the static cache so shadows move smoothly every frame.
        m_context.scene.collect_shadow_casters(nullptr, m_world.instances,
            m_sun_far_center, m_sun_far_half * 1.5f, m_shadow_casters_far_dyn, cascades.far_small_aref,
            m_sun_far_view1, m_sun_far_half, far_depth, true, actor_ignore, nullptr, &m_shadow_only.instances, false);
    }
    else
    {
        m_sun_far_valid = false;
    }

    m_context.shadow_atlas.begin_shadow_atlas_pass(k_atlas_extent, false);
    if (gpu_cull0.valid())
    {
        m_context.shadow_atlas.render_tile_indirect_opaque(tile0, light_view0, light_proj0,
            gpu_cull0.vb, gpu_cull0.ib, gpu_cull0.vertex_stride, gpu_cull0.position_offset,
            gpu_cull0.indirect_buf, gpu_cull0.count_buf, gpu_cull0.max_draw_count, true);
        m_context.shadow_atlas.render_tile_casters(tile0, light_view0, light_proj0, m_shadow_casters, false);
    }
    else
    {
        m_context.shadow_atlas.render_tile_casters(tile0, light_view0, light_proj0, m_shadow_casters, true);
    }
    if (render_far)
    {
        if (gpu_cull1.valid())
        {
            m_context.shadow_atlas.render_tile_indirect_opaque(tile1, m_sun_far_view1, m_sun_far_proj1,
                gpu_cull1.vb, gpu_cull1.ib, gpu_cull1.vertex_stride, gpu_cull1.position_offset,
                gpu_cull1.indirect_buf, gpu_cull1.count_buf, gpu_cull1.max_draw_count, true);
            m_context.shadow_atlas.render_tile_casters(tile1, m_sun_far_view1, m_sun_far_proj1, m_shadow_casters_far, false);
        }
        else
        {
            m_context.shadow_atlas.render_tile_casters(tile1, m_sun_far_view1, m_sun_far_proj1, m_shadow_casters_far, true);
        }
    }
    m_context.shadow_atlas.end_shadow_atlas_pass();

    if (cascades.distance > 0.0f && use_far_static_cache)
    {
        if (render_far)
        {
            m_context.backend.copy_depth_tile(atlas_tex, tile1.x, tile1.y,
                m_sun_far_static_cache, 0, 0, tile1.size, tile1.size);
        }
        else
        {
            m_context.backend.copy_depth_tile(m_sun_far_static_cache, 0, 0,
                atlas_tex, tile1.x, tile1.y, tile1.size, tile1.size);
        }
        if (!m_shadow_casters_far_dyn.empty())
        {
            m_context.shadow_atlas.begin_shadow_atlas_pass(k_atlas_extent, false);
            m_context.shadow_atlas.render_tile_casters(tile1, m_sun_far_view1, m_sun_far_proj1,
                m_shadow_casters_far_dyn, false);
            m_context.shadow_atlas.end_shadow_atlas_pass();
        }
        else
        {
            m_context.shadow_atlas.ensure_atlas_depth_read(k_atlas_extent);
        }
    }
    else if (cascades.distance > 0.0f && !m_shadow_casters_far_dyn.empty())
    {
        m_context.shadow_atlas.begin_shadow_atlas_pass(k_atlas_extent, false);
        m_context.shadow_atlas.render_tile_casters(tile1, m_sun_far_view1, m_sun_far_proj1,
            m_shadow_casters_far_dyn, !render_far);
        m_context.shadow_atlas.end_shadow_atlas_pass();
    }

    lighting.shadow_atlas_tex = atlas_tex;
    lighting.shadow_atlas_sampler = m_context.shadow_atlas.comparison_sampler();
    float const inv_atlas = 1.0f / static_cast<float>(k_atlas_extent);
    vk_taa_renderer::mul_mat4(light_proj0, light_view0, lighting.sun_shadow_vp);
    lighting.sun_shadow_params[0] = tile0.uv_offset[0];
    lighting.sun_shadow_params[1] = tile0.uv_offset[1];
    lighting.sun_shadow_params[2] = tile0.uv_scale[0];
    lighting.sun_shadow_params[3] = inv_atlas;
    if (cascades.distance > 0.0f)
    {
        std::memcpy(lighting.sun_shadow_vp1, m_sun_far_vp1, sizeof(lighting.sun_shadow_vp1));
        lighting.sun_shadow_params1[0] = tile1.uv_offset[0];
        lighting.sun_shadow_params1[1] = tile1.uv_offset[1];
        lighting.sun_shadow_params1[2] = tile1.uv_scale[0];
        lighting.sun_shadow_params1[3] = 1.0f / cascades.distance;
    }
    return static_cast<u32>(m_shadow_casters.size() + m_shadow_casters_far.size() + m_shadow_casters_far_dyn.size());
}

u32 vk_game_scene::render_local_shadows(scene_lighting& lighting, IRenderable const* actor_ignore)
{
    return m_context.scene.render_local_shadows(m_context.shadow_atlas, lighting, &m_level,
        m_world.instances, actor_ignore, &m_shadow_only.instances);
}

u32 vk_game_scene::render_world_secondary(scene_camera const& camera, scene_lighting const& lighting)
{
    if (!m_context.initialized || !m_context.in_frame)
        return 0;
    m_context.scene.build_frame_buckets(camera, lighting, m_sky0, m_sky1, &m_visible, m_world.instances, m_buckets);
    m_context.secondary_recorder.record_buckets_parallel(
        m_context.backend,
        secondary_pass_inheritance::from_backend(m_context.backend),
        m_buckets,
        m_recorded_cmds);
    m_context.backend.execute_secondary_commands(m_recorded_cmds);
    return m_context.secondary_recorder.last_stats().last_workers_dispatched;
}

u32 vk_game_scene::render_world_inline(scene_camera const& camera, scene_lighting const& lighting)
{
    if (!m_context.initialized || !m_context.in_frame)
        return 0;
    m_context.scene.build_frame_buckets(camera, lighting, m_sky0, m_sky1, &m_visible, m_world.instances, m_buckets);
    m_context.secondary_recorder.record_buckets_inline(m_context.backend, m_buckets);
    return m_context.secondary_recorder.last_stats().last_workers_dispatched;
}

void vk_game_scene::render_world_extras(scene_camera const& camera, scene_lighting const& lighting)
{
    if (!m_context.initialized || !m_context.in_frame)
        return;
    if (m_has_grass && m_grass_any_visible && m_context.grass.instance_count() > 0)
        m_context.grass.render(camera, lighting, RHI_INVALID_HANDLE, m_sky0.bindless_slot, m_sky1.bindless_slot);
    if (!m_context.wallmarks.decals().empty())
        m_context.wallmarks.render(m_context.effects, camera);
}

bool vk_game_scene::has_visible_water() const noexcept
{
    for (auto const& b : m_visible.batches)
    {
        if (b.is_water)
            return true;
    }
    return false;
}

bool vk_game_scene::has_visible_grass() const noexcept
{
    return m_has_grass && m_grass_any_visible && m_context.grass.instance_count() > 0;
}

u32 vk_game_scene::render_soft_water(scene_camera const& camera, scene_lighting const& lighting,
    rhi::rhi_texture_handle scene_depth_tex, float time_sec, u32 viewport_w, u32 viewport_h)
{
    if (!m_context.initialized || !m_context.in_frame || !lighting.enable_soft_water)
        return 0;
    return m_context.scene.render_soft_water(camera, lighting, &m_visible, scene_depth_tex, time_sec, viewport_w, viewport_h);
}

void vk_game_scene::render_hud_overlays(float const view[16], float const proj_hud[16], float const proj_cam[16],
    scene_lighting const& hud_lighting)
{
    if (!m_context.initialized || !m_context.in_frame)
        return;
    if (m_hud.instances.empty() && m_cam.instances.empty())
        return;
    m_context.backend.clear_depth(1.0f);
    if (!m_hud.instances.empty())
        m_context.scene.render_overlay_models(view, proj_hud, hud_lighting, m_hud.instances);
    if (!m_cam.instances.empty())
        m_context.scene.render_overlay_models(view, proj_cam, hud_lighting, m_cam.instances);
}

void vk_game_scene::render_world_and_hud(scene_camera const& camera, scene_lighting const& lighting,
    CFrustum const& frustum, char const* sky0_name, char const* sky1_name,
    float const view[16], float const proj_hud[16], float const proj_cam[16],
    scene_lighting const* hud_lighting)
{
    if (!m_context.initialized || !m_context.in_frame)
        return;

    prepare_frame(frustum, sky0_name, sky1_name, camera.position, 0.0f, 0.25f);
    m_context.backend.begin_presentation_pass(false);
    render_world_only(camera, lighting);
    scene_lighting fallback_hud = hud_lighting ? *hud_lighting : lighting;
    fallback_hud.direct_swapchain = true;
    fallback_hud.fog_skyblend = 0.0f;
    render_hud_overlays(view, proj_hud, proj_cam, fallback_hud);
}

void vk_game_scene::render_ui3d_direct(float const view[16], float const proj_3d_icons[16],
    scene_lighting const& lighting)
{
    if (!m_context.initialized || !m_context.in_frame || m_ui3d.submissions.empty())
    {
        m_ui3d.submissions.clear();
        return;
    }

    m_ui3d.update(m_context, m_models);
    if (!m_ui3d.instances.empty())
    {
        auto& backend = m_context.backend;
        if (m_ui3d.has_poses())
        {
            backend.end_render_pass();
            m_ui3d.prepare_skinning(m_context);
            backend.begin_presentation_pass(true);
        }
        backend.clear_depth(1.0f);
        scene_lighting ui_lighting = lighting;
        ui_lighting.direct_swapchain = true;
        ui_lighting.fog_skyblend = 0.0f;
        m_context.scene.render_overlay_models(view, proj_3d_icons, ui_lighting, m_ui3d.instances);
    }
    m_ui3d.submissions.clear();
}

void vk_game_scene::capture_ui3d_snapshot(vk_ui3d_snapshot_batch& out,
    float const view[16], float const proj_3d_icons[16], scene_lighting const& lighting)
{
    std::copy_n(view, 16, out.view);
    std::copy_n(proj_3d_icons, 16, out.proj);
    out.lighting = lighting;
    out.name_arena.clear();
    out.entries.clear();
    out.bone_floats.clear();

    if (m_ui3d.submissions.empty())
        return;

    std::array<float, k_max_ogf_bones * 16> scratch;
    out.entries.reserve(m_ui3d.submissions.size());
    for (auto const& draw : m_ui3d.submissions)
    {
        auto const name = draw.visual->getDebugName();
        if (!*name || !**name)
            continue;
        std::string_view const name_sv(*name);
        vk_ogf_snapshot_entry e;
        e.visual_key = reinterpret_cast<uintptr_t>(draw.visual);
        e.name_offset = static_cast<u32>(out.name_arena.size());
        e.name_len = static_cast<u32>(name_sv.size());
        out.name_arena.insert(out.name_arena.end(), name_sv.begin(), name_sv.end());
        for (size_t row = 0; row < 4; ++row)
            for (size_t col = 0; col < 4; ++col)
                e.world[row * 4 + col] = draw.world.m[col][row];
        if (IKinematics* pose = PKinematics(draw.visual))
        {
            pose->CalculateBones(TRUE);
            u16 const count = vk_render_context::transpose_ogf_bones(*pose, scratch.data());
            if (count > 0u)
            {
                e.has_pose = true;
                e.calc_serial = pose->LL_GetCalcSerial();
                auto const vis = pose->LL_GetBonesVisible128();
                e.vis_lo = vis.low64();
                e.vis_hi = vis.high64();
                e.bone_float_offset = static_cast<u32>(out.bone_floats.size());
                e.bone_count = count;
                out.bone_floats.insert(out.bone_floats.end(), scratch.data(), scratch.data() + size_t(count) * 16u);
            }
        }
        out.entries.push_back(e);
    }
    m_ui3d.submissions.clear();
}

void vk_game_scene::prepare_ui3d_snapshot_skinning(vk_ui3d_snapshot_batch const& batch, std::vector<ogf_instance>& out_instances)
{
    out_instances.clear();
    if (!m_context.initialized || !m_context.in_frame || batch.entries.empty())
        return;

    m_ui3d.update_from_snapshot(m_context, m_models, batch.entries, batch.name_arena, &m_newly_uploaded_models);
    if (m_ui3d.instances.empty())
        return;

    if (m_ui3d.has_poses())
    {
        m_context.scene.begin_skinning_batch();
        try
        {
            for (size_t i = 0; i < m_ui3d.instances.size(); ++i)
            {
                u32 const ei = m_ui3d.snapshot_entry_indices[i];
                auto const& e = batch.entries[ei];
                if (!e.has_pose || e.bone_count == 0u || !vk_render_context::has_skinned_submesh(m_ui3d.instances[i]))
                    continue;
                if (size_t(e.bone_float_offset) + size_t(e.bone_count) * 16u > batch.bone_floats.size())
                    continue;
                m_context.scene.prepare_ogf_skinning(
                    m_ui3d.instances[i],
                    {batch.bone_floats.data() + e.bone_float_offset, size_t(e.bone_count) * 16u},
                    e.vis_lo, e.vis_hi, e.calc_serial);
            }
        }
        catch (...)
        {
            m_context.scene.end_skinning_batch();
            throw;
        }
        m_context.scene.end_skinning_batch();
    }
    out_instances = std::move(m_ui3d.instances);
}

void vk_game_scene::render_ui3d_snapshot(vk_ui3d_snapshot_batch const& batch, std::vector<ogf_instance> const& instances)
{
    if (!m_context.initialized || !m_context.in_frame || instances.empty())
        return;
    m_context.backend.clear_depth(1.0f);
    scene_lighting ui_lighting = batch.lighting;
    ui_lighting.direct_swapchain = true;
    ui_lighting.fog_skyblend = 0.0f;
    m_context.scene.render_overlay_models(batch.view, batch.proj, ui_lighting, instances);
}
}
