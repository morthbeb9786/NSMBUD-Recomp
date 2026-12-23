// The picture scalers (patch 283).  The game draws its picture at a fixed size (720p or 1080p); the window is usually bigger, and a plain
// stretch looks soft.  These compute-shader scalers run on the finished picture just before it goes to the screen:
//   Standard  the old smooth stretch (one blit),  Sharp  Catmull-Rom bicubic,  AMD FSR 1.0  EASU upscale + RCAS sharpen (MIT licence).
// They only look at the picture, so nothing the game draws can change.  If anything fails to start they switch themselves off and the plain blit is used.
#pragma once
#include <cstdint>

enum ScalerMode { SCALER_STANDARD = 0, SCALER_SHARP = 1, SCALER_FSR1 = 2, SCALER_COUNT = 3 };

int  upscale_mode();
bool upscale_aa();                 // patch 292: edge anti-aliasing (a pass over the game picture before the scaler); on by default
void upscale_set_aa(bool on);
void upscale_set_mode(int m);
const char* upscale_name(int m);
// true when the chosen scaler (or the anti-aliasing) will really run for this picture (the scaler does nothing when the window picture is not bigger than the game picture)
bool upscale_will_run(uint32_t outW, uint32_t outH, uint32_t srcW, uint32_t srcH);
// Records the scaling into the frame command buffer and copies the result into the window image (which must be in TRANSFER_DST layout).
// srcView must be a 2D view of the game picture in SHADER_READ_ONLY layout.  Returns false (having drawn nothing) if it could not.
bool upscale_record(void* cb, void* srcView, uint32_t texW, uint32_t texH, int32_t cx, int32_t cy, uint32_t cw, uint32_t ch,
                    void* dstImage, int32_t x, int32_t y, uint32_t w, uint32_t h, bool flipY);
