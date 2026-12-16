#pragma once
#include <filesystem>

namespace crash_log {
// Must precede SDL, game assets, and worker construction. Explicit directory is
// reserved for component tests; shipped builds use the Windows user data path.
void install(const char* build_id,const std::filesystem::path& directory={});
void event(const char* kind,const char* message) noexcept;
void snapshot(const char* reason) noexcept;
void finish(int exit_code) noexcept;
const std::filesystem::path& directory();
}
