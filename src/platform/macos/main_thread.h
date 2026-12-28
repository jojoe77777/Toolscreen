#pragma once

#include <functional>

// Work for AppKit's main thread. In every version that uses GLFW or SDL3 it is also the game's render and event thread.
namespace platform::macos {

bool IsMainThread();

// Any thread. Runs the task after the next event pump of the game, never inside this call, also when the caller is on the
// main thread. Tasks keep their order. A game that waits for events wakes up.
// LWJGL 2 has no pump that Toolscreen sees, so there the main dispatch queue runs the task.
void RunOnMainThread(std::function<void()> task);

// Main thread, from the pump wrappers after the real call returned. Runs the tasks that are waiting at this moment. A task
// that they add waits for the next pump. A nested call does nothing. Logs what a task throws and goes on with the next one.
void DrainMainThreadTasks();

} // namespace platform::macos
