#pragma once

#import <Foundation/Foundation.h>

#include "platform/macos/window_stream.h"

#include <cstdint>

// What WindowStream needs from its two ways to capture. Every method except the last two runs on the stream queue.
@protocol ToolscreenWindowSource <NSObject>
- (void)start;
- (void)stop;
- (void)applySettings:(const platform::macos::WindowStreamSettings&)settings;
- (void)endWithState:(platform::macos::WindowStreamState)state;
- (platform::macos::WindowStreamState)currentState;
- (std::uint64_t)currentWindowSize; // Width in the upper half
@end

// Asks for a picture again and again. For systems without ScreenCaptureKit, and for windows of this process where ScreenCaptureKit
// would need the Screen Recording permission for them.
@interface ToolscreenWindowPolling : NSObject <ToolscreenWindowSource>
- (instancetype)initWithWindow:(CGWindowID)window
                      settings:(const platform::macos::WindowStreamSettings&)settings
                       handler:(platform::macos::WindowStream::FrameHandler)handler
                         queue:(dispatch_queue_t)queue;
@end
