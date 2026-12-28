#pragma once

#include "platform/ui_support.h"

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
// Shows the settings the way a system with these features does. Null goes back to Windows.
void SetUiFeaturesForTest(const platform::UiFeatures* features);
#endif
