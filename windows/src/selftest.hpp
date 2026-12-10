// On-target verification: runs the D3D11 engine on the analytic test scenes and
// compares it with the CPU reference (the same checks tests/test_vk.cpp runs on
// Vulkan), then benchmarks the GPU. Run it on the PC that will play:
//   AeroFrameGen.exe --selftest      (or the "Self-test" button)
#pragma once
#include <string>

namespace afgw {
// Returns true when every check passed; `report` gets a readable log.
bool run_selftest(std::string& report);
}
