#include "FileOps.h"

#include "MuContext.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <vector>

namespace waddle::files {
namespace {

constexpr int kReplaceAttempts = 20;
constexpr DWORD kReplaceRetryMs = 100;

std::string narrow(const std::wstring& text)
{
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

bool isBusy(DWORD error)
{
    return error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED || error == ERROR_LOCK_VIOLATION ||
           error == ERROR_UNABLE_TO_REMOVE_REPLACED || error == ERROR_UNABLE_TO_MOVE_REPLACEMENT ||
           error == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2;
}

} // namespace

std::wstring widen(const std::string& text)
{
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring out(size_t(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size);
    return out;
}

std::string finalPath(const std::string& path)
{
    HANDLE file = CreateFileW(widen(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) return path;
    std::vector<wchar_t> buffer(32768);
    const DWORD size = GetFinalPathNameByHandleW(file, buffer.data(), DWORD(buffer.size()), VOLUME_NAME_DOS);
    CloseHandle(file);
    if (size == 0 || size >= buffer.size()) return path;

    std::wstring result(buffer.data(), size);
    const std::wstring plain = L"\\\\?\\";
    const std::wstring network = L"\\\\?\\UNC\\";
    if (result.rfind(network, 0) == 0) return narrow(L"\\\\" + result.substr(network.size()));
    if (result.rfind(plain, 0) == 0) return narrow(result.substr(plain.size()));
    return narrow(result);
}

bool exists(const std::string& path)
{
    return GetFileAttributesW(widen(path).c_str()) != INVALID_FILE_ATTRIBUTES;
}

Stamp stamp(const std::string& path)
{
    // A handle, because GetFileAttributesExW doesn't follow links.
    HANDLE file = CreateFileW(widen(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    BY_HANDLE_FILE_INFORMATION info{};
    GetFileInformationByHandle(file, &info);
    CloseHandle(file);
    return {uint64_t(info.nFileSizeHigh) << 32 | info.nFileSizeLow,
            uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32 | info.ftLastWriteTime.dwLowDateTime};
}

void requireWritable(const std::string& path)
{
    const DWORD attributes = GetFileAttributesW(widen(path).c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY))
        throw MuError("The file is read-only");
}

void copy(const std::string& from, const std::string& to)
{
    for (int attempt = 1; !CopyFileW(widen(from).c_str(), widen(to).c_str(), FALSE); ++attempt) {
        const DWORD error = GetLastError();
        if (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION)
            throw MuError("Cannot write next to the original file");
        if (attempt == kReplaceAttempts) throw MuError("Cannot read the file. Another program may have it open.");
        Sleep(kReplaceRetryMs);
    }
}

void remove(const std::string& path)
{
    DeleteFileW(widen(path).c_str());
}

void replace(const std::string& source, const std::string& target)
{
    const std::wstring from = widen(source);
    const std::wstring to = widen(target);
    // Without a backup name, ReplaceFileW can delete the original and then fail to move the new file in.
    const std::wstring backup = to + L".waddle-old";
    for (int attempt = 0; attempt < kReplaceAttempts; ++attempt) {
        const BOOL done = exists(target)
            ? ReplaceFileW(to.c_str(), from.c_str(), backup.c_str(), REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr, nullptr)
            : MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH);
        if (done) {
            DeleteFileW(backup.c_str());
            return;
        }
        const DWORD error = GetLastError();
        // The original already has the backup's name, and nothing took its place. Put it back.
        if (error == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2) MoveFileExW(backup.c_str(), to.c_str(), 0);
        if (!isBusy(error)) break;
        Sleep(kReplaceRetryMs);
    }
    throw MuError(exists(target) ? "Cannot replace the file. Another program may have it open."
                                 : "The new file couldn't be renamed. It's in the same folder, with a name ending in .waddle-tmp.");
}

} // namespace waddle::files
