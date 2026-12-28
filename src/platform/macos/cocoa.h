#pragma once

// Include this first in each Objective-C++ file, in place of Cocoa/Cocoa.h and before any header of Toolscreen. AppKit brings
// OpenGL/gltypes.h, and GLEW stops the build when it comes second. common/utils.h and platform/gl_platform.h include GLEW.
#ifndef GLEW_STATIC
#define GLEW_STATIC
#endif
#ifndef GLEW_NO_GLU
#define GLEW_NO_GLU
#endif
#include <GL/glew.h>

#import <Cocoa/Cocoa.h>
