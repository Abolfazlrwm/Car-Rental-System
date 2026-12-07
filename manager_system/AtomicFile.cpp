#include "AtomicFile.h"

#include <filesystem>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace
{
// Atomically reserve an empty sibling directory. Existing files, directories
// and abandoned staging areas are never reused (or cleaned up by this save).
bool reserveStage(const fs::path &target, fs::path &stage, std::error_code &ec)
{
    for (unsigned i = 0; i < 128; ++i)
    {
        stage = target;
        stage += i == 0 ? ".tmp" : ".tmp." + std::to_string(i);
        if (fs::create_directory(stage, ec))
            return true;
        if (ec && ec != std::errc::file_exists)
            return false;
    }
    ec = std::make_error_code(std::errc::file_exists);
    return false;
}
} // namespace

bool writeFileAtomically(const std::string &path, const std::string &contents,
                         std::string &errorOut)
{
    errorOut.clear();
    const fs::path target(path);
    std::error_code ec;
    if (target.has_parent_path())
    {
        fs::create_directories(target.parent_path(), ec);
        if (ec)
        {
            errorOut = "cannot create " + target.parent_path().string() + ": " + ec.message();
            return false;
        }
    }

    fs::path stage;
    if (!reserveStage(target, stage, ec))
    {
        errorOut = "cannot stage " + target.string() + ": " + ec.message();
        return false;
    }
    const fs::path temporary = stage / "payload";
    std::ofstream out(temporary, std::ios::binary);
    if (out)
    {
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        out.close(); // includes the flush; inspect the stream *after* close
    }
    if (!out)
        errorOut = "cannot write staged contents for " + target.string();
    else
    {
        // This is the only operation allowed to change the destination.
        // If replacement fails, report it; unlinking the destination and
        // retrying breaks atomicity and can destroy an unrelated directory.
        fs::rename(temporary, target, ec);
        if (ec)
            errorOut = "cannot replace " + target.string() + ": " + ec.message();
    }

    // Never remove recursively: only clean up the two paths we created.
    std::error_code ignored;
    if (!errorOut.empty())
        fs::remove(temporary, ignored);
    fs::remove(stage, ignored);
    return errorOut.empty();
}
