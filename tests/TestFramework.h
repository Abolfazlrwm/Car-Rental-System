#ifndef CRS_TEST_FRAMEWORK_H
#define CRS_TEST_FRAMEWORK_H

/**
 * ============================================================
 *  Mini test framework (shared by every test translation unit)
 * ============================================================
 *  Dependency-free on purpose: `cmake && ctest` works on any
 *  machine. CHECK / CHECK_EQ count every assertion and report the
 *  failing line without aborting, so one run shows every failure.
 *  The counters are C++17 inline variables, so each test file can
 *  include this header and contribute to the same totals.
 * ============================================================
 */

#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>

inline int g_checks = 0;
inline int g_failures = 0;
inline const char *g_currentSuite = "?";

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++g_checks;                                                                                \
        if (!(cond))                                                                               \
        {                                                                                          \
            ++g_failures;                                                                          \
            std::cout << "  [FAIL] " << g_currentSuite << " line " << __LINE__                     \
                      << ": CHECK(" #cond ")\n";                                                   \
        }                                                                                          \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do                                                                                             \
    {                                                                                              \
        ++g_checks;                                                                                \
        auto _va = (a);                                                                            \
        auto _vb = (b);                                                                            \
        if (!(_va == _vb))                                                                         \
        {                                                                                          \
            ++g_failures;                                                                          \
            std::cout << "  [FAIL] " << g_currentSuite << " line " << __LINE__ << ": " << _va      \
                      << " != " << _vb << "\n";                                                    \
        }                                                                                          \
    } while (0)

inline void runSuite(const char *name, const std::function<void()> &fn)
{
    int before = g_failures;
    g_currentSuite = name;
    fn();
    std::cout << (g_failures == before ? "  [ ok ] " : "  [FAIL] ") << name << "\n";
}

inline bool approx(double a, double b, double eps = 1e-6)
{
    return std::fabs(a - b) < eps;
}

/// Delete a scratch directory tree. Portable replacement for the
/// former `system("rm -rf ...")` calls, which silently did nothing on
/// Windows (no rm in cmd.exe) and left stale fixtures behind.
inline void removeTree(const std::string &dir)
{
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

/// Some production paths are relative (notably data/lang.txt). Run the entire
/// suite in a directory owned by this invocation, even when launched from a
/// real rental desk. Never reuse or remove an existing directory.
class TestWorkspace
{
  public:
    TestWorkspace() : previous_(std::filesystem::current_path())
    {
        namespace fs = std::filesystem;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path base = fs::absolute(fs::temp_directory_path());
        for (unsigned i = 0; i < 128; ++i)
        {
            root_ = base / ("crs-tests-" + std::to_string(stamp) + "-" + std::to_string(i));
            if (fs::create_directory(root_))
            {
                try
                {
                    fs::current_path(root_);
                }
                catch (...)
                {
                    fs::remove(root_);
                    throw;
                }
                return;
            }
        }
        throw std::runtime_error("could not allocate a test workspace");
    }

    TestWorkspace(const TestWorkspace &) = delete;
    TestWorkspace &operator=(const TestWorkspace &) = delete;

    ~TestWorkspace()
    {
        std::error_code ec;
        std::filesystem::current_path(previous_, ec);
        if (!ec)
            std::filesystem::remove_all(root_, ec);
        if (ec)
            std::cerr << "Test workspace cleanup: " << ec.message() << " (" << root_ << ")\n";
    }

  private:
    std::filesystem::path previous_, root_;
};

inline std::string scratchDir(const std::string &name)
{
    return (std::filesystem::current_path() / name).string();
}

/* Suites that live outside test_main.cpp (tests/test_hardening.cpp). */
void runHardeningSuites();

#endif // CRS_TEST_FRAMEWORK_H
