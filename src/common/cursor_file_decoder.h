#pragma once

#include <string>
#include <vector>

struct CursorFileImage {
    std::vector<unsigned char> bgra;       // Top row first, straight alpha
    std::vector<unsigned char> invertBgra; // White where the cursor inverts the screen. Empty when it does not.
    int width = 0;
    int height = 0;
    int hotspotX = 0; // The centre for an icon
    int hotspotY = 0;
};

// Reads a .cur or .ico file and scales the image that fits best to size x size pixels. error is English text for the log.
// Windows itself uses LoadImage.
bool DecodeCursorFile(const std::vector<unsigned char>& file, int size, CursorFileImage& image, std::string& error);
