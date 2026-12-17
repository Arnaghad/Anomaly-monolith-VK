#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;

namespace
{

fs::path resolve_self_path(const char* argv0)
{
    std::vector<char> buf(4096, '\0');
    for (;;)
    {
        const ssize_t len = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
        if (len < 0)
            break;
        if (static_cast<std::size_t>(len) < buf.size() - 1)
        {
            buf[static_cast<std::size_t>(len)] = '\0';
            return fs::path(buf.data());
        }
        buf.resize(buf.size() * 2, '\0');
    }
    if (argv0 && *argv0)
        return fs::weakly_canonical(fs::path(argv0));
    return fs::current_path();
}

bool is_renderer_flag(const char* arg)
{
    if (!arg)
        return false;
    return std::strcmp(arg, "-r5") == 0 ||
           std::strcmp(arg, "-r4") == 0 ||
           std::strcmp(arg, "-r2a") == 0 ||
           std::strcmp(arg, "-r2") == 0 ||
           std::strcmp(arg, "-r1") == 0;
}

} // namespace

int main(int argc, char** argv)
{
    const fs::path self_path = resolve_self_path(argc > 0 ? argv[0] : nullptr);
    const fs::path root_dir = self_path.parent_path();

    if (::chdir(root_dir.c_str()) != 0)
    {
        std::fprintf(stderr, "AnomalyVK: failed to chdir to '%s': %s\n", root_dir.c_str(), std::strerror(errno));
        return 1;
    }

    const fs::path bin_dir = root_dir / "bin";
    const fs::path engine_path = bin_dir / "xrEngine";
    if (::access(engine_path.c_str(), X_OK) != 0)
    {
        std::fprintf(stderr, "AnomalyVK: engine binary is missing or not executable: '%s' (%s)\n",
                     engine_path.c_str(), std::strerror(errno));
        return 1;
    }

    std::string ld_library_path = bin_dir.string();
    if (const char* existing_ld = std::getenv("LD_LIBRARY_PATH"); existing_ld && *existing_ld)
    {
        ld_library_path.push_back(':');
        ld_library_path.append(existing_ld);
    }
    ::setenv("LD_LIBRARY_PATH", ld_library_path.c_str(), 1);

    bool has_renderer_flag = false;
    for (int i = 1; i < argc; ++i)
    {
        if (is_renderer_flag(argv[i]))
        {
            has_renderer_flag = true;
            break;
        }
    }

    std::string engine_str = engine_path.string();
    std::string default_r5 = "-r5";

    std::vector<char*> exec_argv;
    exec_argv.reserve(static_cast<std::size_t>(argc) + 2);
    exec_argv.push_back(engine_str.data());
    if (!has_renderer_flag)
        exec_argv.push_back(default_r5.data());
    for (int i = 1; i < argc; ++i)
        exec_argv.push_back(argv[i]);
    exec_argv.push_back(nullptr);

    ::execv(engine_str.c_str(), exec_argv.data());
    std::perror("AnomalyVK: execv failed");
    return 127;
}
