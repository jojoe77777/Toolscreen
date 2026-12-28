#pragma once

#ifndef GLEW_STATIC
#define GLEW_STATIC
#endif
#include <GL/glew.h>
#include <atomic>

// The picture that OBS records instead of the frame. The compose pass publishes it, the virtual camera and the
// redirect of platform/gl_capture.h read it.

extern std::atomic<bool> g_obsOverrideEnabled;
extern std::atomic<GLuint> g_obsOverrideTexture;
extern std::atomic<int> g_obsOverrideWidth;
extern std::atomic<int> g_obsOverrideHeight;

// Set the override texture published by the synchronous OBS compose path.
void SetObsOverrideTexture(GLuint texture, int width, int height);

struct PublishedObsTexture {
    GLuint texture = 0;
    int width = 0;
    int height = 0;
    GLsync producerFence = nullptr;
};
// False when nothing is published.
bool GetPublishedObsTexture(PublishedObsTexture& published);

// The producer and OBS capture may run in different shared OpenGL contexts.
// Protect each published texture both ways: the consumer waits for the
// producer's writes, and the producer waits before reusing a texture that OBS
// has just sampled.
void WaitForObsOverrideTextureConsumer(GLuint texture);
void PublishObsOverrideConsumerFence(GLuint texture);

void ClearObsOverride();

// OBS took a frame. The target frame rate follows from the time between them.
void RecordObsGameCaptureSample();
int GetObsTargetFramerate();

void EnableObsOverride();
