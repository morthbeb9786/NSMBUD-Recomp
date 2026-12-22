// Maxwell shader machine code -> SPIR-V
#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
namespace mx {
enum class Stage { Vertex, Fragment };
struct XlateInfo {
    uint32_t input_mask = 0;          // guest generic input locations read
    uint32_t output_mask = 0;         // guest generic output locations written
    uint32_t flat_mask = 0;           // fragment inputs interpolated 'constant'
    uint32_t noperspective_mask = 0;  // fragment inputs interpolated 'pass' (no perspective)
    uint32_t tex_mask = 0;            // bit per texture index sampled
    uint32_t tex_array_mask = 0;      // those of them that are 2D arrays
    uint32_t tex_depth_mask = 0;      // those of them that are sampled with a depth comparison (shadow maps)
    bool uses_global_memory = false;  // needs buffer device address (PhysicalStorageBuffer64)
    uint32_t cbufs_used = 0;          // bit per constant-buffer index
    uint32_t cbuf_extent[32] = {0};   // bytes of each constant buffer the shader reads (highest offset + 4)
    bool approximate = false;         // used an instruction that is only approximated (texture size queries)
};
// code: Maxwell code starting at the first scheduling word (data + 0x80 in an NVN shader image)
bool translate(const uint8_t* code, size_t size, Stage stage, std::vector<uint32_t>& spv, XlateInfo& info, std::string& err);
void list_ops(const uint8_t* code, size_t n, std::vector<std::string>& lines);
}
