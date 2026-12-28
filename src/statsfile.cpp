// SPDX-License-Identifier: MIT
#include "statsfile.hpp"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace deblends {

namespace {

constexpr char kMagic[8] = {'D', 'B', 'L', 'S', 'T', 'A', 'T', '1'};

struct Record {
  uint8_t blendMin, blendMax, diffMax, unused;
  uint8_t motion[8];
};
static_assert(sizeof(Record) == 12);

std::filesystem::path toPath(const std::string& path) {
#if defined(_WIN32)
  return std::filesystem::path(widePath(path, CP_ACP));
#else
  return std::filesystem::path(path);
#endif
}

std::filesystem::path temporaryFor(const std::filesystem::path& target) {
  auto temporary = target;
  temporary += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
  return temporary;
}

}  // namespace

#if defined(_WIN32)
std::wstring widePath(const std::string& path, unsigned codePage) {
  if (path.empty()) return {};
  for (const unsigned page : {static_cast<unsigned>(CP_UTF8), codePage}) {
    const int length = static_cast<int>(path.size());
    const int size = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, path.data(), length, nullptr, 0);
    if (size <= 0) continue;
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, path.data(), length, wide.data(), size);
    return wide;
  }
  throw std::runtime_error("statsfile is neither UTF-8 nor in the code page of the system");
}
#endif

bool canWriteStats(const std::string& path) {
  const auto temporary = temporaryFor(toPath(path));
  const bool created = std::ofstream(temporary, std::ios::binary | std::ios::trunc).is_open();
  std::error_code ignored;
  std::filesystem::remove(temporary, ignored);
  return created;
}

bool readStats(const std::string& path, const StatsKey& key, std::vector<FrameStats>& stats) {
  std::ifstream in(toPath(path), std::ios::binary);
  char magic[sizeof(kMagic)];
  StatsKey found;
  if (!in.read(magic, sizeof(magic)) || std::memcmp(magic, kMagic, sizeof(magic)) != 0) return false;
  if (!in.read(reinterpret_cast<char*>(&found), sizeof(found)) || std::memcmp(&found, &key, sizeof(key)) != 0) return false;
  std::vector<Record> records(static_cast<size_t>(key.frames));
  if (!in.read(reinterpret_cast<char*>(records.data()), static_cast<std::streamsize>(records.size() * sizeof(Record)))) return false;
  if (in.peek() != std::ifstream::traits_type::eof()) return false;
  stats.clear();
  stats.reserve(records.size());
  for (const Record& r : records) {
    FrameStats s{r.blendMin, r.blendMax, r.diffMax, 0};
    std::memcpy(&s.motion, r.motion, sizeof(s.motion));
    stats.push_back(s);
  }
  return true;
}

bool writeStats(const std::string& path, const StatsKey& key, const std::vector<FrameStats>& stats) {
  const auto target = toPath(path);
  const auto temporary = temporaryFor(target);
  std::error_code error;
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out.write(kMagic, sizeof(kMagic));
    out.write(reinterpret_cast<const char*>(&key), sizeof(key));
    for (const FrameStats& s : stats) {
      Record r{static_cast<uint8_t>(s.blendMin), static_cast<uint8_t>(s.blendMax), static_cast<uint8_t>(s.diffMax), 0, {}};
      std::memcpy(r.motion, &s.motion, sizeof(s.motion));
      out.write(reinterpret_cast<const char*>(&r), sizeof(r));
    }
    out.close();
    if (!out) {
      std::filesystem::remove(temporary, error);
      return false;
    }
  }
  std::filesystem::rename(temporary, target, error);
  if (!error) return true;
  std::error_code ignored;
  std::filesystem::remove(temporary, ignored);
  return false;
}

}  // namespace deblends
