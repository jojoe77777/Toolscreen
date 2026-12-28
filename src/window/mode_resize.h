#pragma once

#include <string>

// The size the game is told after its window really got the client size. False: no mode, or no usable size.
bool GetModeSizeForRealResize(const std::string& modeId, int clientWidth, int clientHeight, int& width, int& height);
