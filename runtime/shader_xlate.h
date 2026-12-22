// Live translation of the game's Maxwell shaders to SPIR-V (called when the game hands shaders to a program).
#pragma once
#include "host.h"
#include <vector>
#include <cstdint>
struct XlatedShader { bool translated = false; bool ok = false; bool fragment = false; std::vector<uint32_t> spv; uint32_t code = 0, size = 0; std::string err;
                     uint32_t cbufs = 0, tex = 0, texArray = 0, texDepth = 0, inputs = 0; bool globalMem = false; uint32_t cbExtent[32] = {0}; uint32_t c1 = 0; };
void shader_program_set(Ctx* c);                        // nvnProgramSetShaders(program, count, NVNshaderData*)
const XlatedShader* shader_lookup(uint32_t control);    // by the shader's control-section address; translates on first use
extern bool g_xlate_all;                                // --xlate-all: translate every shader as soon as it is registered (for testing)
void shader_program_stages(uint32_t program, uint32_t* vertexCtl, uint32_t* fragmentCtl);   // the shaders nvnProgramSetShaders gave this program
void shader_stats(uint32_t* ok, uint32_t* failed);
