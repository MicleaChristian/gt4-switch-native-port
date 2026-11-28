#include "gt4_switch.hpp"

#include <algorithm>
#include <system_error>

namespace gt4::switch_app {

std::filesystem::path resolve_app_directory() {
  std::error_code error;
  const std::filesystem::path cwd = std::filesystem::current_path(error);
  // NX-2026-11-27-CJ: a PC emulator starts the program with the SD card root as the current
  // directory, not the program's own folder. When the current directory holds no ISO and
  // sdmc:/switch/GT4 does, use that folder (on the console the current directory is the program's
  // folder and holds the ISO, so nothing changes there).
  if (!error && !cwd.empty()) {
    const std::filesystem::path fallback("sdmc:/switch/GT4");
    if (find_isos_in(cwd).empty() && !find_isos_in(fallback).empty()) return fallback;
    return cwd;
  }
  return std::filesystem::path("sdmc:/switch/gt4recomp");
}

std::vector<std::filesystem::path> find_isos_in(const std::filesystem::path &directory) {
  std::vector<std::filesystem::path> out;
  std::error_code error;
  if (!std::filesystem::is_directory(directory, error)) return out;
  for (const auto &entry : std::filesystem::directory_iterator(directory, error)) {
    if (error) break;
    if (!entry.is_regular_file(error)) continue;
    const auto ext = entry.path().extension().string();
    if (ext == ".iso" || ext == ".ISO") out.push_back(entry.path());
  }
  std::sort(out.begin(), out.end());
  return out;
}

} // namespace gt4::switch_app
