#include "testing/game_test_mode.h"

// The in-game tests send input and read results through Win32, so macOS has none.
namespace GameTest {

void InitializeFromEnvironment() {}
bool IsEnabled() { return false; }
void StartRunner(platform::WindowHandle) {}
void OnRenderThreadFrame() {}
void Shutdown() {}
void RecordDetachComplete() {}
bool ShouldForceSharedObsFrame() { return false; }

} // namespace GameTest
