#pragma once

// gir's C++ API over its C API, whose headers stay reachable as gir/gir.h
// gir/vulkan.hpp adds the Vulkan driver, and gir/webgpu.hpp the WebGPU one

#include "gir/allocator.hpp"
#include "gir/base.hpp"
#include "gir/context.hpp"
#include "gir/driver.hpp"
#include "gir/generated.hpp"
#include "gir/module.hpp"
#include "gir/pipeline.hpp"
#include "gir/types.hpp"
