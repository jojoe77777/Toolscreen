#pragma once

#include <Windows.h>

#include <cstddef>

inline constexpr ULONG_PTR kToolscreenInjectedExtraInfo = (ULONG_PTR)0x5453434E;
inline constexpr ULONG_PTR kToolscreenMenuMaskExtraInfo = (ULONG_PTR)0x54534D4B;
inline constexpr WORD kToolscreenMenuMaskVk = 0xFF;

bool SendMenuMaskKeyTap();

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void ResetSyntheticRebindKeyEventsForTest();
size_t GetSyntheticRebindKeyEventCountForTest();
bool GetSyntheticRebindKeyEventForTest(size_t index, UINT& outScanCodeWithFlags, bool& outKeyDown);
#endif
