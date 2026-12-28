#pragma once

#include <chrono>

std::chrono::duration<double, std::milli> LimitFrameRate(int targetFPS);
