#pragma once
#include <stdint.h>
// Software decoder for ASTC (LDR, 2D) textures.
// Decodes one block of 16 bytes into bw*bh RGBA8 pixels.  Returns false when the block was HDR or not valid
// (the pixels are then magenta).
bool astc_decode_block(const uint8_t* block16, int bw, int bh, uint8_t* rgba);
// Decodes a whole picture: `blocks` holds ceil(w/bw)*ceil(h/bh) blocks in row-major order; `rgba` receives w*h pixels.
// Returns the number of blocks that were not valid; `firstBad` (when given) receives the index of the first such block, `zeroBad` the number of those that were all zero bytes (memory the game had not filled in yet).
uint32_t astc_decode_image(const uint8_t* blocks, uint32_t w, uint32_t h, int bw, int bh, uint8_t* rgba, uint32_t* firstBad = nullptr, uint32_t* zeroBad = nullptr);
