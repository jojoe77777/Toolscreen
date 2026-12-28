#pragma once

// The build includes this before everything else. The C++ library of macOS has std::to_chars for floating-point numbers since 13.3,
// and std::format does not compile for older systems without it. number_text.cpp brings an own one, which every system uses.
#ifdef __cplusplus
#include <version>
#undef _LIBCPP_AVAILABILITY_TO_CHARS_FLOATING_POINT
#define _LIBCPP_AVAILABILITY_TO_CHARS_FLOATING_POINT
#undef _LIBCPP_AVAILABILITY_HAS_TO_CHARS_FLOATING_POINT
#define _LIBCPP_AVAILABILITY_HAS_TO_CHARS_FLOATING_POINT 1
#endif
