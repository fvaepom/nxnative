#pragma once
#include <stdint.h>

// Lower SPIR-V 64-bit integer (OpCapability Int64 / OpTypeInt 64) instructions to 32-bit uvec2
// arithmetic so GPUs without VkPhysicalDeviceFeatures::shaderInt64 (e.g. Maleoon 935) can compile
// PhysicalStorageBuffer64 / raw-global-memory shaders.
//
// Returns 1 if the module was modified (*pw / *pnw updated; old *pw freed if reallocated),
// 0 if no Int64 capability/types were present or lowering was skipped safely.
int spv_lower_int64(uint32_t **pw, uint32_t *pnw);
