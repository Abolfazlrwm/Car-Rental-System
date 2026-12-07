#ifndef ATOMIC_FILE_H
#define ATOMIC_FILE_H

#include <string>

/// Replace one file with a complete binary payload. Create missing parent
/// directories, stage the contents on the same filesystem, check the write
/// and close, then rename. On failure, return false with a diagnostic; never
/// delete the previous destination to force a replacement. This provides
/// per-file replacement, not a transaction across files or a disk-sync barrier.
bool writeFileAtomically(const std::string &path, const std::string &contents,
                         std::string &errorOut);

#endif // ATOMIC_FILE_H
