#ifndef ATOMIC_FILE_H
#define ATOMIC_FILE_H

#include <string>

/**
 * ============================================================
 *  writeFileAtomically — crash-safe file replacement (v3.15.0)
 * ============================================================
 *  The data files used to be rewritten in place: std::ofstream
 *  truncated users.csv first and then streamed rows into it, and no
 *  caller ever checked the stream afterwards. A crash, a full disk or
 *  a killed process in the middle of a save left a truncated file —
 *  and the next start silently loaded a fraction of the accounts.
 *
 *  The replacement writes the complete new contents to "<path>.tmp",
 *  flushes and verifies the stream, and only then renames the
 *  temporary file over the target. A rename within one directory is
 *  atomic on POSIX file systems and on NTFS, so readers see either
 *  the old file or the new one — never half of it. Platforms whose
 *  rename refuses to replace an existing file fall back to
 *  remove-then-rename.
 *
 *  Files are written in binary mode, so every platform produces the
 *  same LF-terminated bytes.
 * ============================================================
 */

/// Replace `path` with `contents` atomically. Missing parent
/// directories are created. Returns false (with a reason in
/// `errorOut`) when the data could not be written; the previous
/// file, if any, is then left untouched.
bool writeFileAtomically(const std::string &path, const std::string &contents,
                         std::string &errorOut);

#endif // ATOMIC_FILE_H
