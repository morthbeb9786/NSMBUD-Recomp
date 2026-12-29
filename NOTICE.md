# Third-party software

This project's own code is under the MIT licence (see LICENSE). It uses or ships the following. Each keeps its own licence; the licence texts that came with them are
in `licenses/` and `third_party/` or travel with the setup download. Check the original projects for the authoritative terms.

| Component | Used for | Licence |
|---|---|---|
| AMD FidelityFX Super Resolution 1.0 (`tools/shaders/ffx_a.h`, `ffx_fsr1.h`) | picture upscaling | MIT (`licenses/FidelityFX-FSR-LICENSE.txt`) |
| SDL2 (`SDL2.dll`, setup download only) | PlayStation and Switch Pro pad input | zlib (`licenses/SDL2-LICENSE.txt`) |
| Kenney "Input Prompts" 1.5, Xbox button pictures (baked into `runtime/btnicons_data.h`) | controller button pictures | CC0 1.0 (public domain), www.kenney.nl (`licenses/Buttons-third-party.txt`) |
| bcdec (`runtime/bcdec.h`) by Sergii "iOrange" Kudlai | decoding the game's own picture format at run time | MIT or Unlicense (the licence text is at the end of the file) |
| Khronos Vulkan headers (`third_party/vulkan`) | graphics | see `third_party/vulkan/LICENSE.md` |
| capstone, anyhow, csv, sha2 (Rust crates) | the translation tools | BSD-3-Clause / MIT / Apache-2.0 (see each crate) |
| hactool (setup download only; the program and its licence text, never keys) | unpacking the game file you provide | ISC |
| LLVM-MinGW toolchain, clang and lld (setup download only) | compiling the game on your PC | Apache-2.0 with LLVM exceptions; mingw-w64 licences |
| Ninja (setup download only) | running the build | Apache-2.0 |

# Not included, and not licensed by this project

The supported game's code, art, music, names and logos belong to its owner. This project contains no game data and no game artwork. The names of system functions that the game calls
(`runtime/import_names.cpp`) are interface names only.
