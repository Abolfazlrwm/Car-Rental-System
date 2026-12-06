#include "AtomicFile.h"

#include <filesystem>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

bool writeFileAtomically(const std::string &path, const std::string &contents,
                         std::string &errorOut)
{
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

    fs::path temporary = target;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            errorOut = "cannot open " + temporary.string() + " for writing";
            return false;
        }
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        out.flush();
        if (!out)
        {
            out.close();
            fs::remove(temporary, ec);
            errorOut = "write to " + temporary.string() + " failed (disk full?)";
            return false;
        }
    } // closed before the rename — Windows cannot rename an open file

    fs::rename(temporary, target, ec);
    if (ec)
    {
        // Some C++ runtimes map rename() to a call that refuses to
        // replace an existing file; retry as remove + rename.
        std::error_code retry;
        fs::remove(target, retry);
        fs::rename(temporary, target, retry);
        if (retry)
        {
            fs::remove(temporary, retry);
            errorOut = "cannot replace " + target.string() + ": " + ec.message();
            return false;
        }
    }
    return true;
}
