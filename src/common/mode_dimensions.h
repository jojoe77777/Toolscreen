#pragma once

struct Config;
struct EyeZoomConfig;
struct MirrorRenderConfig;
struct ModeConfig;

void RecalculateModeDimensions();
void RecalculateModeDimensions(Config& config, int screenW, int screenH);
int GetRelativeOffset(float relative, int screenSize);
// Updates the pixel positions of mirrors and mirror groups that are placed with percentages.
void ResolveRelativePosition(MirrorRenderConfig& output, int screenW, int screenH);
void ResolveRelativePositions(Config& config, int screenW, int screenH);
// The place of the zoomed picture next to an EyeZoom mode of this width
void SetAutomaticEyeZoomPlacement(EyeZoomConfig& zoom, int modeWidth, int screenW, int screenH);
// Whether the custom place is still the one of a new profile, which is written before the game has a window.
bool HasDefaultEyeZoomPlacement(const EyeZoomConfig& zoom);
bool SyncPreemptiveModeFromEyeZoom(Config& config);
int ResolveModeDisplayWidth(const ModeConfig& mode, int screenW, int screenH);
int ResolveModeDisplayHeight(const ModeConfig& mode, int screenW, int screenH);