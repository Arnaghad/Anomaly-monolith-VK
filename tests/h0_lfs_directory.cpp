#include <filesystem>
#include <fstream>
#include <iostream>

extern "C"
{
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "lfs.h"
}

int main()
{
    const auto directory = std::filesystem::current_path() / "h0_lfs_directory_files";
    std::filesystem::create_directories(directory);
    if (!std::ofstream(directory / "first.txt") || !std::ofstream(directory / "second.txt"))
        return 1;

    lua_State* lua = luaL_newstate();
    if (!lua)
        return 2;
    luaL_openlibs(lua);
    luaopen_lfs(lua);
    lua_pop(lua, 1);

#ifdef _WIN32
    lua_pushboolean(lua, 1);
#else
    lua_pushboolean(lua, 0);
#endif
    lua_setglobal(lua, "is_windows");
    lua_pushstring(lua, directory.string().c_str());
    lua_setglobal(lua, "test_directory");

    const int result = luaL_dostring(lua, R"lua(
        for i = 1, 3 do
            local seen = {}
            for entry in lfs.dir(test_directory) do
                assert(not seen[entry], entry)
                seen[entry] = true
            end
            assert(seen["first.txt"] and seen["second.txt"])
        end

        local next_entry, directory = lfs.dir(test_directory)
        assert(next_entry(directory))
        directory:close()
        assert(not pcall(next_entry, directory))
        directory:close()

        next_entry, directory = lfs.dir(test_directory)
        directory:close()
        assert(not pcall(next_entry, directory))

        if is_windows then
            local _, longest = lfs.dir(string.rep("x", 1021))
            longest:close()
            local ok, error_message = pcall(lfs.dir, string.rep("x", 1022))
            assert(not ok and error_message:find("path too long", 1, true))
        end
    )lua");
    if (result != 0)
        std::cerr << lua_tostring(lua, -1) << '\n';
    lua_close(lua);
    return result != 0;
}
