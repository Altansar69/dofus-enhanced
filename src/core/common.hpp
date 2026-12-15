#pragma once
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

inline constexpr char ExpectedGameHash[] = "76ce9df3aa273fb2066f86b08f542f2508a6f63ca31c29b7b994123145f67118";
inline constexpr char ExpectedMetadataHash[] = "cd7d5c5b5992ede5a3eafef9a2ed63a0d196e7a4b6bf77116b56acce82f86d70";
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
