// (Thu 17 Dec, speed) maps and sets whose keys are hashes already (a piece's XXH3 key, a program's hash). The library hashes a
// 64-bit key byte by byte (eight dependent multiplies); the path tracer asks these maps about ten times for every piece of the
// traced scene and every draw, so that was a good part of a millisecond a frame. Same maps, same answers.
#pragma once
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace pdz::native
{
  struct KeyHash
  {
    size_t operator()(uint64_t k) const noexcept { return size_t(k ^ (k >> 32)); }
  };
  template <class V>
  using KeyMap = std::unordered_map<uint64_t, V, KeyHash>;
  using KeySet = std::unordered_set<uint64_t, KeyHash>;
} // namespace pdz::native
