#include "pal/platform.h"

#if XRAY_PLATFORM_WINDOWS
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR 1
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
#include <windows.h>
#elif XRAY_PLATFORM_LINUX
#ifndef VK_USE_PLATFORM_WAYLAND_KHR
#define VK_USE_PLATFORM_WAYLAND_KHR 1
#endif
#ifndef VK_USE_PLATFORM_XLIB_KHR
#define VK_USE_PLATFORM_XLIB_KHR 1
#endif
#ifndef VK_USE_PLATFORM_XCB_KHR
#define VK_USE_PLATFORM_XCB_KHR 1
#endif
#endif

#include <vulkan/vulkan.h>

#if XRAY_PLATFORM_LINUX
#ifdef None
#undef None
#endif
#ifdef Bool
#undef Bool
#endif
#ifdef Status
#undef Status
#endif
#ifdef Success
#undef Success
#endif
#ifdef Always
#undef Always
#endif
#ifdef CurrentTime
#undef CurrentTime
#endif
#endif

#include "vulkan/vulkan_api_version.h"
#include "vulkan/vulkan_runtime_probe.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace xray::render::vulkan
{

namespace
{

bool probe_has_extension(std::vector<VkExtensionProperties> const& extensions, char const* name) noexcept
{
    if (!name || !*name)
        return false;
    return std::any_of(extensions.begin(), extensions.end(), [name](VkExtensionProperties const& ext)
    {
        return std::strcmp(ext.extensionName, name) == 0;
    });
}

#if XRAY_PLATFORM_WINDOWS
std::mutex g_loader_mutex;
HMODULE g_retained_vulkan_module = nullptr;
PFN_vkGetInstanceProcAddr g_pfn_gipa = nullptr;

std::string format_win32_error(DWORD code)
{
    char buf[256] = {};
    DWORD const len = FormatMessageA(
        FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        buf,
        static_cast<DWORD>(sizeof(buf) - 1),
        nullptr);
    std::string msg = len ? std::string(buf, len) : std::string("error code ") + std::to_string(code);
    while (!msg.empty() && (msg.back() == '\r' || msg.back() == '\n' || msg.back() == ' '))
        msg.pop_back();
    return msg;
}

bool ptr_in_image(uint8_t const* base, size_t image_size, size_t offset, size_t length) noexcept
{
    if (!base || offset > image_size || length > image_size - offset)
        return false;
    return true;
}

bool cstr_in_image(uint8_t const* base, size_t image_size, size_t offset, char const*& out_str) noexcept
{
    if (!base || offset >= image_size)
        return false;
    size_t const max_len = image_size - offset;
    char const* s = reinterpret_cast<char const*>(base + offset);
    void const* nul = std::memchr(s, '\0', std::min<size_t>(max_len, 512));
    if (!nul)
        return false;
    out_str = s;
    return true;
}

bool is_vulkan_dll_name(char const* name) noexcept
{
    return name && _stricmp(name, "vulkan-1.dll") == 0;
}

bool verify_thunk_exports(
    HMODULE vulkan_mod,
    uint8_t const* image_base,
    size_t image_size,
    size_t int_offset,
    std::string& out_reason)
{
    constexpr uint64_t kOrdinalFlag64 = 0x8000000000000000ull;
    for (size_t idx = 0; ; ++idx)
    {
        size_t const entry_off = int_offset + idx * sizeof(uint64_t);
        if (!ptr_in_image(image_base, image_size, entry_off, sizeof(uint64_t)))
            break;
        uint64_t thunk = 0;
        std::memcpy(&thunk, image_base + entry_off, sizeof(thunk));
        if (thunk == 0)
            break;
        if ((thunk & kOrdinalFlag64) != 0)
            continue;
        size_t const name_off = static_cast<size_t>(thunk) + sizeof(uint16_t);
        char const* fn_name = nullptr;
        if (!cstr_in_image(image_base, image_size, name_off, fn_name) || !fn_name[0])
            continue;
        if (!GetProcAddress(vulkan_mod, fn_name))
        {
            out_reason = std::string("System vulkan-1.dll is missing required export: ") + fn_name;
            return false;
        }
    }
    return true;
}

bool verify_executable_vulkan_imports(HMODULE vulkan_mod, std::string& out_reason)
{
    // Verify mandatory baseline Vulkan 1.3/1.4 & Win32 entry points first.
    static constexpr char const* kMandatoryExports[] = {
        "vkGetInstanceProcAddr",
        "vkCreateInstance",
        "vkDestroyInstance",
        "vkEnumerateInstanceExtensionProperties",
        "vkEnumeratePhysicalDevices",
        "vkGetPhysicalDeviceProperties",
        "vkGetPhysicalDeviceFeatures2",
        "vkEnumerateDeviceExtensionProperties",
        "vkGetPhysicalDeviceQueueFamilyProperties",
        "vkCreateDevice",
        "vkDestroyDevice",
        "vkCreateWin32SurfaceKHR",
        "vkDestroySurfaceKHR",
        "vkGetPhysicalDeviceSurfaceSupportKHR",
        "vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
        "vkGetPhysicalDeviceSurfaceFormatsKHR",
        "vkGetPhysicalDeviceSurfacePresentModesKHR",
        "vkCmdBeginRendering",
        "vkCmdEndRendering",
        "vkCmdPipelineBarrier2",
        "vkCmdWriteTimestamp2",
        "vkQueueSubmit2",
    };
    for (char const* name : kMandatoryExports)
    {
        if (!GetProcAddress(vulkan_mod, name))
        {
            out_reason = std::string("System vulkan-1.dll is missing required export: ") + name;
            return false;
        }
    }

    HMODULE const exe = GetModuleHandleW(nullptr);
    if (!exe)
        return true;

    auto const* base = reinterpret_cast<uint8_t const*>(exe);
    auto const base_addr = reinterpret_cast<uintptr_t>(base);
    auto const* dos = reinterpret_cast<IMAGE_DOS_HEADER const*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0)
        return true;
    auto const* nt = reinterpret_cast<IMAGE_NT_HEADERS64 const*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        return true;

    size_t const image_size = static_cast<size_t>(nt->OptionalHeader.SizeOfImage);
    auto const* dirs = nt->OptionalHeader.DataDirectory;
    uint32_t const num_dirs = nt->OptionalHeader.NumberOfRvaAndSizes;

    auto const to_offset = [base_addr, image_size](uint32_t val, bool is_rva, size_t& out_off) noexcept -> bool
    {
        if (val == 0)
            return false;
        if (is_rva)
        {
            if (val >= image_size)
                return false;
            out_off = static_cast<size_t>(val);
            return true;
        }
        uintptr_t const va = static_cast<uintptr_t>(val);
        if (va < base_addr)
            return false;
        size_t const off = static_cast<size_t>(va - base_addr);
        if (off >= image_size)
            return false;
        out_off = off;
        return true;
    };

    // Directory #1: Regular import table
    if (num_dirs > IMAGE_DIRECTORY_ENTRY_IMPORT)
    {
        auto const& imp_dir = dirs[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (imp_dir.VirtualAddress != 0 && imp_dir.Size >= sizeof(IMAGE_IMPORT_DESCRIPTOR))
        {
            size_t const start = static_cast<size_t>(imp_dir.VirtualAddress);
            for (size_t off = 0; off + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= imp_dir.Size; off += sizeof(IMAGE_IMPORT_DESCRIPTOR))
            {
                if (!ptr_in_image(base, image_size, start + off, sizeof(IMAGE_IMPORT_DESCRIPTOR)))
                    break;
                IMAGE_IMPORT_DESCRIPTOR desc{};
                std::memcpy(&desc, base + start + off, sizeof(desc));
                if (desc.Name == 0 && desc.FirstThunk == 0 && desc.OriginalFirstThunk == 0)
                    break;
                size_t name_off = 0;
                char const* dll_name = nullptr;
                if (!to_offset(desc.Name, true, name_off) || !cstr_in_image(base, image_size, name_off, dll_name))
                    continue;
                if (!is_vulkan_dll_name(dll_name))
                    continue;
                uint32_t const int_rva = desc.OriginalFirstThunk ? desc.OriginalFirstThunk : desc.FirstThunk;
                size_t int_off = 0;
                if (to_offset(int_rva, true, int_off))
                {
                    if (!verify_thunk_exports(vulkan_mod, base, image_size, int_off, out_reason))
                        return false;
                }
            }
        }
    }

    // Directory #13: Delay-load import descriptors (32 bytes each; include last full entry)
    if (num_dirs > IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT)
    {
        struct delay_descriptor_32
        {
            uint32_t gr_attrs;
            uint32_t dll_name_rva;
            uint32_t mod_handle_rva;
            uint32_t iat_rva;
            uint32_t int_rva;
            uint32_t bound_iat_rva;
            uint32_t unload_iat_rva;
            uint32_t time_stamp;
        };
        static_assert(sizeof(delay_descriptor_32) == 32);

        auto const& dly_dir = dirs[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
        if (dly_dir.VirtualAddress != 0 && dly_dir.Size >= sizeof(delay_descriptor_32))
        {
            size_t const start = static_cast<size_t>(dly_dir.VirtualAddress);
            for (size_t off = 0; off + sizeof(delay_descriptor_32) <= dly_dir.Size; off += sizeof(delay_descriptor_32))
            {
                if (!ptr_in_image(base, image_size, start + off, sizeof(delay_descriptor_32)))
                    break;
                delay_descriptor_32 desc{};
                std::memcpy(&desc, base + start + off, sizeof(desc));
                if (desc.dll_name_rva == 0)
                    break;
                bool const is_rva = (desc.gr_attrs & 1u) != 0;
                size_t name_off = 0;
                char const* dll_name = nullptr;
                if (!to_offset(desc.dll_name_rva, is_rva, name_off) || !cstr_in_image(base, image_size, name_off, dll_name))
                    continue;
                if (!is_vulkan_dll_name(dll_name))
                    continue;
                size_t int_off = 0;
                if (to_offset(desc.int_rva, is_rva, int_off))
                {
                    if (!verify_thunk_exports(vulkan_mod, base, image_size, int_off, out_reason))
                        return false;
                }
            }
        }
    }

    return true;
}

PFN_vkGetInstanceProcAddr retained_gipa() noexcept
{
    std::lock_guard<std::mutex> lock(g_loader_mutex);
    return g_pfn_gipa;
}
#endif // XRAY_PLATFORM_WINDOWS

struct scoped_temp_instance
{
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    PFN_vkDestroySurfaceKHR destroy_surface = nullptr;
    PFN_vkDestroyInstance destroy_instance = nullptr;

    ~scoped_temp_instance()
    {
        if (surface != VK_NULL_HANDLE && instance != VK_NULL_HANDLE && destroy_surface)
            destroy_surface(instance, surface, nullptr);
        if (instance != VK_NULL_HANDLE && destroy_instance)
            destroy_instance(instance, nullptr);
    }
};

} // namespace

bool load_selection_dispatch(
    PFN_vkGetInstanceProcAddr gipa,
    VkInstance instance,
    bool is_offscreen,
    vulkan_selection_dispatch& out,
    std::string& out_error)
{
    out = {};
    if (!gipa || instance == VK_NULL_HANDLE)
    {
        out_error = "Invalid Vulkan instance or vkGetInstanceProcAddr";
        return false;
    }

    auto const load = [gipa, instance]<typename Fn>(char const* name, Fn& dst) -> bool
    {
        dst = reinterpret_cast<Fn>(gipa(instance, name));
        return dst != nullptr;
    };

    bool ok =
        load("vkEnumeratePhysicalDevices", out.enumerate_physical_devices) &&
        load("vkGetPhysicalDeviceProperties", out.get_physical_device_properties) &&
        load("vkGetPhysicalDeviceFeatures2", out.get_physical_device_features2) &&
        load("vkEnumerateDeviceExtensionProperties", out.enumerate_device_extension_properties) &&
        load("vkGetPhysicalDeviceQueueFamilyProperties", out.get_physical_device_queue_family_properties);

    if (!is_offscreen)
    {
        ok = ok &&
            load("vkGetPhysicalDeviceSurfaceSupportKHR", out.get_physical_device_surface_support) &&
            load("vkGetPhysicalDeviceSurfaceFormatsKHR", out.get_physical_device_surface_formats) &&
            load("vkGetPhysicalDeviceSurfacePresentModesKHR", out.get_physical_device_surface_present_modes) &&
            load("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", out.get_physical_device_surface_capabilities);
    }

    if (!ok)
    {
        out_error = "Missing required Vulkan physical-device query entry points";
        return false;
    }
    return true;
}

bool select_eligible_physical_device(
    vulkan_selection_dispatch const& vk,
    VkInstance instance,
    VkSurfaceKHR surface,
    bool is_offscreen,
    bool surface_maintenance_enabled,
    physical_device_candidate& out)
{
    out = {};
    uint32_t device_count = 0;
    VkResult res = vk.enumerate_physical_devices(instance, &device_count, nullptr);
    if (res != VK_SUCCESS || device_count == 0)
    {
        out.failure_reason = "No Vulkan physical devices enumerated";
        return false;
    }

    std::vector<VkPhysicalDevice> devices(device_count);
    res = vk.enumerate_physical_devices(instance, &device_count, devices.data());
    if (res != VK_SUCCESS)
    {
        out.failure_reason = "Failed to enumerate Vulkan physical devices (VkResult=" + std::to_string(static_cast<int>(res)) + ")";
        return false;
    }

    int best_score = -1;
    std::string last_reject_reason;

    for (VkPhysicalDevice device : devices)
    {
        VkPhysicalDeviceProperties props{};
        vk.get_physical_device_properties(device, &props);
        if (!supports_required_api(props.apiVersion))
        {
            last_reject_reason = std::string(props.deviceName) + " reports Vulkan "
                + std::to_string(VK_API_VERSION_MAJOR(props.apiVersion)) + "."
                + std::to_string(VK_API_VERSION_MINOR(props.apiVersion)) + " (1.4 required)";
            continue;
        }

        uint32_t ext_count = 0;
        res = vk.enumerate_device_extension_properties(device, nullptr, &ext_count, nullptr);
        if (res != VK_SUCCESS)
        {
            last_reject_reason = std::string(props.deviceName) + " failed to enumerate device extensions";
            continue;
        }
        std::vector<VkExtensionProperties> extensions(ext_count);
        if (ext_count > 0)
        {
            res = vk.enumerate_device_extension_properties(device, nullptr, &ext_count, extensions.data());
            if (res != VK_SUCCESS)
            {
                last_reject_reason = std::string(props.deviceName) + " failed to read device extensions";
                continue;
            }
        }

        VkPhysicalDeviceVulkan13Features vk13 = {};
        vk13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance = {};
        maintenance.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT;

        if (!is_offscreen)
        {
            if (!probe_has_extension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            {
                last_reject_reason = std::string(props.deviceName) + " lacks VK_KHR_swapchain";
                continue;
            }
            if (!surface_maintenance_enabled || !probe_has_extension(extensions, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME))
            {
                last_reject_reason = std::string(props.deviceName) + " lacks VK_EXT_swapchain_maintenance1";
                continue;
            }
            vk13.pNext = &maintenance;
        }

        VkPhysicalDeviceFeatures2 features = {};
        features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features.pNext = &vk13;
        vk.get_physical_device_features2(device, &features);

        if (!is_offscreen && maintenance.swapchainMaintenance1 != VK_TRUE)
        {
            last_reject_reason = std::string(props.deviceName) + " does not support swapchainMaintenance1 feature";
            continue;
        }
        if (vk13.synchronization2 != VK_TRUE || vk13.dynamicRendering != VK_TRUE)
        {
            last_reject_reason = std::string(props.deviceName) + " lacks synchronization2 or dynamicRendering";
            continue;
        }

        uint32_t q_count = 0;
        vk.get_physical_device_queue_family_properties(device, &q_count, nullptr);
        std::vector<VkQueueFamilyProperties> families(q_count);
        if (q_count > 0)
            vk.get_physical_device_queue_family_properties(device, &q_count, families.data());

        uint32_t graphics = UINT32_MAX;
        uint32_t present = UINT32_MAX;
        for (uint32_t i = 0; i < q_count; ++i)
        {
            if (!families[i].queueCount)
                continue;
            bool const renders = (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
            if (is_offscreen)
            {
                if (renders)
                {
                    graphics = present = i;
                    break;
                }
                continue;
            }
            VkBool32 supported = VK_FALSE;
            if (vk.get_physical_device_surface_support(device, i, surface, &supported) != VK_SUCCESS)
                continue;
            if (renders && graphics == UINT32_MAX)
                graphics = i;
            if (supported && present == UINT32_MAX)
                present = i;
            if (renders && supported)
            {
                graphics = present = i;
                break;
            }
        }
        if (graphics == UINT32_MAX || present == UINT32_MAX)
        {
            last_reject_reason = std::string(props.deviceName) + " lacks suitable graphics/present queues";
            continue;
        }

        if (!is_offscreen)
        {
            uint32_t formats = 0;
            uint32_t modes = 0;
            if (vk.get_physical_device_surface_formats(device, surface, &formats, nullptr) != VK_SUCCESS
                || vk.get_physical_device_surface_present_modes(device, surface, &modes, nullptr) != VK_SUCCESS
                || !formats || !modes)
            {
                last_reject_reason = std::string(props.deviceName) + " lacks compatible surface formats or present modes";
                continue;
            }
            VkSurfaceCapabilitiesKHR caps{};
            if (vk.get_physical_device_surface_capabilities(device, surface, &caps) != VK_SUCCESS
                || !(caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
            {
                last_reject_reason = std::string(props.deviceName) + " surface lacks COLOR_ATTACHMENT usage";
                continue;
            }
        }

        int const score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 1000
                        : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 100
                        : 1;
        if (score <= best_score)
            continue;

        best_score = score;
        out.device = device;
        out.graphics_queue_family = graphics;
        out.present_queue_family = present;
        out.properties = props;
    }

    if (out.device == VK_NULL_HANDLE)
    {
        out.failure_reason = last_reject_reason.empty()
            ? std::string("No suitable Vulkan 1.4 GPU found")
            : ("No suitable Vulkan 1.4 GPU found (" + last_reject_reason + ")");
        return false;
    }
    return true;
}

bool acquire_vulkan_loader(std::string& out_reason)
{
#if XRAY_PLATFORM_WINDOWS
    std::lock_guard<std::mutex> lock(g_loader_mutex);
    if (g_retained_vulkan_module != nullptr && g_pfn_gipa != nullptr)
        return true;

    HMODULE mod = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod)
    {
        out_reason = "Failed to load system vulkan-1.dll: " + format_win32_error(GetLastError());
        return false;
    }

    if (!verify_executable_vulkan_imports(mod, out_reason))
    {
        FreeLibrary(mod);
        return false;
    }

    auto const pfn_gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(mod, "vkGetInstanceProcAddr"));
    if (!pfn_gipa)
    {
        out_reason = "System vulkan-1.dll is missing vkGetInstanceProcAddr";
        FreeLibrary(mod);
        return false;
    }

    uint32_t loader_version = VK_API_VERSION_1_0;
    auto const enum_ver = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(pfn_gipa(nullptr, "vkEnumerateInstanceVersion"));
    if (enum_ver)
    {
        VkResult const res = enum_ver(&loader_version);
        if (res != VK_SUCCESS)
        {
            out_reason = "vkEnumerateInstanceVersion failed (VkResult=" + std::to_string(static_cast<int>(res)) + ")";
            FreeLibrary(mod);
            return false;
        }
    }
    if (!supports_required_api(loader_version))
    {
        out_reason = "Vulkan 1.4 loader required (found "
            + std::to_string(VK_API_VERSION_MAJOR(loader_version)) + "."
            + std::to_string(VK_API_VERSION_MINOR(loader_version)) + "."
            + std::to_string(VK_API_VERSION_PATCH(loader_version)) + ")";
        FreeLibrary(mod);
        return false;
    }

    g_retained_vulkan_module = mod;
    g_pfn_gipa = pfn_gipa;
    return true;
#else
    uint32_t loader_version = VK_API_VERSION_1_0;
    auto const enum_ver = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"));
    if (enum_ver)
    {
        VkResult const res = enum_ver(&loader_version);
        if (res != VK_SUCCESS)
        {
            out_reason = "vkEnumerateInstanceVersion failed (VkResult=" + std::to_string(static_cast<int>(res)) + ")";
            return false;
        }
    }
    if (!supports_required_api(loader_version))
    {
        out_reason = "Vulkan 1.4 loader required (found "
            + std::to_string(VK_API_VERSION_MAJOR(loader_version)) + "."
            + std::to_string(VK_API_VERSION_MINOR(loader_version)) + "."
            + std::to_string(VK_API_VERSION_PATCH(loader_version)) + ")";
        return false;
    }
    return true;
#endif
}

void release_vulkan_loader() noexcept
{
#if XRAY_PLATFORM_WINDOWS
    std::lock_guard<std::mutex> lock(g_loader_mutex);
    if (g_retained_vulkan_module != nullptr)
    {
        FreeLibrary(g_retained_vulkan_module);
        g_retained_vulkan_module = nullptr;
        g_pfn_gipa = nullptr;
    }
#endif
}

bool probe_vulkan_availability(pal::native_surface_handle surface, std::string& out_reason)
{
    out_reason.clear();
    if (!acquire_vulkan_loader(out_reason))
        return false;

#if XRAY_PLATFORM_WINDOWS
    PFN_vkGetInstanceProcAddr const gipa = retained_gipa();
    if (!gipa)
    {
        out_reason = "Vulkan loader dispatch unavailable";
        release_vulkan_loader();
        return false;
    }
#else
    PFN_vkGetInstanceProcAddr const gipa = &vkGetInstanceProcAddr;
#endif

    auto const fail_and_release = [&](std::string reason) -> bool
    {
        out_reason = std::move(reason);
#if XRAY_PLATFORM_WINDOWS
        release_vulkan_loader();
#endif
        return false;
    };

    auto const enum_inst_exts = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
        gipa(nullptr, "vkEnumerateInstanceExtensionProperties"));
    auto const create_inst = reinterpret_cast<PFN_vkCreateInstance>(
        gipa(nullptr, "vkCreateInstance"));
    if (!enum_inst_exts || !create_inst)
        return fail_and_release("Vulkan loader lacks vkEnumerateInstanceExtensionProperties or vkCreateInstance");

    bool is_offscreen = !surface.valid() || surface.kind == pal::native_surface_kind::offscreen;
#if XRAY_PLATFORM_LINUX
    if (surface.kind == pal::native_surface_kind::sdl_window)
        is_offscreen = true;
#elif XRAY_PLATFORM_WINDOWS
    if (surface.valid() && surface.kind != pal::native_surface_kind::win32_hwnd && surface.kind != pal::native_surface_kind::offscreen)
        is_offscreen = true;
#endif

    uint32_t ext_count = 0;
    VkResult res = enum_inst_exts(nullptr, &ext_count, nullptr);
    if (res != VK_SUCCESS)
        return fail_and_release("Failed to enumerate Vulkan instance extensions");
    std::vector<VkExtensionProperties> available(ext_count);
    if (ext_count > 0)
    {
        res = enum_inst_exts(nullptr, &ext_count, available.data());
        if (res != VK_SUCCESS)
            return fail_and_release("Failed to read Vulkan instance extensions");
    }

    std::vector<char const*> enabled_extensions;
    bool surface_maintenance_enabled = false;
    if (!is_offscreen)
    {
        enabled_extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#if XRAY_PLATFORM_WINDOWS
        enabled_extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#elif XRAY_PLATFORM_LINUX
        switch (surface.kind)
        {
            case pal::native_surface_kind::wayland:
                enabled_extensions.push_back(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME);
                break;
            case pal::native_surface_kind::x11_xlib:
                enabled_extensions.push_back(VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
                break;
            case pal::native_surface_kind::x11_xcb:
                enabled_extensions.push_back(VK_KHR_XCB_SURFACE_EXTENSION_NAME);
                break;
            default:
                is_offscreen = true;
                enabled_extensions.clear();
                break;
        }
#endif
        for (char const* name : enabled_extensions)
        {
            if (!probe_has_extension(available, name))
                return fail_and_release(std::string("Missing Vulkan instance extension: ") + name);
        }
        if (!is_offscreen)
        {
            surface_maintenance_enabled = probe_has_extension(available, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
                && probe_has_extension(available, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
            if (!surface_maintenance_enabled)
                return fail_and_release("Missing Vulkan surface maintenance extensions (VK_KHR_get_surface_capabilities2 / VK_EXT_surface_maintenance1)");
            enabled_extensions.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
            enabled_extensions.push_back(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
        }
    }

    VkApplicationInfo app_info = {};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = "Monolith-VK Probe";
    app_info.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    app_info.pEngineName = "Monolith-VK";
    app_info.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    app_info.apiVersion = required_api_version;

    VkInstanceCreateInfo create_info = {};
    create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create_info.pApplicationInfo = &app_info;
    create_info.enabledExtensionCount = static_cast<uint32_t>(enabled_extensions.size());
    create_info.ppEnabledExtensionNames = enabled_extensions.empty() ? nullptr : enabled_extensions.data();

    scoped_temp_instance temp;
    res = create_inst(&create_info, nullptr, &temp.instance);
    if (res != VK_SUCCESS || temp.instance == VK_NULL_HANDLE)
        return fail_and_release("Failed to create temporary Vulkan 1.4 instance (VkResult=" + std::to_string(static_cast<int>(res)) + ")");

    temp.destroy_instance = reinterpret_cast<PFN_vkDestroyInstance>(gipa(temp.instance, "vkDestroyInstance"));
    temp.destroy_surface = reinterpret_cast<PFN_vkDestroySurfaceKHR>(gipa(temp.instance, "vkDestroySurfaceKHR"));

    if (!is_offscreen)
    {
#if XRAY_PLATFORM_WINDOWS
        auto const create_win32 = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(
            gipa(temp.instance, "vkCreateWin32SurfaceKHR"));
        if (!create_win32)
            return fail_and_release("Missing vkCreateWin32SurfaceKHR entry point");
        VkWin32SurfaceCreateInfoKHR sinfo = {};
        sinfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        sinfo.hinstance = surface.display
            ? reinterpret_cast<HINSTANCE>(static_cast<std::uintptr_t>(surface.display))
            : GetModuleHandleW(nullptr);
        sinfo.hwnd = static_cast<HWND>(surface.as_win32_hwnd_raw());
        res = create_win32(temp.instance, &sinfo, nullptr, &temp.surface);
        if (res != VK_SUCCESS || temp.surface == VK_NULL_HANDLE)
            return fail_and_release("Failed to create Win32 probe surface (VkResult=" + std::to_string(static_cast<int>(res)) + ")");
#elif XRAY_PLATFORM_LINUX
        switch (surface.kind)
        {
            case pal::native_surface_kind::wayland:
            {
                auto const create_wl = reinterpret_cast<PFN_vkCreateWaylandSurfaceKHR>(
                    gipa(temp.instance, "vkCreateWaylandSurfaceKHR"));
                if (!create_wl)
                    return fail_and_release("Missing vkCreateWaylandSurfaceKHR entry point");
                VkWaylandSurfaceCreateInfoKHR sinfo = {};
                sinfo.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
                sinfo.display = reinterpret_cast<struct wl_display*>(static_cast<std::uintptr_t>(surface.display));
                sinfo.surface = reinterpret_cast<struct wl_surface*>(static_cast<std::uintptr_t>(surface.handle));
                res = create_wl(temp.instance, &sinfo, nullptr, &temp.surface);
                break;
            }
            case pal::native_surface_kind::x11_xlib:
            {
                auto const create_xlib = reinterpret_cast<PFN_vkCreateXlibSurfaceKHR>(
                    gipa(temp.instance, "vkCreateXlibSurfaceKHR"));
                if (!create_xlib)
                    return fail_and_release("Missing vkCreateXlibSurfaceKHR entry point");
                VkXlibSurfaceCreateInfoKHR sinfo = {};
                sinfo.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
                sinfo.dpy = reinterpret_cast<Display*>(static_cast<std::uintptr_t>(surface.display));
                sinfo.window = static_cast<Window>(surface.handle);
                res = create_xlib(temp.instance, &sinfo, nullptr, &temp.surface);
                break;
            }
            case pal::native_surface_kind::x11_xcb:
            {
                auto const create_xcb = reinterpret_cast<PFN_vkCreateXcbSurfaceKHR>(
                    gipa(temp.instance, "vkCreateXcbSurfaceKHR"));
                if (!create_xcb)
                    return fail_and_release("Missing vkCreateXcbSurfaceKHR entry point");
                VkXcbSurfaceCreateInfoKHR sinfo = {};
                sinfo.sType = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR;
                sinfo.connection = reinterpret_cast<xcb_connection_t*>(static_cast<std::uintptr_t>(surface.display));
                sinfo.window = static_cast<xcb_window_t>(surface.handle);
                res = create_xcb(temp.instance, &sinfo, nullptr, &temp.surface);
                break;
            }
            default:
                break;
        }
        if (temp.surface == VK_NULL_HANDLE)
            return fail_and_release("Failed to create probe Vulkan surface (VkResult=" + std::to_string(static_cast<int>(res)) + ")");
#endif
    }

    vulkan_selection_dispatch dispatch;
    std::string dispatch_err;
    if (!load_selection_dispatch(gipa, temp.instance, is_offscreen, dispatch, dispatch_err))
        return fail_and_release(dispatch_err);

    physical_device_candidate chosen;
    if (!select_eligible_physical_device(dispatch, temp.instance, temp.surface, is_offscreen, surface_maintenance_enabled, chosen))
        return fail_and_release(chosen.failure_reason);

    return true;
}

} // namespace xray::render::vulkan
