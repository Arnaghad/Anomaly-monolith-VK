#include "xrCore.h"
#include "xrXMLParser.h"
#include "xrCDB.h"
#include "psystem.h"

#include <lua.hpp>
#include <luabind/luabind.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

// Extern globals/hooks referenced by xrCore / xrXMLParser / xrParticles (normally defined in xrEngine / xrGame).
enum Console_mark : int;
bool is_console_mark(Console_mark) { return false; }
void printLuaStack() {}
XRCORE_API u32 build_id = 0;
XRCORE_API LPCSTR build_date = __DATE__;
int get_modded_exes_version() { return 0; }
xr_string get_modded_exes_version_string() { return "0.0-h0"; }
LPCSTR get_modded_exes_name() { return "monolith-vk"; }
bool XMLLuaCallback(CXml&, LPCSTR) { return false; }
float ps_particle_update_coeff = 1.0f;

static std::string make_readonly_fsgame(const fs::path& work_dir, const fs::path& anomaly_dir)
{
    fs::create_directories(work_dir / "appdata_l1" / "logs");
    fs::path src_fsgame = anomaly_dir / "fsgame.ltx";
    fs::path dst_fsgame = work_dir / "fsgame_l1.ltx";

    std::ifstream in(src_fsgame);
    if (!in)
    {
        std::cerr << "Failed to open " << src_fsgame << "\n";
        return {};
    }

    std::ofstream out(dst_fsgame, std::ios::trunc);
    std::string line;
    std::string root_str = anomaly_dir.string();
#ifdef _WIN32
    std::replace(root_str.begin(), root_str.end(), '/', '\\');
    if (!root_str.empty() && root_str.back() != '\\')
        root_str.push_back('\\');
    std::string appdata_str = (work_dir / "appdata_l1").string() + "\\";
    std::replace(appdata_str.begin(), appdata_str.end(), '/', '\\');
#else
    if (!root_str.empty() && root_str.back() != '/')
        root_str.push_back('/');
    std::string appdata_str = (work_dir / "appdata_l1").string() + "/";
#endif

    out << "$fs_root$               = false \t| false\t| " << root_str << "\n";
    while (std::getline(in, line))
    {
        if (line.rfind("$app_data_root$", 0) == 0)
        {
            out << "$app_data_root$         = true \t| false\t| " << appdata_str << "\n";
        }
        else if (line.rfind("$fs_root$", 0) == 0)
        {
            continue;
        }
        else
        {
            out << line << "\n";
        }
    }
    std::string out_path = dst_fsgame.string();
#ifdef _WIN32
    std::replace(out_path.begin(), out_path.end(), '/', '\\');
#endif
    return out_path;
}

static bool test_xml_parser()
{
    struct Candidate { const char* dir; const char* file; const char* rel; };
    const Candidate candidates[] = {
        { UI_PATH, "ui_mm_main.xml", "ui\\ui_mm_main.xml" },
        { UI_PATH, "ui_mm_main_16.xml", "ui\\ui_mm_main_16.xml" },
        { "text\\eng", "st_items_weapons.xml", "text\\eng\\st_items_weapons.xml" },
        { "gameplay", "info_portions.xml", "gameplay\\info_portions.xml" },
    };

    for (const auto& c : candidates)
    {
        if (FS.exist(CONFIG_PATH, c.rel))
        {
            CXml xml;
            xml.Load(CONFIG_PATH, c.dir, c.file);
            if (!xml.GetRoot() || !xml.GetRoot()->FirstChild())
            {
                std::cerr << "FAIL xrXMLParser: empty root for " << c.rel << "\n";
                return false;
            }
            std::cout << "  xrXMLParser OK (" << c.rel << ", root=" << xml.GetRoot()->Value() << ")\n";
            return true;
        }
    }

    std::cerr << "FAIL xrXMLParser: no candidate XML found in Anomaly configs\n";
    return false;
}

static bool test_xr_cdb()
{
    CDB::Collector collector;
    const Fvector v0 = Fvector().set(-2.f, -2.f, 5.f);
    const Fvector v1 = Fvector().set( 2.f, -2.f, 5.f);
    const Fvector v2 = Fvector().set( 2.f,  2.f, 5.f);
    const Fvector v3 = Fvector().set(-2.f,  2.f, 5.f);

    collector.add_face_D(v0, v1, v2, 0);
    collector.add_face_D(v0, v2, v3, 0);

    CDB::MODEL model;
    model.build(collector.getV(), static_cast<int>(collector.getVS()),
                collector.getT(), static_cast<int>(collector.getTS()));

    CDB::COLLIDER collider;
    collider.ray_options(CDB::OPT_ONLYNEAREST);

    collider.ray_query(&model, Fvector().set(0.f, 0.f, 0.f), Fvector().set(0.f, 0.f, 1.f), 100.f);
    if (collider.r_count() != 1)
    {
        std::cerr << "FAIL xrCDB: expected 1 ray hit, got " << collider.r_count() << "\n";
        return false;
    }
    const float hit_range = collider.r_begin()->range;
    if (std::fabs(hit_range - 5.0f) > 1e-3f)
    {
        std::cerr << "FAIL xrCDB: expected range ~5.0, got " << hit_range << "\n";
        return false;
    }

    collider.ray_query(&model, Fvector().set(10.f, 10.f, 0.f), Fvector().set(0.f, 0.f, 1.f), 100.f);
    if (collider.r_count() != 0)
    {
        std::cerr << "FAIL xrCDB: expected 0 miss hits, got " << collider.r_count() << "\n";
        return false;
    }

    std::cout << "  xrCDB OK (hit range=" << hit_range << ", miss=0)\n";
    return true;
}

static bool test_luajit_luabind()
{
    lua_State* L = luaL_newstate();
    if (!L)
    {
        std::cerr << "FAIL LuaJIT: luaL_newstate returned null\n";
        return false;
    }
    luaL_openlibs(L);
    luabind::open(L);

    const char* script = R"lua(
        class "Base"
        function Base:__init(v)
            self.v = v
        end
        function Base:get()
            return self.v
        end

        class "Derived" (Base)
        function Derived:__init(v)
            Base.__init(self, v)
        end
        function Derived:get2()
            return self:get() + 10
        end

        return Derived(32):get2()
    )lua";

    if (luaL_dostring(L, script) != 0)
    {
        std::cerr << "FAIL LuaJIT+luabind: " << (lua_tostring(L, -1) ? lua_tostring(L, -1) : "<error>") << "\n";
        lua_close(L);
        return false;
    }

    const int res = static_cast<int>(lua_tointeger(L, -1));
    lua_close(L);

    if (res != 42)
    {
        std::cerr << "FAIL LuaJIT+luabind: expected 42, got " << res << "\n";
        return false;
    }
    std::cout << "  LuaJIT+luabind OK (Derived(32):get2()=" << res << ")\n";
    return true;
}

static bool test_xr_particles()
{
    PAPI::IParticleManager* pm = PAPI::ParticleManager();
    if (!pm)
    {
        std::cerr << "FAIL xrParticles: ParticleManager() returned null\n";
        return false;
    }
    const int alist = pm->CreateActionList();
    pm->DestroyActionList(alist);
    std::cout << "  xrParticles OK (alist=" << alist << ")\n";
    return true;
}

int main()
{
    fs::path anomaly_dir(ANOMALY_GAME_DIR);
    fs::path work_dir(TEST_WORK_DIR);

    if (!fs::exists(anomaly_dir / "fsgame.ltx"))
    {
        std::cerr << "Anomaly directory not found at " << anomaly_dir << "\n";
        return 1;
    }

    std::string fsgame = make_readonly_fsgame(work_dir, anomaly_dir);
    if (fsgame.empty())
        return 2;

    Core._initialize("h0_layer1_smoke", nullptr, TRUE, fsgame.c_str());

    const bool ok = test_xml_parser() && test_xr_cdb() && test_luajit_luabind() && test_xr_particles();

    Core._destroy();

    if (!ok)
        return 3;

    std::cout << "PASS h0_layer1_smoke\n";
    return 0;
}
