#pragma once

#include "platform/resource.h"

#include <cstddef>
#include <span>

namespace platform {

// A file built into Toolscreen. id is one of the IDR_ numbers. Empty when it is missing. The bytes stay valid until exit.
std::span<const unsigned char> GetEmbeddedResource(int id);

} // namespace platform
