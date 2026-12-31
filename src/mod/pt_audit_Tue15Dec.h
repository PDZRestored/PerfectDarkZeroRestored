// Tue 15 Dec (night job, Part 1): the SWITCH AUDIT, a testing tool. With pdz_test_audit_Tue15Dec empty (the default) nothing here
// does anything. See pt_audit_Tue15Dec.cpp.
#pragma once
#include <cstdint>
#include <vector>

namespace pdz::audit
{
  constexpr uint32_t kMark = 0xFFFFFFF0u; // a mark request with this number is measured (Score), not written as a picture
  void Step(); // every swap
  // The writer thread of a mark: the native frame's R10G10B10A2 texels.
  void Score(const std::vector<uint32_t> &texels, uint32_t width, uint32_t height);
} // namespace pdz::audit
