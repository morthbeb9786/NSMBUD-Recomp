// Maxwell (GM20B / SM53, Tegra X1) shader machine code -> SPIR-V translator.
// Written from the public envytools instruction tables and the documented SASS behaviour.
// Standalone: no dependency on anything but the C++ standard library.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <stdexcept>
#include <functional>
#include <algorithm>
#include "mxspv.h"

namespace mx {

struct TabRow { uint64_t v, m; const char* n; };
#include "mx_table.inc"

static const char* find_op(uint64_t w) {
    for (const auto& r : kTab) if ((w & r.m) == r.v) return r.n;
    return nullptr;
}

bool g_allow_truncated = false;   // test aid: treat the end of data as an exit
struct Unsupported : std::runtime_error { using std::runtime_error::runtime_error; };
#define UNSUP(...) do { char _b[200]; snprintf(_b, sizeof _b, __VA_ARGS__); throw Unsupported(_b); } while (0)

// ------------------------------------------------------------------ SPIR-V module builder
enum { // opcodes used
    OpExtInstImport = 11, OpMemoryModel = 14, OpEntryPoint = 15, OpExecutionMode = 16, OpCapability = 17,
    OpTypeVoid = 19, OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeArray = 28,
    OpTypeStruct = 30, OpTypePointer = 32, OpTypeFunction = 33,
    OpConstantTrue = 41, OpConstantFalse = 42, OpConstant = 43, OpConstantComposite = 44,
    OpTypeLongPlaceholder = 0, OpFunction = 54, OpFunctionEnd = 56, OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65,
    OpDecorate = 71, OpMemberDecorate = 72,
    OpCompositeConstruct = 80, OpCompositeExtract = 81,
    OpConvertFToS = 110, OpConvertFToU = 109, OpConvertSToF = 111, OpConvertUToF = 112, OpBitcast = 124,
    OpSNegate = 126, OpFNegate = 127, OpIAdd = 128, OpFAdd = 129, OpISub = 130, OpFSub = 131, OpIMul = 132,
    OpFMul = 133, OpUDiv = 134, OpFDiv = 136,
    OpLogicalOr = 166, OpLogicalAnd = 167, OpLogicalNot = 168, OpLogicalEqual = 164, OpLogicalNotEqual = 165,
    OpSelect = 169, OpIEqual = 170, OpINotEqual = 171, OpUGreaterThan = 172, OpSGreaterThan = 173,
    OpUGreaterThanEqual = 174, OpSGreaterThanEqual = 175, OpULessThan = 176, OpSLessThan = 177,
    OpULessThanEqual = 178, OpSLessThanEqual = 179,
    OpFOrdEqual = 180, OpFUnordEqual = 181, OpFOrdNotEqual = 182, OpFUnordNotEqual = 183, OpFOrdLessThan = 184,
    OpFUnordLessThan = 185, OpFOrdGreaterThan = 186, OpFUnordGreaterThan = 187, OpFOrdLessThanEqual = 188,
    OpFUnordLessThanEqual = 189, OpFOrdGreaterThanEqual = 190, OpFUnordGreaterThanEqual = 191,
    OpShiftRightLogical = 194, OpShiftRightArithmetic = 195, OpShiftLeftLogical = 196,
    OpBitwiseOr = 197, OpBitwiseXor = 198, OpBitwiseAnd = 199, OpNot = 200,
    OpBitFieldSExtract = 202, OpBitFieldUExtract = 203, OpIsNan = 156, OpUConvert = 113, OpConvertUToPtr = 120, OpExtension = 10, OpSampledImage = 86, OpImageSampleImplicitLod = 87, OpImageSampleDrefImplicitLod = 89, OpImageSampleDrefExplicitLod = 90, OpImageSampleExplicitLod = 88, OpTypeImage = 25, OpTypeSampledImage = 27,
    OpLoopMerge = 246, OpSelectionMerge = 247, OpLabel = 248, OpBranch = 249, OpBranchConditional = 250,
    OpSpecConstant = 50, OpSwitch = 251, OpKill = 252, OpReturn = 253, OpExtInst = 12,
};
enum { SC_Input = 1, SC_Uniform = 2, SC_Output = 3, SC_Function = 7 };
// GLSL.std.450
enum { G_FAbs = 4, G_Floor = 8, G_Ceil = 9, G_Trunc = 3, G_RoundEven = 2, G_Sin = 13, G_Cos = 14, G_Exp2 = 29, G_Log2 = 30,
       G_Sqrt = 31, G_InverseSqrt = 32, G_FMin = 37, G_FMax = 40, G_FClamp = 43, G_Fma = 50, G_UMin = 38, G_UMax = 41 };

struct Mod {
    uint32_t nid = 1;
    std::vector<uint32_t> caps, exts, memm, entry, execm, ann, types, fn;
    std::map<std::string, uint32_t> memo;
    uint32_t id() { return nid++; }
    static void put(std::vector<uint32_t>& v, uint16_t op, std::initializer_list<uint32_t> ops) {
        v.push_back((uint32_t(ops.size() + 1) << 16) | op);
        for (auto x : ops) v.push_back(x);
    }
    uint32_t memoize(const std::string& key, std::vector<uint32_t>& sec, uint16_t op, bool hasType,
                                          uint32_t type, std::initializer_list<uint32_t> ops) {
        auto it = memo.find(key);
        if (it != memo.end()) return it->second;
        uint32_t r = id();
        memo[key] = r;
        std::vector<uint32_t> w;
        if (hasType) { w.push_back(type); }
        w.push_back(r);
        for (auto x : ops) w.push_back(x);
        sec.push_back((uint32_t(w.size() + 1) << 16) | op);
        for (auto x : w) sec.push_back(x);
        return r;
    }
};

static std::vector<uint32_t> str_words(const char* s) {
    std::vector<uint32_t> w;
    size_t n = strlen(s) + 1;
    w.resize((n + 3) / 4, 0);
    memcpy(w.data(), s, n);
    return w;
}

// ------------------------------------------------------------------ translator
struct Insn { uint64_t w; uint32_t addr; const char* op; };

struct Xl {
    Mod m;
    Stage stage;
    std::vector<Insn> ins;
    bool cfg = false;
    uint32_t tvoid{}, tbool{}, tu{}, ti{}, tf{}, tv4f{}, tfn{}, gl{};
    uint32_t regVar[256]{}, predVar[8]{};
    int nregs = 0;
    std::map<int, uint32_t> inVars, outVars;      // location -> variable (vec4)
    uint32_t posOut = 0, fragCoordIn = 0, vtxIdVar = 0, instIdVar = 0;
    std::map<uint32_t, uint32_t> cbVars;
    std::map<int, uint32_t> texVars;          // cbuf index -> variable
    std::vector<uint32_t> iface;
    std::vector<uint32_t> body, vars;             // current function body and its variables
    bool terminated = false;
    bool needImgQuery = false;
    uint32_t swMerge = 0, loopMerge = 0;
    uint32_t ccVar[4] = {0, 0, 0, 0};   // condition code flags: carry, zero, sign, overflow
    uint32_t pcVar = 0, ssyStack = 0, ssySp = 0, mainId = 0;
    std::map<uint32_t, int> blockOf;              // byte address -> block index
    std::vector<uint32_t> blockLabel;
    int curBlock = 0;
    XlateInfo* info;

    // ---- type and constant helpers
    uint32_t ptr(int sc, uint32_t t) {
        return m.memoize("p" + std::to_string(sc) + "_" + std::to_string(t), m.types, OpTypePointer, false, 0, {(uint32_t)sc, t});
    }
    uint32_t cu(uint32_t v) { return m.memoize("cu" + std::to_string(v), m.types, OpConstant, true, tu, {v}); }
    uint32_t ci(int32_t v) { return m.memoize("ci" + std::to_string(v), m.types, OpConstant, true, ti, {(uint32_t)v}); }
    uint32_t cfb(uint32_t bits) { return m.memoize("cf" + std::to_string(bits), m.types, OpConstant, true, tf, {bits}); }
    uint32_t cf(float f) { uint32_t b; memcpy(&b, &f, 4); return cfb(b); }
    uint32_t cbool(bool v) {
        return m.memoize(v ? "ct" : "cfalse", m.types, v ? OpConstantTrue : OpConstantFalse, true, tbool, {});
    }
    uint32_t emit(uint16_t op, uint32_t type, std::initializer_list<uint32_t> ops) {
        uint32_t r = m.id();
        std::vector<uint32_t> w{type, r};
        for (auto x : ops) w.push_back(x);
        body.push_back((uint32_t(w.size() + 1) << 16) | op);
        for (auto x : w) body.push_back(x);
        return r;
    }
    void emit0(uint16_t op, std::initializer_list<uint32_t> ops) { Mod::put(body, op, ops); }
    void label(uint32_t l) { emit0(OpLabel, {l}); terminated = false; }
    void branch(uint32_t t) { emit0(OpBranch, {t}); terminated = true; }
    void cbranch(uint32_t c, uint32_t t, uint32_t f) { emit0(OpBranchConditional, {c, t, f}); terminated = true; }
    uint32_t ext(uint32_t type, uint32_t inst, std::initializer_list<uint32_t> args) {
        uint32_t r = m.id();
        std::vector<uint32_t> w{type, r, gl, inst};
        for (auto x : args) w.push_back(x);
        body.push_back((uint32_t(w.size() + 1) << 16) | OpExtInst);
        for (auto x : w) body.push_back(x);
        return r;
    }
    uint32_t F(uint32_t u) { return emit(OpBitcast, tf, {u}); }   // uint -> float
    uint32_t U(uint32_t f) { return emit(OpBitcast, tu, {f}); }   // float -> uint
    uint32_t I(uint32_t u) { return emit(OpBitcast, ti, {u}); }
    uint32_t UfromI(uint32_t i) { return emit(OpBitcast, tu, {i}); }

    // ---- guest register / predicate access
    uint32_t rdU(int r) { return r == 255 ? cu(0) : emit(OpLoad, tu, {regVar[r]}); }
    uint32_t rdF(int r) { return F(rdU(r)); }
    void wrU(int r, uint32_t v) { if (r != 255) emit0(OpStore, {regVar[r], v}); }
    void wrF(int r, uint32_t v) { wrU(r, U(v)); }
    uint32_t rdP(int p, bool neg) {
        uint32_t v = p == 7 ? cbool(true) : emit(OpLoad, tbool, {predVar[p]});
        return neg ? emit(OpLogicalNot, tbool, {v}) : v;
    }
    void wrP(int p, uint32_t v) { if (p != 7) emit0(OpStore, {predVar[p], v}); }

    // ---- operand fetch
    static int bits(uint64_t w, int lo, int n) { return (int)((w >> lo) & ((1ull << n) - 1)); }
    uint32_t cbVarFor(uint32_t idx) {
        cbWord(idx, 0, true);
        return cbVars[idx];
    }
    uint32_t cbWord(uint32_t idx, uint32_t off, bool declareOnly = false) {
        auto it = cbVars.find(idx);
        uint32_t v;
        if (it == cbVars.end()) {
            uint32_t uv4 = m.memoize("v4u", m.types, OpTypeVector, false, 0, {tu, 4});
            uint32_t arr = m.memoize("cbarr", m.types, OpTypeArray, false, 0, {uv4, cu(4096)});
            uint32_t st = m.memoize("cbst", m.types, OpTypeStruct, false, 0, {arr});
            if (!m.memo.count("cbdec")) {
                m.memo["cbdec"] = 1;
                Mod::put(m.ann, OpDecorate, {arr, 6, 16});              // ArrayStride 16
                Mod::put(m.ann, OpMemberDecorate, {st, 0, 35, 0});      // Offset 0
                Mod::put(m.ann, OpDecorate, {st, 2});                   // Block
            }
            v = m.id();
            Mod::put(m.types, OpVariable, {ptr(SC_Uniform, st), v, SC_Uniform});
            Mod::put(m.ann, OpDecorate, {v, 34, (uint32_t)(stage == Stage::Fragment ? 1 : 0)});  // DescriptorSet
            Mod::put(m.ann, OpDecorate, {v, 33, idx});                                           // Binding
            cbVars[idx] = v;
            info->cbufs_used |= 1u << idx;
        } else v = it->second;
        if (declareOnly) return 0;
        if (idx < 32 && off + 4 > info->cbuf_extent[idx]) info->cbuf_extent[idx] = off + 4;
        uint32_t pw = ptr(SC_Uniform, tu);
        uint32_t p = emit(OpAccessChain, pw, {v, cu(0), cu(off >> 4), cu((off >> 2) & 3)});
        return emit(OpLoad, tu, {p});
    }
    // B operand as raw uint for the 5c/4c/38 style forms
    uint32_t immI20(uint64_t w) {
        int32_t v = bits(w, 20, 19) | (bits(w, 56, 1) << 19);
        v = (v << 12) >> 12;
        return cu((uint32_t)v);
    }
    uint32_t immF20(uint64_t w) { return cu((uint32_t)(bits(w, 20, 19) << 12) | ((uint32_t)bits(w, 56, 1) << 31)); }
    uint32_t srcB(uint64_t w, bool isFloat) {
        switch (w >> 60) {
            case 5: return rdU(bits(w, 20, 8));
            case 4: return cbWord(bits(w, 34, 5), bits(w, 20, 14) * 4);
            case 3: return isFloat ? immF20(w) : immI20(w);
        }
        UNSUP("srcB form %llx", (unsigned long long)(w >> 56));
    }
    uint32_t mod_(uint32_t v, bool neg, bool abs) {
        if (abs) v = ext(tf, G_FAbs, {v});
        if (neg) v = emit(OpFNegate, tf, {v});
        return v;
    }
    uint32_t sat(uint32_t v) { return ext(tf, G_FClamp, {v, cf(0), cf(1)}); }

    // ---- guest attribute space
    uint32_t inVar(int loc) {
        auto it = inVars.find(loc);
        if (it != inVars.end()) return it->second;
        uint32_t v = m.id();
        Mod::put(m.types, OpVariable, {ptr(SC_Input, tv4f), v, SC_Input});
        Mod::put(m.ann, OpDecorate, {v, 30, (uint32_t)loc});   // Location
        iface.push_back(v);
        inVars[loc] = v;
        info->input_mask |= 1u << loc;
        return v;
    }
    uint32_t outVar(int loc) {
        auto it = outVars.find(loc);
        if (it != outVars.end()) return it->second;
        uint32_t v = m.id();
        Mod::put(m.types, OpVariable, {ptr(SC_Output, tv4f), v, SC_Output});
        Mod::put(m.ann, OpDecorate, {v, 30, (uint32_t)loc});
        iface.push_back(v);
        outVars[loc] = v;
        info->output_mask |= 1u << loc;
        return v;
    }
    uint32_t builtinVar(int sc, int builtin, uint32_t type) {
        uint32_t v = m.id();
        Mod::put(m.types, OpVariable, {ptr(sc, type), v, (uint32_t)sc});
        Mod::put(m.ann, OpDecorate, {v, 11, (uint32_t)builtin});
        iface.push_back(v);
        return v;
    }
    // patch 305 (render scale): the game's big pictures may be made larger than it asked for.  Shaders keep seeing the size the game chose:
    // the pixel position is multiplied by spec constant 2 (1 / scale of the picture being drawn into) and a picture's size by spec constant 3 + its texture number (1 / scale of the picture bound there).
    // Both default to 1, so with the scale at 1x nothing changes.
    uint32_t texScale(int idx) {
        const std::string key = "tscale" + std::to_string(idx); const bool fresh = !m.memo.count(key);
        uint32_t c = m.memoize(key, m.types, OpSpecConstant, true, tf, {0x3f800000u});
        if (fresh) Mod::put(m.ann, OpDecorate, {c, 1, (uint32_t)(3 + idx)});
        return c;
    }
    uint32_t gameSize(uint32_t sz, uint32_t tuv2, int idx) {
        const uint32_t sc = texScale(idx), half = cf(0.5f); uint32_t part[2];
        for (uint32_t i = 0; i < 2; i++) {
            uint32_t f = emit(OpConvertUToF, tf, {emit(OpCompositeExtract, tu, {sz, i})});
            part[i] = emit(OpConvertFToU, tu, {emit(OpFAdd, tf, {emit(OpFMul, tf, {f, sc}), half})});
        }
        return emit(OpCompositeConstruct, tuv2, {part[0], part[1]});
    }
    // read one 32-bit component of a guest input attribute as float bits (uint)
    uint32_t loadAttr(uint32_t addr, int mode) {
        if (addr >= 0x70 && addr <= 0x7c) {
            if (stage != Stage::Fragment) UNSUP("read of position in vertex stage");
            if (!fragCoordIn) fragCoordIn = builtinVar(SC_Input, 15, tv4f);
            uint32_t p = emit(OpAccessChain, ptr(SC_Input, tf), {fragCoordIn, cu((addr - 0x70) / 4)});
            uint32_t fv = emit(OpLoad, tf, {p});
            if (addr < 0x78) {      // x and y: back to the picture size the game chose (patch 305)
                const bool fresh = !m.memo.count("fscale");
                uint32_t ss = m.memoize("fscale", m.types, OpSpecConstant, true, tf, {0x3f800000u});
                if (fresh) Mod::put(m.ann, OpDecorate, {ss, 1, 2});
                fv = emit(OpFMul, tf, {fv, ss});
            }
            return U(fv);
        }
        if ((addr == 0x2fc || addr == 0x2f8) && stage == Stage::Vertex) {
            uint32_t& var = addr == 0x2fc ? vtxIdVar : instIdVar;
            if (!var) { var = builtinVar(SC_Input, addr == 0x2fc ? 42 : 43, ti); }
            return UfromI(emit(OpLoad, ti, {var}));
        }
        if (addr >= 0x80 && addr < 0x280) {
            int loc = (addr - 0x80) / 16, comp = ((addr - 0x80) & 15) / 4;
            uint32_t v = inVar(loc);
            if (stage == Stage::Fragment) {
                if (mode == 2) info->flat_mask |= 1u << loc;
                else if (mode == 0) info->noperspective_mask |= 1u << loc;
            }
            uint32_t p = emit(OpAccessChain, ptr(SC_Input, tf), {v, cu(comp)});
            return U(emit(OpLoad, tf, {p}));
        }
        UNSUP("input attribute 0x%x", addr);
    }
    void storeAttr(uint32_t addr, uint32_t valU) {
        if (addr >= 0x70 && addr <= 0x7c) {
            if (!posOut) posOut = builtinVar(SC_Output, 0, tv4f);
            uint32_t p = emit(OpAccessChain, ptr(SC_Output, tf), {posOut, cu((addr - 0x70) / 4)});
            emit0(OpStore, {p, F(valU)});
            return;
        }
        if (addr >= 0x80 && addr < 0x280) {
            int loc = (addr - 0x80) / 16, comp = ((addr - 0x80) & 15) / 4;
            uint32_t v = outVar(loc);
            uint32_t p = emit(OpAccessChain, ptr(SC_Output, tf), {v, cu(comp)});
            emit0(OpStore, {p, F(valU)});
            return;
        }
        UNSUP("output attribute 0x%x", addr);
    }

    uint32_t tvec(int n) { return m.memoize("vf" + std::to_string(n), m.types, OpTypeVector, false, 0, {tf, (uint32_t)n}); }
    uint32_t tImg(bool arrayed) { return m.memoize(arrayed ? "img2da" : "img2d", m.types, OpTypeImage, false, 0, {tf, 1, 0, arrayed ? 1u : 0u, 0, 1, 0}); }
    uint32_t tSampled(bool arrayed) { return m.memoize(arrayed ? "simg2da" : "simg2d", m.types, OpTypeSampledImage, false, 0, {tImg(arrayed)}); }
    uint32_t tImgSampled(bool arrayed) { return tSampled(arrayed); }
    // a depth picture sampled with a comparison (a shadow map): the image type is marked as a depth image
    uint32_t tImgDepth() { return m.memoize("img2dd", m.types, OpTypeImage, false, 0, {tf, 1, 1, 0u, 0, 1, 0}); }
    uint32_t tSampledDepth() { return m.memoize("simg2dd", m.types, OpTypeSampledImage, false, 0, {tImgDepth()}); }
    uint32_t texVar(int idx, bool arrayed, bool depth = false) {
        auto it = texVars.find(idx);
        if (it != texVars.end()) return it->second;
        uint32_t v = m.id();
        Mod::put(m.types, OpVariable, {ptr(0, depth ? tSampledDepth() : tSampled(arrayed)), v, 0});
        if (depth) info->tex_depth_mask |= 1u << idx;
        Mod::put(m.ann, OpDecorate, {v, 34, (uint32_t)(stage == Stage::Fragment ? 2 : 3)});
        Mod::put(m.ann, OpDecorate, {v, 33, (uint32_t)idx});
        texVars[idx] = v;
        info->tex_mask |= 1u << idx;
        if (arrayed) info->tex_array_mask |= 1u << idx;
        return v;
    }

    // ---- comparison helpers
    uint32_t cmpI(int c, bool sgn, uint32_t a, uint32_t b) {
        switch (c) {
            case 0: return cbool(false);
            case 1: return emit(sgn ? OpSLessThan : OpULessThan, tbool, {a, b});
            case 2: return emit(OpIEqual, tbool, {a, b});
            case 3: return emit(sgn ? OpSLessThanEqual : OpULessThanEqual, tbool, {a, b});
            case 4: return emit(sgn ? OpSGreaterThan : OpUGreaterThan, tbool, {a, b});
            case 5: return emit(OpINotEqual, tbool, {a, b});
            case 6: return emit(sgn ? OpSGreaterThanEqual : OpUGreaterThanEqual, tbool, {a, b});
            default: return cbool(true);
        }
    }
    uint32_t cmpF(int c, uint32_t a, uint32_t b) {
        switch (c) {
            case 0: return cbool(false);
            case 1: return emit(OpFOrdLessThan, tbool, {a, b});
            case 2: return emit(OpFOrdEqual, tbool, {a, b});
            case 3: return emit(OpFOrdLessThanEqual, tbool, {a, b});
            case 4: return emit(OpFOrdGreaterThan, tbool, {a, b});
            case 5: return emit(OpFOrdNotEqual, tbool, {a, b});
            case 6: return emit(OpFOrdGreaterThanEqual, tbool, {a, b});
            case 7: { uint32_t x = emit(OpIsNan, tbool, {a}), y = emit(OpIsNan, tbool, {b});
                      return emit(OpLogicalNot, tbool, {emit(OpLogicalOr, tbool, {x, y})}); }
            case 8: { uint32_t x = emit(OpIsNan, tbool, {a}), y = emit(OpIsNan, tbool, {b});
                      return emit(OpLogicalOr, tbool, {x, y}); }
            case 9: return emit(OpFUnordLessThan, tbool, {a, b});
            case 10: return emit(OpFUnordEqual, tbool, {a, b});
            case 11: return emit(OpFUnordLessThanEqual, tbool, {a, b});
            case 12: return emit(OpFUnordGreaterThan, tbool, {a, b});
            case 13: return emit(OpFUnordNotEqual, tbool, {a, b});
            case 14: return emit(OpFUnordGreaterThanEqual, tbool, {a, b});
            default: return cbool(true);
        }
    }
    uint32_t boolop(int op, uint32_t a, uint32_t b) {
        switch (op) {
            case 0: return emit(OpLogicalAnd, tbool, {a, b});
            case 1: return emit(OpLogicalOr, tbool, {a, b});
            default: return emit(OpLogicalNotEqual, tbool, {a, b});
        }
    }
    uint32_t notb(uint32_t a) { return emit(OpLogicalNot, tbool, {a}); }

    // ---- outputs at exit
    void writeOutputs() {
        if (stage != Stage::Fragment && posOut) {
            // The game's clip space is OpenGL's (depth runs from -w to +w); Vulkan keeps only 0 to w. Remap depth: z' = (z + w) / 2.
            uint32_t pz = emit(OpAccessChain, ptr(SC_Output, tf), {posOut, cu(2)});
            uint32_t pw = emit(OpAccessChain, ptr(SC_Output, tf), {posOut, cu(3)});
            uint32_t z = emit(OpLoad, tf, {pz}), w = emit(OpLoad, tf, {pw});
            uint32_t sum = emit(OpFAdd, tf, {z, w});
            emit0(OpStore, {pz, emit(OpFMul, tf, {sum, cf(0.5f)})});
        }
        if (stage == Stage::Fragment) {
            // Colour target 0 comes from r0..r3 (render target map is applied by the caller via info)
            // fixed-function alpha test: specialisation constants 0 (compare function, NVN numbering) and 1 (reference)
            {
                bool fresh = !m.memo.count("aspec_func");
                uint32_t sf = m.memoize("aspec_func", m.types, OpSpecConstant, true, tu, {8u});
                uint32_t bits; float rf = 0.5f; memcpy(&bits, &rf, 4);
                uint32_t sr = m.memoize("aspec_ref", m.types, OpSpecConstant, true, tf, {bits});
                if (fresh) { Mod::put(m.ann, OpDecorate, {sf, 1, 0}); Mod::put(m.ann, OpDecorate, {sr, 1, 1}); }
                uint32_t a = rdF(3);
                auto is = [&](uint32_t k) { return emit(OpIEqual, tbool, {sf, cu(k)}); };
                auto both = [&](uint32_t k, uint32_t op) { return emit(OpLogicalAnd, tbool, {is(k), emit(op, tbool, {a, sr})}); };
                uint32_t pass = is(8);
                pass = emit(OpLogicalOr, tbool, {pass, both(2, OpFOrdLessThan)});
                pass = emit(OpLogicalOr, tbool, {pass, both(3, OpFOrdEqual)});
                pass = emit(OpLogicalOr, tbool, {pass, both(4, OpFOrdLessThanEqual)});
                pass = emit(OpLogicalOr, tbool, {pass, both(5, OpFOrdGreaterThan)});
                pass = emit(OpLogicalOr, tbool, {pass, both(6, OpFOrdNotEqual)});
                pass = emit(OpLogicalOr, tbool, {pass, both(7, OpFOrdGreaterThanEqual)});
                uint32_t kl = m.id(), mg = m.id();
                emit0(OpSelectionMerge, {mg, 0});
                cbranch(pass, mg, kl);
                label(kl); emit0(OpKill, {}); terminated = true;
                label(mg);
            }
            uint32_t v = outVar(0);
            for (int c = 0; c < 4; c++) {
                uint32_t p = emit(OpAccessChain, ptr(SC_Output, tf), {v, cu(c)});
                emit0(OpStore, {p, rdF(c)});
            }
        }
    }

    // ---- block-address helpers
    static int32_t sext(uint32_t v, int n) { return (int32_t)(v << (32 - n)) >> (32 - n); }
    uint32_t btarg(const Insn& i) {
        uint32_t t = (uint32_t)((int64_t)i.addr + sext(bits(i.w, 20, 24), 24) + 8);
        return t;
    }
    // a branch to a scheduling-word slot just means "start at the instruction after it"
    uint32_t btargN(const Insn& i) { uint32_t t = btarg(i); return (t / 8) % 4 == 0 ? t + 8 : t; }
    int blockIndexFor(uint32_t addr) {
        auto it = blockOf.find(addr);
        if (it == blockOf.end()) UNSUP("branch target 0x%x is not an instruction", addr);
        return it->second;
    }

    // ---- translate one instruction (predicate handled by caller for plain ops)
    void xl(const Insn& in);
    void predicated(const Insn& in);
    void run(const uint8_t* code, size_t n, std::vector<uint32_t>& out);
};

void Xl::predicated(const Insn& in) {
    int p = bits(in.w, 16, 3);
    bool neg = bits(in.w, 19, 1);
    if (p == 7 && !neg) { xl(in); return; }
    if (p == 7 && neg) return;  // never executes
    uint32_t c = rdP(p, neg), thenL = m.id(), mergeL = m.id();
    emit0(OpSelectionMerge, {mergeL, 0});
    cbranch(c, thenL, mergeL);
    label(thenL);
    xl(in);
    if (!terminated) branch(mergeL);
    label(mergeL);
}

void Xl::xl(const Insn& in) {
    const uint64_t w = in.w;
    const char* op = in.op;
    int rd = bits(w, 0, 8), ra = bits(w, 8, 8), rb = bits(w, 20, 8), rc = bits(w, 39, 8);
    auto is = [&](const char* s) { return strcmp(op, s) == 0; };

    if (is("nop") || is("depbar")) return;

    if (is("fadd")) {
        uint32_t a = mod_(rdF(ra), bits(w, 48, 1), bits(w, 46, 1));
        uint32_t b = mod_(F(srcB(w, true)), bits(w, 45, 1), bits(w, 49, 1));
        uint32_t r = emit(OpFAdd, tf, {a, b});
        if (bits(w, 50, 1)) r = sat(r);
        wrF(rd, r);
    } else if (is("fadd32i")) {
        uint32_t a = mod_(rdF(ra), bits(w, 56, 1), bits(w, 54, 1));
        uint32_t b = mod_(F(cu((uint32_t)(w >> 20))), bits(w, 53, 1), bits(w, 57, 1));
        wrF(rd, emit(OpFAdd, tf, {a, b}));
    } else if (is("fmul") || is("fmul32i")) {
        uint32_t a = rdF(ra), b;
        bool is32 = is("fmul32i");
        if (is32) b = F(cu((uint32_t)(w >> 20)));
        else b = F(srcB(w, true));
        if (!is32 && bits(w, 48, 1)) b = emit(OpFNegate, tf, {b});
        uint32_t r = emit(OpFMul, tf, {a, b});
        if (!is32) {
            static const float sc[8] = {1, 0.5f, 0.25f, 0.125f, 8, 4, 2, 1};
            int s = bits(w, 41, 3);
            if (s) r = emit(OpFMul, tf, {r, cf(sc[s])});
        }
        if (bits(w, is32 ? 55 : 50, 1)) r = sat(r);
        wrF(rd, r);
    } else if (is("ffma")) {
        uint32_t a = rdF(ra), b, c;
        switch (w >> 56) {
            case 0x59: b = rdF(rb); c = rdF(rc); break;
            case 0x51: b = rdF(rc); c = F(cbWord(bits(w, 34, 5), bits(w, 20, 14) * 4)); break;
            case 0x49: b = F(cbWord(bits(w, 34, 5), bits(w, 20, 14) * 4)); c = rdF(rc); break;
            case 0x32: case 0x33: b = F(immF20(w)); c = rdF(rc); break;
            default: UNSUP("ffma form %llx", (unsigned long long)(w >> 56));
        }
        if (bits(w, 48, 1)) b = emit(OpFNegate, tf, {b});
        if (bits(w, 49, 1)) c = emit(OpFNegate, tf, {c});
        uint32_t r = ext(tf, G_Fma, {a, b, c});
        if (bits(w, 50, 1)) r = sat(r);
        wrF(rd, r);
    } else if (is("fmnmx")) {
        uint32_t a = mod_(rdF(ra), bits(w, 48, 1), bits(w, 46, 1));
        uint32_t b = mod_(F(srcB(w, true)), bits(w, 45, 1), bits(w, 49, 1));
        uint32_t useMin = rdP(bits(w, 39, 3), bits(w, 42, 1));
        uint32_t mn = ext(tf, G_FMin, {a, b}), mxv = ext(tf, G_FMax, {a, b});
        wrF(rd, emit(OpSelect, tf, {useMin, mn, mxv}));
    } else if (is("mufu")) {
        uint32_t a = mod_(rdF(ra), bits(w, 48, 1), bits(w, 46, 1)), r;
        const float tau = 6.28318530717958647692f;
        switch (bits(w, 20, 4)) {
            case 0: r = ext(tf, G_Cos, {emit(OpFMul, tf, {a, cf(tau)})}); break;
            case 1: r = ext(tf, G_Sin, {emit(OpFMul, tf, {a, cf(tau)})}); break;
            case 2: r = ext(tf, G_Exp2, {a}); break;
            case 3: r = ext(tf, G_Log2, {a}); break;
            case 4: r = emit(OpFDiv, tf, {cf(1), a}); break;
            case 5: r = ext(tf, G_InverseSqrt, {a}); break;
            case 8: r = ext(tf, G_Sqrt, {a}); break;
            default: UNSUP("mufu op %d", bits(w, 20, 4));
        }
        if (bits(w, 50, 1)) r = sat(r);
        wrF(rd, r);
    } else if (is("rro")) {
        wrF(rd, mod_(F(srcB(w, true)), bits(w, 45, 1), bits(w, 49, 1)));  // range reduction is implicit in our sin/cos
    } else if (is("mov")) {
        wrU(rd, srcB(w, false));
    } else if (is("mov32i")) {
        wrU(rd, cu((uint32_t)(w >> 20)));
    } else if (is("sel")) {
        uint32_t c = rdP(bits(w, 39, 3), bits(w, 42, 1));
        wrU(rd, emit(OpSelect, tu, {c, rdU(ra), srcB(w, false)}));
    } else if (is("lop") || is("lop32i")) {
        bool is32 = is("lop32i");
        uint32_t a = rdU(ra), b = is32 ? cu((uint32_t)(w >> 20)) : srcB(w, false);
        bool ia = bits(w, is32 ? 55 : 39, 1), ib = bits(w, is32 ? 56 : 40, 1);
        if (ia) a = emit(OpNot, tu, {a});
        if (ib) b = emit(OpNot, tu, {b});
        int o = is32 ? bits(w, 53, 2) : bits(w, 41, 2);
        uint32_t r;
        switch (o) {
            case 0: r = emit(OpBitwiseAnd, tu, {a, b}); break;
            case 1: r = emit(OpBitwiseOr, tu, {a, b}); break;
            case 2: r = emit(OpBitwiseXor, tu, {a, b}); break;
            default: r = b; break;
        }
        if (!is32 && bits(w, 44, 2)) {
            uint32_t z = emit(OpIEqual, tbool, {r, cu(0)});
            int mode = bits(w, 44, 2);
            wrP(bits(w, 48, 3), mode == 2 ? z : mode == 3 ? notb(z) : cbool(true));
        }
        wrU(rd, r);
    } else if (is("iadd") || is("iadd32i")) {
        bool is32 = is("iadd32i");
        bool useX = bits(w, is32 ? 53 : 43, 1), setCC = bits(w, is32 ? 52 : 47, 1);
        uint32_t a = rdU(ra), b = is32 ? cu((uint32_t)(w >> 20)) : srcB(w, false);
        if (is32) { if (bits(w, 56, 1)) a = emit(OpSNegate, tu, {a}); }
        else { if (bits(w, 49, 1)) a = emit(OpSNegate, tu, {a}); if (bits(w, 48, 1)) b = emit(OpSNegate, tu, {b}); }
        uint32_t r = emit(OpIAdd, tu, {a, b});
        uint32_t cin = 0;
        if (useX) { cin = emit(OpLoad, tbool, {ccVar[0]}); r = emit(OpIAdd, tu, {r, emit(OpSelect, tu, {cin, cu(1), cu(0)})}); }
        if (setCC) {
            uint32_t carry = emit(OpULessThan, tbool, {r, a});
            if (useX) carry = emit(OpLogicalOr, tbool, {carry, emit(OpLogicalAnd, tbool, {cin, emit(OpIEqual, tbool, {r, a})})});
            uint32_t ovf = emit(OpINotEqual, tbool, {emit(OpShiftRightLogical, tu, {emit(OpBitwiseAnd, tu, {emit(OpBitwiseXor, tu, {a, r}), emit(OpBitwiseXor, tu, {b, r})}), cu(31)}), cu(0)});
            emit0(OpStore, {ccVar[0], carry});
            emit0(OpStore, {ccVar[1], emit(OpIEqual, tbool, {r, cu(0)})});
            emit0(OpStore, {ccVar[2], emit(OpINotEqual, tbool, {emit(OpShiftRightLogical, tu, {r, cu(31)}), cu(0)})});
            emit0(OpStore, {ccVar[3], ovf});
        }
        if (!is32 && bits(w, 50, 1)) UNSUP("iadd.sat");
        wrU(rd, r);
    } else if (is("iadd3")) {
        if (bits(w, 48, 1) || bits(w, 47, 1)) UNSUP("iadd3 x/cc");
        uint32_t a = rdU(ra), b = srcB(w, false), c = rdU(rc);
        if ((w >> 56) == 0x5c) {
            auto half = [&](uint32_t v, int sel) {  // 0 whole, 1 h0, 2 h1
                if (sel == 1) return emit(OpBitwiseAnd, tu, {v, cu(0xffff)});
                if (sel == 2) return emit(OpShiftRightLogical, tu, {v, cu(16)});
                return v;
            };
            a = half(a, bits(w, 35, 2)); b = half(b, bits(w, 33, 2)); c = half(c, bits(w, 31, 2));
        }
        if (bits(w, 51, 1)) a = emit(OpSNegate, tu, {a});
        if (bits(w, 50, 1)) b = emit(OpSNegate, tu, {b});
        if (bits(w, 49, 1)) c = emit(OpSNegate, tu, {c});
        int mode = (w >> 56) == 0x5c ? bits(w, 37, 2) : 0;
        uint32_t sum = emit(OpIAdd, tu, {a, b}), r;
        if (mode == 1) {        // rs: 33-bit intermediate shifted right 16
            uint32_t carry = emit(OpSelect, tu, {emit(OpULessThan, tbool, {sum, a}), cu(0x10000), cu(0)});
            r = emit(OpIAdd, tu, {emit(OpBitwiseOr, tu, {emit(OpShiftRightLogical, tu, {sum, cu(16)}), carry}), c});
        } else if (mode == 2) r = emit(OpIAdd, tu, {emit(OpShiftLeftLogical, tu, {sum, cu(16)}), c});
        else r = emit(OpIAdd, tu, {sum, c});
        wrU(rd, r);
    } else if (is("csetp")) {
        uint32_t C = emit(OpLoad, tbool, {ccVar[0]}), Z = emit(OpLoad, tbool, {ccVar[1]});
        uint32_t S = emit(OpLoad, tbool, {ccVar[2]}), O = emit(OpLoad, tbool, {ccVar[3]});
        uint32_t sneo = emit(OpLogicalNotEqual, tbool, {S, O}), seo = notb(sneo), nz = notb(Z), cmp;
        switch (bits(w, 8, 5)) {
            case 0: cmp = cbool(false); break;
            case 1: case 9: cmp = sneo; break;
            case 2: case 10: cmp = Z; break;
            case 3: case 11: cmp = emit(OpLogicalOr, tbool, {Z, sneo}); break;
            case 4: case 12: cmp = emit(OpLogicalAnd, tbool, {nz, seo}); break;
            case 5: case 13: cmp = nz; break;
            case 6: case 14: cmp = seo; break;
            case 7: cmp = cbool(true); break;
            case 8: cmp = cbool(false); break;
            default: cmp = cbool(true); break;
        }
        uint32_t pc = rdP(bits(w, 39, 3), bits(w, 42, 1));
        int bo = bits(w, 45, 2);
        wrP(bits(w, 3, 3), boolop(bo, cmp, pc));
        wrP(bits(w, 0, 3), boolop(bo, notb(cmp), pc));
    } else if (is("iscadd")) {
        if (bits(w, 47, 1)) UNSUP("iscadd cc");
        uint32_t a = emit(OpShiftLeftLogical, tu, {rdU(ra), cu(bits(w, 39, 5))}), b = srcB(w, false);
        if (bits(w, 49, 1)) a = emit(OpSNegate, tu, {a});
        if (bits(w, 48, 1)) b = emit(OpSNegate, tu, {b});
        wrU(rd, emit(OpIAdd, tu, {a, b}));
    } else if (is("shl")) {
        if (bits(w, 47, 1) || bits(w, 43, 1)) UNSUP("shl cc/x");
        uint32_t amt = srcB(w, false), a = rdU(ra);
        if (!bits(w, 39, 1)) {  // clamp mode: shifts >= 32 give 0
            uint32_t big = emit(OpUGreaterThanEqual, tbool, {amt, cu(32)});
            uint32_t r = emit(OpShiftLeftLogical, tu, {a, emit(OpBitwiseAnd, tu, {amt, cu(31)})});
            wrU(rd, emit(OpSelect, tu, {big, cu(0), r}));
        } else wrU(rd, emit(OpShiftLeftLogical, tu, {a, emit(OpBitwiseAnd, tu, {amt, cu(31)})}));
    } else if (is("shr")) {
        if (bits(w, 47, 1) || bits(w, 44, 1) || bits(w, 40, 1)) UNSUP("shr cc/x/brev");
        bool sgn = bits(w, 48, 1);
        uint32_t amt = srcB(w, false), a = rdU(ra);
        uint32_t am = emit(OpBitwiseAnd, tu, {amt, cu(31)});
        uint32_t r = emit(sgn ? OpShiftRightArithmetic : OpShiftRightLogical, tu, {a, bits(w, 39, 1) ? am : am});
        if (!bits(w, 39, 1)) {
            uint32_t big = emit(OpUGreaterThanEqual, tbool, {amt, cu(32)});
            uint32_t fill = sgn ? emit(OpShiftRightArithmetic, tu, {a, cu(31)}) : cu(0);
            r = emit(OpSelect, tu, {big, fill, r});
        }
        wrU(rd, r);
    } else if (is("isetp")) {
        if (bits(w, 43, 1)) UNSUP("isetp.x");
        bool sgn = bits(w, 48, 1);
        int c = bits(w, 49, 3);
        uint32_t cmp = cmpI(c, sgn, rdU(ra), srcB(w, false));
        uint32_t pc = rdP(bits(w, 39, 3), bits(w, 42, 1));
        int bo = bits(w, 45, 2);
        wrP(bits(w, 3, 3), boolop(bo, cmp, pc));
        wrP(bits(w, 0, 3), boolop(bo, notb(cmp), pc));
    } else if (is("fsetp")) {
        uint32_t a = mod_(rdF(ra), bits(w, 43, 1), bits(w, 7, 1));
        uint32_t b = mod_(F(srcB(w, true)), bits(w, 6, 1), bits(w, 44, 1));
        uint32_t cmp = cmpF(bits(w, 48, 4), a, b);
        uint32_t pc = rdP(bits(w, 39, 3), bits(w, 42, 1));
        int bo = bits(w, 45, 2);
        wrP(bits(w, 3, 3), boolop(bo, cmp, pc));
        wrP(bits(w, 0, 3), boolop(bo, notb(cmp), pc));
    } else if (is("psetp")) {
        uint32_t a = rdP(bits(w, 12, 3), bits(w, 15, 1)), b = rdP(bits(w, 29, 3), bits(w, 32, 1));
        uint32_t c = rdP(bits(w, 39, 3), bits(w, 42, 1));
        int o1 = bits(w, 24, 2), o2 = bits(w, 45, 2);
        uint32_t t = boolop(o1, a, b);
        wrP(bits(w, 3, 3), boolop(o2, t, c));
        wrP(bits(w, 0, 3), boolop(o2, notb(t), c));
    } else if (is("i2f")) {
        if (bits(w, 8, 2) != 2) UNSUP("i2f dst %d", bits(w, 8, 2));
        int sz = bits(w, 10, 2); bool sgn = bits(w, 13, 1);
        if (sz == 3) UNSUP("i2f 64-bit source");
        uint32_t s0 = srcB(w, false);
        if (sz < 2) {
            int width = sz == 0 ? 8 : 16, off = sz == 0 ? bits(w, 41, 2) * 8 : bits(w, 41, 1) * 16;
            s0 = emit(sgn ? OpBitFieldSExtract : OpBitFieldUExtract, tu, {s0, cu(off), cu(width)});
        }
        uint32_t f = emit(sgn ? OpConvertSToF : OpConvertUToF, tf, {sgn ? I(s0) : s0});
        f = mod_(f, bits(w, 45, 1), bits(w, 49, 1));
        wrF(rd, f);
    } else if (is("f2i")) {
        int dsz = bits(w, 8, 2); bool sgn = bits(w, 12, 1);
        if (bits(w, 10, 2) != 2) UNSUP("f2i src type %d", bits(w, 10, 2));
        uint32_t v = mod_(F(srcB(w, true)), bits(w, 45, 1), bits(w, 49, 1));
        switch (bits(w, 39, 2)) {  // rounding
            case 0: v = ext(tf, G_RoundEven, {v}); break;
            case 1: v = ext(tf, G_Floor, {v}); break;
            case 2: v = ext(tf, G_Ceil, {v}); break;
            default: v = ext(tf, G_Trunc, {v}); break;
        }
        if (dsz == 3) UNSUP("f2i 64-bit");
        float lo, hi;
        if (dsz == 0) { lo = sgn ? -128.f : 0.f; hi = sgn ? 127.f : 255.f; }
        else if (dsz == 1) { lo = sgn ? -32768.f : 0.f; hi = sgn ? 32767.f : 65535.f; }
        else { lo = sgn ? -2147483648.f : 0.f; hi = sgn ? 2147483520.f : 4294967040.f; }
        v = ext(tf, G_FClamp, {v, cf(lo), cf(hi)});
        uint32_t r = sgn ? UfromI(emit(OpConvertFToS, ti, {v})) : emit(OpConvertFToU, tu, {v});
        wrU(rd, r);
    } else if (is("ld") && (w >> 52) == 0xefd) {   // attribute load
        int n = 1 << bits(w, 47, 2);
        if (n == 8) n = 3;  // b96 encodes as 2? handled below
        int sz = bits(w, 47, 2);
        n = sz == 0 ? 1 : sz == 1 ? 2 : sz == 2 ? 3 : 4;
        if (ra != 255) UNSUP("indexed attribute load");
        uint32_t addr = bits(w, 20, 10);
        for (int i = 0; i < n; i++) wrU(rd + i, loadAttr(addr + 4 * i, 1));
    } else if (is("st") && (w >> 52) == 0xeff) {   // attribute store
        int sz = bits(w, 47, 2);
        int n = sz == 0 ? 1 : sz == 1 ? 2 : sz == 2 ? 3 : 4;
        if (ra != 255) UNSUP("indexed attribute store");
        uint32_t addr = bits(w, 20, 10);
        for (int i = 0; i < n; i++) storeAttr(addr + 4 * i, rdU(rd + i));
    } else if (is("ipa")) {
        int mode = bits(w, 54, 2);  // 0 pass, 1 default, 2 constant, 3 sc
        uint32_t addr = bits(w, 28, 10);
        uint32_t v = loadAttr(addr, mode);
        if (bits(w, 51, 1)) v = U(sat(F(v)));
        wrU(rd, v);
    } else if (is("texs")) {
        int idx = bits(w, 53, 4), tex = bits(w, 36, 13);
        if (tex > 31) UNSUP("texture index %d", tex);
        bool arrayed = idx >= 7 && idx <= 9;
        if (idx == 0 || (idx >= 10)) UNSUP("texs dimension variant %d", idx);
        // sampling mode per the instruction table
        enum { Implicit, Lz, Ll } mode;
        bool dc = false;
        switch (idx) {
            case 1: case 7: mode = Implicit; break;
            case 2: case 8: mode = Lz; break;
            case 3: mode = Ll; break;
            case 4: mode = Implicit; dc = true; break;
            case 5: mode = Ll; dc = true; break;
            case 6: case 9: mode = Lz; dc = true; break;
            default: UNSUP("texs mode %d", idx);
        }
        if (dc && arrayed) UNSUP("texs depth compare on an array");
        if (mode == Implicit && stage != Stage::Fragment) mode = Lz;
        if (dc) {
            // patch 140: a shadow map lookup. The coordinates are in ra and ra+1, the value to compare with in rb (and, with an explicit level, the level in rb+1); the answer (1 = lit, 0 = in shadow) goes to rd.
            uint32_t sampledD = texVar(tex, false, true);
            uint32_t imgD = emit(OpLoad, tSampledDepth(), {sampledD});
            uint32_t cdx = rdF(ra), cdy = rdF(ra + 1), dref = rdF(rb);
            uint32_t coordD = emit(OpCompositeConstruct, tvec(2), {cdx, cdy});
            uint32_t r;
            if (mode == Ll) r = emit(OpImageSampleDrefExplicitLod, tf, {imgD, coordD, dref, 2, rdF(rb + 1)});
            else if (mode == Lz) r = emit(OpImageSampleDrefExplicitLod, tf, {imgD, coordD, dref, 2, cf(0)});
            else r = emit(OpImageSampleDrefImplicitLod, tf, {imgD, coordD, dref});
            if (rd != 255) wrF(rd, r);
        } else {
        uint32_t sampled = texVar(tex, arrayed);
        uint32_t img = emit(OpLoad, tImgSampled(arrayed), {sampled});
        uint32_t u, v, layer = 0;
        // An array texture: the first source register holds the layer index (an integer, low 16 bits) and the x coordinate after it, the second source register holds y.
        // (Reading x and y from the second register and the one after it sampled a wrong place: all the title screen's text was invisible.)
        if (arrayed) { layer = emit(OpConvertUToF, tf, {emit(OpBitwiseAnd, tu, {rdU(ra), cu(0xffff)})}); u = rdF(ra + 1); v = rdF(rb); }
        else if (mode == Ll) { u = rdF(ra); v = rdF(ra + 1); }
        else { u = rdF(ra); v = rdF(rb); }
        uint32_t coord = arrayed ? emit(OpCompositeConstruct, tvec(3), {u, v, layer}) : emit(OpCompositeConstruct, tvec(2), {u, v});
        uint32_t texel;
        if (mode == Lz) texel = emit(OpImageSampleExplicitLod, tv4f, {img, coord, 2, cf(0)});
        else if (mode == Ll) texel = emit(OpImageSampleExplicitLod, tv4f, {img, coord, 2, rdF(rb)});
        else texel = emit(OpImageSampleImplicitLod, tv4f, {img, coord});
        // which components, and where they go
        int rd2 = bits(w, 28, 8), sel = bits(w, 50, 3);
        static const char* single[8] = {"r", "g", "b", "a", "rg", "ra", "ga", "ba"};
        static const char* triple[5] = {"rgb", "rga", "rba", "gba", "rgba"};
        const char* mask = rd2 == 255 ? single[sel] : (sel < 5 ? triple[sel] : nullptr);
        if (!mask) UNSUP("texs mask");
        int dests[4] = {rd, rd + 1, rd2, rd2 == 255 ? 255 : rd2 + 1};
        int k = 0;
        for (const char* c = mask; *c; c++, k++) {
            int comp = *c == 'r' ? 0 : *c == 'g' ? 1 : *c == 'b' ? 2 : 3;
            if (dests[k] == 255) continue;
            wrF(dests[k], emit(OpCompositeExtract, tf, {texel, (uint32_t)comp}));
        }
        }
    } else if (is("tex")) {
        // 64-bit texture fetch: coordinates in ra, ra+1; with aoffi, rb holds packed texel offsets
        // (signed 4-bit x in bits 0-3, y in bits 4-7); with ll, rb holds the lod.
        int tex = bits(w, 36, 13);
        if (tex > 31) UNSUP("texture index %d", tex);
        if (bits(w, 29, 2) != 1) UNSUP("tex dimension %d", bits(w, 29, 2));
        if (bits(w, 28, 1)) UNSUP("tex array");
        if (bits(w, 50, 1)) UNSUP("tex depth compare");
        int tmode = bits(w, 55, 3);   // 0 implicit, 1 lz, 3 ll
        bool aoffi = bits(w, 54, 1);
        if (tmode != 0 && tmode != 1 && tmode != 3) UNSUP("tex mode %d", tmode);
        if (tmode == 3 && aoffi) UNSUP("tex ll with offsets");
        if (tmode == 0 && stage != Stage::Fragment) tmode = 1;
        uint32_t sampled = texVar(tex, false);
        uint32_t img = emit(OpLoad, tImgSampled(false), {sampled});
        uint32_t u = rdF(ra), v = rdF(ra + 1);
        if (aoffi) {
            needImgQuery = true;
            uint32_t tuv2 = m.memoize("vu2", m.types, OpTypeVector, false, 0, {tu, 2});
            uint32_t sz = gameSize(emit(103, tuv2, {emit(100, tImg(false), {img}), cu(0)}), tuv2, tex);
            uint32_t off = rdU(rb);
            uint32_t ox = emit(OpBitFieldSExtract, tu, {off, cu(0), cu(4)});
            uint32_t oy = emit(OpBitFieldSExtract, tu, {off, cu(4), cu(4)});
            uint32_t fw = emit(OpConvertUToF, tf, {emit(OpCompositeExtract, tu, {sz, 0u})});
            uint32_t fh = emit(OpConvertUToF, tf, {emit(OpCompositeExtract, tu, {sz, 1u})});
            u = emit(OpFAdd, tf, {u, emit(OpFDiv, tf, {emit(OpConvertSToF, tf, {I(ox)}), fw})});
            v = emit(OpFAdd, tf, {v, emit(OpFDiv, tf, {emit(OpConvertSToF, tf, {I(oy)}), fh})});
        }
        uint32_t coord = emit(OpCompositeConstruct, tvec(2), {u, v});
        uint32_t texel;
        if (tmode == 1) texel = emit(OpImageSampleExplicitLod, tv4f, {img, coord, 2, cf(0)});
        else if (tmode == 3) texel = emit(OpImageSampleExplicitLod, tv4f, {img, coord, 2, rdF(rb)});
        else texel = emit(OpImageSampleImplicitLod, tv4f, {img, coord});
        int mask = bits(w, 31, 4), k = 0;
        for (int i = 0; i < 4; i++) if (mask >> i & 1) wrF(rd + k++, emit(OpCompositeExtract, tf, {texel, (uint32_t)i}));
    } else if (is("fset") || is("iset")) {
        bool isF = is("fset");
        uint32_t cmp;
        int bo = bits(w, 45, 2);
        if (isF) {
            uint32_t a = mod_(rdF(ra), bits(w, 43, 1), bits(w, 54, 1));
            uint32_t b = mod_(F(srcB(w, true)), bits(w, 53, 1), bits(w, 44, 1));
            cmp = cmpF(bits(w, 48, 4), a, b);
        } else {
            if (bits(w, 43, 1)) UNSUP("iset.x");
            cmp = cmpI(bits(w, 49, 3), bits(w, 48, 1), rdU(ra), srcB(w, false));
        }
        uint32_t r = boolop(bo, cmp, rdP(bits(w, 39, 3), bits(w, 42, 1)));
        bool bf = isF ? bits(w, 52, 1) : bits(w, 44, 1);
        wrU(rd, emit(OpSelect, tu, {r, bf ? cu(0x3f800000u) : cu(0xffffffffu), cu(0)}));
    } else if (is("i2i")) {
        int dsz = bits(w, 8, 2) | (bits(w, 12, 1) << 2), ssz = bits(w, 10, 2) | (bits(w, 13, 1) << 2);
        if ((dsz & 3) == 3 || (ssz & 3) == 3) UNSUP("i2i 64-bit");
        bool dsg = dsz >> 2, ssg = ssz >> 2;
        int sw = (ssz & 3) == 0 ? 8 : (ssz & 3) == 1 ? 16 : 32;
        uint32_t v = srcB(w, false);
        if (sw < 32) {
            int off = sw == 8 ? bits(w, 41, 2) * 8 : bits(w, 41, 1) * 16;
            v = emit(ssg ? OpBitFieldSExtract : OpBitFieldUExtract, tu, {v, cu(off), cu(sw)});
        }
        uint32_t sv = I(v);  // signed view
        if (bits(w, 49, 1)) {  // abs
            uint32_t neg = emit(OpSLessThan, tbool, {sv, ci(0)});
            sv = emit(OpSelect, ti, {neg, emit(OpSNegate, ti, {sv}), sv});
        }
        if (bits(w, 45, 1)) sv = emit(OpSNegate, ti, {sv});
        if (bits(w, 50, 1)) {  // saturate to destination range
            int dw = (dsz & 3) == 0 ? 8 : (dsz & 3) == 1 ? 16 : 32;
            if (dw < 32) {
                int64_t lo = dsg ? -(1ll << (dw - 1)) : 0, hi = dsg ? (1ll << (dw - 1)) - 1 : (1ll << dw) - 1;
                sv = emit(OpSelect, ti, {emit(OpSLessThan, tbool, {sv, ci((int32_t)lo)}), ci((int32_t)lo), sv});
                sv = emit(OpSelect, ti, {emit(OpSGreaterThan, tbool, {sv, ci((int32_t)hi)}), ci((int32_t)hi), sv});
            }
        }
        uint32_t r = UfromI(sv);
        int dw = (dsz & 3) == 0 ? 8 : (dsz & 3) == 1 ? 16 : 32;
        if (dw < 32) r = emit(OpBitwiseAnd, tu, {r, cu((1u << dw) - 1)});
        wrU(rd, r);
    } else if (is("ld") && (w >> 52) == 0xef9) {   // indexed constant buffer load
        int sz = bits(w, 48, 3);
        uint32_t cbi = bits(w, 36, 5);
        int32_t imm = sext(bits(w, 20, 16), 16);
        uint32_t off = emit(OpIAdd, tu, {rdU(ra), cu((uint32_t)imm)});
        auto word = [&](uint32_t byteOff) {
            uint32_t vec = emit(OpShiftRightLogical, tu, {byteOff, cu(4)});
            uint32_t comp = emit(OpBitwiseAnd, tu, {emit(OpShiftRightLogical, tu, {byteOff, cu(2)}), cu(3)});
            return emit(OpLoad, tu, {emit(OpAccessChain, ptr(SC_Uniform, tu), {cbVarFor(cbi), cu(0), vec, comp})});
        };
        if (sz >= 4) {
            wrU(rd, word(off));
            if (sz == 5) wrU(rd + 1, word(emit(OpIAdd, tu, {off, cu(4)})));
        } else {
            uint32_t wv = word(emit(OpBitwiseAnd, tu, {off, cu(~3u)}));
            uint32_t sh = emit(OpShiftLeftLogical, tu, {emit(OpBitwiseAnd, tu, {off, cu(3)}), cu(3)});
            int width = sz < 2 ? 8 : 16; bool sg = sz & 1;
            wrU(rd, emit(sg ? OpBitFieldSExtract : OpBitFieldUExtract, tu, {wv, sh, cu(width)}));
        }
    } else if (is("f2f")) {
        if (bits(w, 8, 2) != 2 || bits(w, 10, 2) != 2) UNSUP("f2f with non-f32 types (%d,%d)", bits(w, 8, 2), bits(w, 10, 2));
        uint32_t v = mod_(F(srcB(w, true)), bits(w, 45, 1), bits(w, 49, 1));
        int rm = bits(w, 39, 2) | (bits(w, 42, 1) << 2);
        switch (rm) {
            case 4: v = ext(tf, G_RoundEven, {v}); break;
            case 5: v = ext(tf, G_Floor, {v}); break;
            case 6: v = ext(tf, G_Ceil, {v}); break;
            case 7: v = ext(tf, G_Trunc, {v}); break;
            default: break;  // 0: no rounding step, 3: pass
        }
        if (bits(w, 50, 1)) v = sat(v);
        wrF(rd, v);
    } else if (is("bfe")) {
        if (bits(w, 40, 1) || bits(w, 47, 1)) UNSUP("bfe brev/cc");
        uint32_t b = srcB(w, false), a = rdU(ra);
        uint32_t pos = emit(OpBitwiseAnd, tu, {b, cu(0xff)});
        uint32_t len = emit(OpBitwiseAnd, tu, {emit(OpShiftRightLogical, tu, {b, cu(8)}), cu(0xff)});
        pos = ext(tu, G_UMin, {pos, cu(31)});
        len = ext(tu, G_UMin, {len, emit(OpISub, tu, {cu(32), pos})});
        uint32_t r = emit(bits(w, 48, 1) ? OpBitFieldSExtract : OpBitFieldUExtract, tu, {a, pos, len});
        wrU(rd, emit(OpSelect, tu, {emit(OpIEqual, tbool, {len, cu(0)}), cu(0), r}));
    } else if (is("xmad")) {
        int top = (int)(w >> 56);
        bool psl, mrg, x; int cmode, h1a = bits(w, 53, 1), h1b = 0;
        uint32_t src1 = rdU(ra), src2, src3;
        if (top == 0x5b) { src2 = rdU(rb); src3 = rdU(rc); h1b = bits(w, 35, 1); psl = bits(w, 36, 1); mrg = bits(w, 37, 1); x = bits(w, 38, 1); cmode = bits(w, 50, 3); }
        else if (top == 0x51) { src2 = rdU(rc); src3 = cbWord(bits(w, 34, 5), bits(w, 20, 14) * 4); h1b = bits(w, 52, 1); psl = mrg = false; x = bits(w, 54, 1); cmode = bits(w, 50, 2); }
        else if (top == 0x4e || top == 0x4f) { src2 = cbWord(bits(w, 34, 5), bits(w, 20, 14) * 4); src3 = rdU(rc); h1b = bits(w, 52, 1); psl = bits(w, 55, 1); mrg = bits(w, 56, 1); x = bits(w, 54, 1); cmode = bits(w, 50, 2); }
        else if ((top & 0xfe) == 0x36) { src2 = cu(bits(w, 20, 16)); src3 = rdU(rc); psl = bits(w, 36, 1); mrg = bits(w, 37, 1); x = bits(w, 38, 1); cmode = bits(w, 50, 3); }
        else UNSUP("xmad form %x", top);
        if (x || bits(w, 47, 1)) UNSUP("xmad x/cc");
        bool sa = bits(w, 48, 1), sb = bits(w, 49, 1);
        auto half = [&](uint32_t v, int h1, bool sg) {
            if (h1) v = emit(sg ? OpShiftRightArithmetic : OpShiftRightLogical, tu, {v, cu(16)});
            else v = emit(sg ? OpBitFieldSExtract : OpBitFieldUExtract, tu, {v, cu(0), cu(16)});
            return v;
        };
        uint32_t pa = half(src1, h1a, sa), pb = half(src2, h1b, sb);
        uint32_t p = emit(OpIMul, tu, {pa, pb});
        if (psl) p = emit(OpShiftLeftLogical, tu, {p, cu(16)});
        uint32_t c = src3;
        switch (cmode) {
            case 0: break;
            case 1: c = emit(OpBitwiseAnd, tu, {c, cu(0xffff)}); break;
            case 2: c = emit(OpShiftRightLogical, tu, {c, cu(16)}); break;
            case 3: {  // csfu
                uint32_t nz = emit(OpLogicalAnd, tbool, {emit(OpINotEqual, tbool, {pa, cu(0)}), emit(OpINotEqual, tbool, {pb, cu(0)})});
                uint32_t na = emit(OpLogicalAnd, tbool, {nz, emit(OpINotEqual, tbool, {emit(OpBitwiseAnd, tu, {pa, cu(0x80000000u)}), cu(0)})});
                uint32_t nb = emit(OpLogicalAnd, tbool, {nz, emit(OpINotEqual, tbool, {emit(OpBitwiseAnd, tu, {pb, cu(0x80000000u)}), cu(0)})});
                c = emit(OpISub, tu, {c, emit(OpSelect, tu, {na, cu(65536), cu(0)})});
                c = emit(OpISub, tu, {c, emit(OpSelect, tu, {nb, cu(65536), cu(0)})});
                break; }
            case 4: c = emit(OpIAdd, tu, {c, emit(OpShiftLeftLogical, tu, {src2, cu(16)})}); break;
            default: UNSUP("xmad cmode %d", cmode);
        }
        uint32_t r = emit(OpIAdd, tu, {p, c});
        if (mrg) r = emit(OpBitwiseOr, tu, {emit(OpBitwiseAnd, tu, {r, cu(0xffff)}), emit(OpShiftLeftLogical, tu, {src2, cu(16)})});
        wrU(rd, r);
    } else if (is("ldg")) {
        int sz = bits(w, 48, 3);
        if (sz == 7) UNSUP("ldg.u.b128");
        if (!bits(w, 45, 1)) UNSUP("ldg with 32-bit address");
        info->uses_global_memory = true;
        uint32_t t64 = m.memoize("u64", m.types, OpTypeInt, false, 0, {64, 0});
        uint32_t tv2u = m.memoize("v2u", m.types, OpTypeVector, false, 0, {tu, 2});
        uint32_t pt = m.memoize("psb_u32", m.types, OpTypePointer, false, 0, {5349, tu});
        uint32_t lo = rdU(ra), hi = rdU(ra + 1);
        uint32_t addr = emit(OpBitcast, t64, {emit(OpCompositeConstruct, tv2u, {lo, hi})});
        int32_t imm = sext(bits(w, 20, 24), 24);
        uint32_t immc = m.memoize("c64_" + std::to_string(imm), m.types, OpConstant, true, t64,
                                  {(uint32_t)imm, (uint32_t)(imm < 0 ? 0xffffffffu : 0u)});
        addr = emit(OpIAdd, t64, {addr, immc});
        auto loadWord = [&](uint32_t a64) {
            uint32_t p = emit(OpConvertUToPtr, pt, {a64});
            return emit(OpLoad, tu, {p, 2, 4});   // Aligned 4
        };
        auto plus = [&](int n) {
            uint32_t c = m.memoize("c64_" + std::to_string(n), m.types, OpConstant, true, t64, {(uint32_t)n, 0u});
            return emit(OpIAdd, t64, {addr, c});
        };
        if (sz >= 4) {
            int n = sz == 4 ? 1 : sz == 5 ? 2 : 4;
            for (int i = 0; i < n; i++) wrU(rd + i, loadWord(i ? plus(4 * i) : addr));
        } else {
            uint32_t finalLo = emit(OpIAdd, tu, {lo, cu((uint32_t)imm)});
            uint32_t low2 = emit(OpBitwiseAnd, tu, {finalLo, cu(3)});
            uint32_t aligned = emit(OpISub, t64, {addr, emit(OpUConvert, t64, {low2})});
            uint32_t wv = loadWord(aligned);
            uint32_t sh = emit(OpShiftLeftLogical, tu, {low2, cu(3)});
            int width = sz < 2 ? 8 : 16; bool sg = sz & 1;
            wrU(rd, emit(sg ? OpBitFieldSExtract : OpBitFieldUExtract, tu, {wv, sh, cu(width)}));
        }
    } else if (is("stg")) {
        int sz = bits(w, 48, 3);
        if (sz < 4 || sz > 6) UNSUP("stg size %d", sz);
        if (!bits(w, 45, 1)) UNSUP("stg with 32-bit address");
        info->uses_global_memory = true;
        uint32_t t64 = m.memoize("u64", m.types, OpTypeInt, false, 0, {64, 0});
        uint32_t tv2u = m.memoize("v2u", m.types, OpTypeVector, false, 0, {tu, 2});
        uint32_t pt = m.memoize("psb_u32", m.types, OpTypePointer, false, 0, {5349, tu});
        uint32_t lo = rdU(ra), hi = rdU(ra + 1);
        uint32_t addr = emit(OpBitcast, t64, {emit(OpCompositeConstruct, tv2u, {lo, hi})});
        int32_t imm = sext(bits(w, 20, 24), 24);
        uint32_t immc = m.memoize("c64_" + std::to_string(imm), m.types, OpConstant, true, t64,
                                  {(uint32_t)imm, (uint32_t)(imm < 0 ? 0xffffffffu : 0u)});
        addr = emit(OpIAdd, t64, {addr, immc});
        int n = sz == 4 ? 1 : sz == 5 ? 2 : 4;
        for (int i = 0; i < n; i++) {
            uint32_t a = addr;
            if (i) { uint32_t c = m.memoize("c64_" + std::to_string(4 * i), m.types, OpConstant, true, t64, {(uint32_t)(4 * i), 0u}); a = emit(OpIAdd, t64, {addr, c}); }
            uint32_t p = emit(OpConvertUToPtr, pt, {a});
            emit0(OpStore, {p, rdU(rd + i), 2, 4});
        }
    } else if (is("txq")) {
        // texture query (size etc.). The texture handle is bindless, so the size is not known here: the result
        // registers get 1 for each requested component so later divisions stay finite. Flagged as approximate.
        int mask = bits(w, 31, 4), k = 0;
        int qtype = bits(w, 22, 4), tex = bits(w, 36, 13);
        if (qtype == 1 && tex <= 31) {
            // dimension query: the real size of the bound picture (level 0); depth and level count read as 1
            needImgQuery = true;
            uint32_t sampled = texVar(tex, false);
            uint32_t img = emit(OpLoad, tImgSampled(false), {sampled});
            uint32_t tuv2 = m.memoize("vu2", m.types, OpTypeVector, false, 0, {tu, 2});
            uint32_t sz = gameSize(emit(103, tuv2, {emit(100, tImg(false), {img}), cu(0)}), tuv2, tex);
            for (int i = 0; i < 4; i++) if (mask >> i & 1) {
                uint32_t val = i < 2 ? emit(OpCompositeExtract, tu, {sz, (uint32_t)i}) : cu(1);
                wrU(rd + k++, val);
            }
        } else {
            info->approximate = true;
            for (int i = 0; i < 4; i++) if (mask >> i & 1) wrU(rd + k++, cu(1));
        }
    } else if (is("kil")) {
        emit0(OpKill, {});
        terminated = true;
    } else if (is("exit") || is("bra") || is("ssy") || is("sync")) {
        UNSUP("control flow %s in linear mode", op);
    } else {
        UNSUP("instruction %s", op);
    }
}

void Xl::run(const uint8_t* code, size_t n, std::vector<uint32_t>& out) {
    // ---- decode
    int maxreg = 0;
    for (size_t j = 0; (j + 1) * 8 <= n; j++) {
        if (j % 4 == 0) continue;
        uint64_t w; memcpy(&w, code + j * 8, 8);
        if (w == 0) break;
        const char* op = find_op(w);
        if (!op) UNSUP("unknown instruction %016llx at 0x%zx", (unsigned long long)w, j * 8);
        Insn in{w, (uint32_t)(j * 8), op};
        if (!strcmp(op, "bra") && bits(w, 5, 1) == 0 && bits(w, 16, 4) == 7) {   // unconditional, direct
            int64_t d = (int64_t)btarg(in) - (int64_t)in.addr;
            if (d == 0 || d == -8) break;   // the 'branch to self' that closes every program
        }
        ins.push_back(in);
        for (int sh : {0, 8, 20, 39}) { int r = bits(w, sh, 8); if (r != 255 && r > maxreg) maxreg = r; }
    }
    if (ins.empty()) UNSUP("empty shader");
    const char* last = ins.back().op;
    if (strcmp(last, "exit") && strcmp(last, "bra")) {
        if (!g_allow_truncated) UNSUP("truncated (last op %s)", last);
        ins.push_back(Insn{0xe30000000000000full, ins.back().addr + 8, "exit"});
    }
    for (auto& i : ins) if (!strcmp(i.op, "bra") || !strcmp(i.op, "ssy") || !strcmp(i.op, "sync")) cfg = true;
    nregs = std::min(255, maxreg + 9);

    // ---- types
    tvoid = m.memoize("void", m.types, OpTypeVoid, false, 0, {});
    tbool = m.memoize("bool", m.types, OpTypeBool, false, 0, {});
    tu = m.memoize("u32", m.types, OpTypeInt, false, 0, {32, 0});
    ti = m.memoize("i32", m.types, OpTypeInt, false, 0, {32, 1});
    tf = m.memoize("f32", m.types, OpTypeFloat, false, 0, {32});
    tv4f = m.memoize("v4f", m.types, OpTypeVector, false, 0, {tf, 4});
    tfn = m.memoize("fn", m.types, OpTypeFunction, false, 0, {tvoid});
    gl = m.id();
    mainId = m.id();

    // ---- function variables
    uint32_t pfu = ptr(SC_Function, tu), pfb = ptr(SC_Function, tbool);
    for (int r = 0; r < nregs; r++) {
        regVar[r] = m.id();
        Mod::put(vars, OpVariable, {pfu, regVar[r], SC_Function});
    }
    for (int p = 0; p < 7; p++) { predVar[p] = m.id(); Mod::put(vars, OpVariable, {pfb, predVar[p], SC_Function}); }
    for (int f = 0; f < 4; f++) { ccVar[f] = m.id(); Mod::put(vars, OpVariable, {pfb, ccVar[f], SC_Function}); }
    uint32_t entryL = m.id();
    label(entryL);
    // zero-init is done after variables are declared
    for (int r = 0; r < nregs; r++) emit0(OpStore, {regVar[r], cu(0)});
    for (int p = 0; p < 7; p++) emit0(OpStore, {predVar[p], cbool(false)});
    for (int f = 0; f < 4; f++) emit0(OpStore, {ccVar[f], cbool(false)});

    if (!cfg) {
        for (auto& i : ins) {
            if (!strcmp(i.op, "exit")) {
                int p = bits(i.w, 16, 3); bool neg = bits(i.w, 19, 1);
                if (p == 7 && !neg) { writeOutputs(); emit0(OpReturn, {}); terminated = true; break; }
                uint32_t c = rdP(p, neg), t = m.id(), mg = m.id();
                emit0(OpSelectionMerge, {mg, 0}); cbranch(c, t, mg);
                label(t); writeOutputs(); emit0(OpReturn, {}); terminated = true;
                label(mg);
                continue;
            }
            predicated(i);
            if (terminated) break;
        }
        if (!terminated) { emit0(OpReturn, {}); terminated = true; }
    } else {
        // ---- block formation
        std::set<uint32_t> leaders{ins[0].addr};
        auto nextAddr = [&](size_t k) { return k + 1 < ins.size() ? (int64_t)ins[k + 1].addr : (int64_t)-1; };
        for (size_t k = 0; k < ins.size(); k++) {
            const Insn& i = ins[k];
            if (!strcmp(i.op, "ssy") || (!strcmp(i.op, "bra") && !bits(i.w, 5, 1))) leaders.insert(btargN(i));
            if (!strcmp(i.op, "bra") && bits(i.w, 5, 1)) UNSUP("indirect branch");
            bool endsBlock = !strcmp(i.op, "bra") || !strcmp(i.op, "sync") ||
                             (!strcmp(i.op, "exit") && bits(i.w, 16, 3) == 7 && !bits(i.w, 19, 1));
            if (endsBlock && nextAddr(k) >= 0) leaders.insert((uint32_t)nextAddr(k));
        }
        std::set<uint32_t> have;
        for (auto& i : ins) have.insert(i.addr);
        for (auto a : leaders) if (!have.count(a)) UNSUP("branch to 0x%x outside decoded code", a);
        int nb = 0;
        for (auto a : leaders) blockOf[a] = nb++;
        blockLabel.resize(nb);
        for (auto& l : blockLabel) l = m.id();

        uint32_t pfa = ptr(SC_Function, tu);
        uint32_t arr = m.memoize("ssyarr", m.types, OpTypeArray, false, 0, {tu, cu(16)});
        pcVar = m.id(); ssySp = m.id(); ssyStack = m.id();
        Mod::put(vars, OpVariable, {pfa, pcVar, SC_Function});
        Mod::put(vars, OpVariable, {pfa, ssySp, SC_Function});
        Mod::put(vars, OpVariable, {ptr(SC_Function, arr), ssyStack, SC_Function});
        emit0(OpStore, {pcVar, cu(0)});
        emit0(OpStore, {ssySp, cu(0)});

        uint32_t header = m.id(), loopBody = m.id(), cont = m.id();
        swMerge = m.id(); loopMerge = m.id();
        branch(header);
        label(header);
        emit0(OpLoopMerge, {loopMerge, cont, 0});
        branch(loopBody);
        label(loopBody);
        uint32_t pcv = emit(OpLoad, tu, {pcVar});
        uint32_t dflt = m.id();
        emit0(OpSelectionMerge, {swMerge, 0});
        {   // OpSwitch selector default (literal, label)*
            std::vector<uint32_t> w{OpSwitch | ((uint32_t)(3 + 2 * nb) << 16), pcv, dflt};
            for (int b = 0; b < nb; b++) { w.push_back(b); w.push_back(blockLabel[b]); }
            body.insert(body.end(), w.begin(), w.end());
            terminated = true;
        }
        label(dflt); branch(swMerge);

        // emit each block
        std::vector<std::pair<uint32_t, std::vector<const Insn*>>> blocks(nb);
        {
            int cb = -1;
            for (auto& i : ins) {
                auto it = blockOf.find(i.addr);
                if (it != blockOf.end()) cb = it->second;
                blocks[cb].second.push_back(&i);
            }
        }
        for (int b = 0; b < nb; b++) {
            curBlock = b;
            label(blockLabel[b]);
            for (const Insn* ip : blocks[b].second) {
                const Insn& i = *ip;
                if (terminated) break;
                int p = bits(i.w, 16, 3); bool pneg = bits(i.w, 19, 1);
                const char* op = i.op;
                if (!strcmp(op, "ssy")) {
                    uint32_t sp = emit(OpLoad, tu, {ssySp});
                    uint32_t ptrE = emit(OpAccessChain, ptr(SC_Function, tu), {ssyStack, sp});
                    emit0(OpStore, {ptrE, cu(blockIndexFor(btargN(i)))});
                    emit0(OpStore, {ssySp, emit(OpIAdd, tu, {sp, cu(1)})});
                } else if (!strcmp(op, "bra")) {
                    uint32_t tgt = cu(blockIndexFor(btargN(i)));
                    if (p == 7 && !pneg) emit0(OpStore, {pcVar, tgt});
                    else if (p == 7 && pneg) emit0(OpStore, {pcVar, cu(b + 1)});
                    else emit0(OpStore, {pcVar, emit(OpSelect, tu, {rdP(p, pneg), tgt, cu(b + 1)})});
                    branch(swMerge);
                } else if (!strcmp(op, "sync")) {
                    uint32_t c = (p == 7) ? cbool(!pneg) : rdP(p, pneg);
                    uint32_t sp = emit(OpLoad, tu, {ssySp});
                    uint32_t spm = emit(OpISub, tu, {sp, cu(1)});
                    uint32_t ptrE = emit(OpAccessChain, ptr(SC_Function, tu), {ssyStack, spm});
                    uint32_t top = emit(OpLoad, tu, {ptrE});
                    uint32_t spNew = emit(OpSelect, tu, {c, spm, sp});
                    emit0(OpStore, {ssySp, spNew});
                    emit0(OpStore, {pcVar, emit(OpSelect, tu, {c, top, cu(b + 1)})});
                    branch(swMerge);
                } else if (!strcmp(op, "exit")) {
                    if (p == 7 && !pneg) { writeOutputs(); branch(loopMerge); }
                    else if (p == 7 && pneg) { /* never */ }
                    else {
                        uint32_t c = rdP(p, pneg), t = m.id(), mg = m.id();
                        emit0(OpSelectionMerge, {mg, 0}); cbranch(c, t, mg);
                        label(t); writeOutputs(); branch(loopMerge);
                        label(mg);
                    }
                } else {
                    predicated(i);
                }
            }
            if (!terminated) { emit0(OpStore, {pcVar, cu(b + 1 < nb ? b + 1 : b)}); branch(swMerge); }
        }
        label(swMerge); branch(cont);
        label(cont); branch(header);
        label(loopMerge); emit0(OpReturn, {}); terminated = true;
    }

    // ---- assemble module
    std::vector<uint32_t> fnAll;
    Mod::put(fnAll, OpFunction, {tvoid, mainId, 0, tfn});
    for (auto& kv : inVars) {
        if (info->flat_mask >> kv.first & 1) Mod::put(m.ann, OpDecorate, {kv.second, 14});
        else if (info->noperspective_mask >> kv.first & 1) Mod::put(m.ann, OpDecorate, {kv.second, 13});
    }
    // body begins with OpLabel(entryL): insert variables right after it
    // locate the first label in body
    size_t lp = 0;
    while (lp < body.size() && (body[lp] & 0xffff) != OpLabel) lp += body[lp] >> 16;
    std::vector<uint32_t> fb(body.begin(), body.begin() + lp + (body[lp] >> 16));
    fb.insert(fb.end(), vars.begin(), vars.end());
    fb.insert(fb.end(), body.begin() + lp + (body[lp] >> 16), body.end());
    fnAll.insert(fnAll.end(), fb.begin(), fb.end());
    Mod::put(fnAll, OpFunctionEnd, {});

    out.clear();
    out.push_back(0x07230203); out.push_back(0x00010300); out.push_back(0); out.push_back(m.nid + 1); out.push_back(0);
    Mod::put(out, OpCapability, {1});  // Shader
    if (needImgQuery) Mod::put(out, OpCapability, {50});  // ImageQuery
    if (info->uses_global_memory) {
        Mod::put(out, OpCapability, {11});     // Int64
        Mod::put(out, OpCapability, {5347});   // PhysicalStorageBufferAddresses
        auto s = str_words("SPV_KHR_physical_storage_buffer");
        out.push_back(((uint32_t)(s.size() + 1) << 16) | OpExtension);
        out.insert(out.end(), s.begin(), s.end());
    }
    {
        std::vector<uint32_t> w{gl}; auto s = str_words("GLSL.std.450"); w.insert(w.end(), s.begin(), s.end());
        out.push_back(((uint32_t)(w.size() + 1) << 16) | OpExtInstImport);
        out.insert(out.end(), w.begin(), w.end());
    }
    Mod::put(out, OpMemoryModel, {info->uses_global_memory ? 5348u : 0u, 1});  // Logical / PhysicalStorageBuffer64, GLSL450
    {
        std::vector<uint32_t> w{(uint32_t)(stage == Stage::Vertex ? 0 : 4), mainId};
        auto s = str_words("main"); w.insert(w.end(), s.begin(), s.end());
        w.insert(w.end(), iface.begin(), iface.end());
        out.push_back(((uint32_t)(w.size() + 1) << 16) | OpEntryPoint);
        out.insert(out.end(), w.begin(), w.end());
    }
    if (stage == Stage::Fragment) Mod::put(out, OpExecutionMode, {mainId, 7});  // OriginUpperLeft
    out.insert(out.end(), m.ann.begin(), m.ann.end());
    out.insert(out.end(), m.types.begin(), m.types.end());
    out.insert(out.end(), fnAll.begin(), fnAll.end());
}

// patch 184: a plain listing of a shader's machine code (address, scheduling predicate, name, raw words) for the log, so a cutout that is not
// being applied can be read without the shader file
void list_ops(const uint8_t* code, size_t n, std::vector<std::string>& lines) {
    for (size_t j = 0; (j + 1) * 8 <= n; j++) {
        if (j % 4 == 0) continue;
        uint64_t w; memcpy(&w, code + j * 8, 8);
        if (w == 0) break;
        const char* op = find_op(w);
        char b[160]; snprintf(b, sizeof b, "%04zx p%d%s %-8s %016llx", j * 8, (int)((w >> 16) & 7), ((w >> 19) & 1) ? "!" : " ", op ? op : "???", (unsigned long long)w);
        lines.push_back(b);
    }
}

bool translate(const uint8_t* code, size_t size, Stage stage, std::vector<uint32_t>& spv, XlateInfo& info, std::string& err) {
    Xl x;
    x.stage = stage;
    x.info = &info;
    try { x.run(code, size, spv); }
    catch (const Unsupported& e) { err = e.what(); return false; }
    return true;
}

}  // namespace mx
