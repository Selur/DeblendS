// SPDX-License-Identifier: MIT
// The path of the statistics file on Windows: UTF-8, else the code page, else an error.
#include <cstdio>
#include <stdexcept>
#include <string>

#include "statsfile.hpp"

int main() {
#if defined(_WIN32)
  using deblends::widePath;
  const std::wstring expected = L"st\u00e4ts.bin";
  int failures = 0;
  const auto check = [&](const char* name, bool good) {
    std::printf("%s %s\n", good ? "ok  " : "FAIL", name);
    failures += !good;
  };
  check("UTF-8", widePath("st\xC3\xA4ts.bin", 1252) == expected);
  check("code page 1252", widePath("st\xE4ts.bin", 1252) == expected);
  check("plain", widePath("stats.bin", 1252) == L"stats.bin");
  check("empty", widePath("", 1252).empty());
  bool thrown = false;
  try {
    widePath("st\xE4ts.bin", 65001);
  } catch (const std::runtime_error&) {
    thrown = true;
  }
  check("neither", thrown);
  return failures ? 1 : 0;
#else
  return 0;
#endif
}
