#pragma once
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

inline constexpr char ExpectedGameHash[] = "c7f1b6067f1099515618b36a66eecc77638d69e2e832ff0fcb884c0799afdc4b";
inline constexpr char ExpectedMetadataHash[] = "5539c3b419cdaa4bbafcc4b06fdf80f08ea366ce41fffc17d95c379d20d177fd";
std::string FileHash(const std::filesystem::path& path);
std::filesystem::path ModulePath(HMODULE module);
// The pinned client: both fingerprints are the ones this build was made for.
bool SupportedClient(const std::filesystem::path& exe);
// A Dofus client with its runtime files, pinned or not: the module decides how
// it reads it (core/compat.hpp) and installs only what it finds there.
bool LoadableClient(const std::filesystem::path& exe);
std::filesystem::path StartupStatusPath(const std::filesystem::path& folder, DWORD pid);
void WriteStartupStatus(const std::filesystem::path& folder, DWORD pid, const std::string& status);
std::string ReadStartupStatus(const std::filesystem::path& folder, DWORD pid);
struct Handle {
    HANDLE value = nullptr;
    explicit Handle(HANDLE h = nullptr) : value(h) {}
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
};
