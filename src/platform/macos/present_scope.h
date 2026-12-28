#pragma once

#include <atomic>
#include <chrono>
#include <thread>

// Marks a thread as being inside a present wrapper, or at work on a Vulkan frame. glfwSwapBuffers and SDL_GL_SwapWindow end in
// -[NSOpenGLContext flushBuffer], which can have a wrapper too, so only the outermost one draws. The exit code waits for threads that
// are still drawing.
namespace platform::macos {

class PresentScope {
  public:
    PresentScope() { Enter(); }
    ~PresentScope() { Leave(); }
    PresentScope(const PresentScope&) = delete;
    PresentScope& operator=(const PresentScope&) = delete;

    // Check g_isShuttingDown after this, not before. Otherwise WaitForOtherPresents can miss the thread.
    static void Enter() {
        if (depth++ > 0) return;
        activeThreads.fetch_add(1);
        frameCount.fetch_add(1, std::memory_order_relaxed);
    }
    static void Leave() {
        if (--depth == 0) activeThreads.fetch_sub(1);
    }

    bool IsOutermost() const { return depth == 1; }
    static int GetFrameCount() { return frameCount.load(std::memory_order_relaxed); }

    // Set g_isShuttingDown first. False after the timeout. Does not wait for the calling thread's own present.
    static bool WaitForOtherPresents(std::chrono::milliseconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (activeThreads.load() > (depth > 0 ? 1 : 0)) {
            if (std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }

  private:
    inline static constinit std::atomic<int> activeThreads{ 0 };
    inline static constinit std::atomic<int> frameCount{ 0 };
    inline static constinit thread_local int depth = 0;
};

} // namespace platform::macos
