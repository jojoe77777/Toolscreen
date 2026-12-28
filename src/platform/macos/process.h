#pragma once

#include <string>
#include <vector>

namespace platform::macos {

// One line in which HideAccountArguments finds every value: quotes arguments that need it, and no argument breaks the line.
std::wstring JoinArguments(const std::vector<std::wstring>& arguments);

} // namespace platform::macos
