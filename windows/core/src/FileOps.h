#pragma once

#include <cstdint>
#include <string>

// Win32 file operations with UTF-8 paths. All throw MuError on failure.
namespace waddle::files {

std::wstring widen(const std::string& text);

// The real file behind a link, so saving replaces its contents and not the link.
// Returns the path unchanged if it doesn't exist yet.
std::string finalPath(const std::string& path);

bool exists(const std::string& path);
// Tells whether another program has written a file since. Zero for a missing file.
struct Stamp {
    uint64_t size = 0;
    uint64_t written = 0;
    bool operator==(const Stamp&) const = default;
};
Stamp stamp(const std::string& path);

bool same(const std::string& a, const std::string& b);
void requireWritable(const std::string& path);
void copy(const std::string& from, const std::string& to);
void remove(const std::string& path);   // never fails

// Swaps source in for target, keeping target's permissions. A brief retry covers virus
// scanners and indexers, which often hold a newly written file for a moment. If it fails, both
// files still exist: source under its own name, and target too or, at worst, as target.waddle-old.
void replace(const std::string& source, const std::string& target);

} // namespace waddle::files
