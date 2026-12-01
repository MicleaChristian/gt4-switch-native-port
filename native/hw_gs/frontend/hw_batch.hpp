// HWR batch model and batch analysis: vertex trace, ST rounding, overlap and
// draw lists (chapter 02.4, 02.9, 02.10).
// Copyright 2026 GT4Recomp contributors. Licensed under the MIT License (see LICENSE).
// Written from the TASK-026 specification (docs/hw-renderer-spec) (clean room).
#pragma once

#include <cstdint>
#include <vector>

#include "hw_clut.hpp"
#include "hw_gs_counters.hpp"
#include "hw_gs_registers.hpp"
#include "hw_gs_types.hpp"
#include "hw_strip3d.hpp"

namespace hwgs {

// One kicked vertex after XYOFFSET and with the latched RGBAQ, ST/UV and FOG.
struct Vertex {
    int32_t x4 = 0;       // 12.4 window coordinates (XYOFFSET applied)
    int32_t y4 = 0;
    uint32_t z = 0;
    uint8_t r = 0, g = 0, b = 0, a = 0;
    uint8_t fog = 0;
    float q = 1.0f;
    float s = 0.0f;
    float t = 0.0f;
    uint32_t u = 0;       // 10.4 texels (UV addressing)
    uint32_t v = 0;
};

// Inclusive pixel rectangle. Empty when x0 > x1 or y0 > y1.
struct PixelRect {
    int32_t x0 = 0, y0 = 0, x1 = -1, y1 = -1;
    bool Empty() const { return x0 > x1 || y0 > y1; }
};

PixelRect IntersectRects(const PixelRect& a, const PixelRect& b);
PixelRect UnionRects(const PixelRect& a, const PixelRect& b);
bool RectsOverlap(const PixelRect& a, const PixelRect& b);

struct PrimRecord {
    PrimType type = PrimType::Point;
    uint32_t first = 0;   // index into Batch::vertices
    uint32_t count = 0;   // vertices of this primitive (1, 2 or 3)
    PixelRect rect;       // pixel coverage (clipped to scissor when drawn)
};

// Register snapshot taken with the first primitive of a batch (chapter 02.5).
struct BatchState {
    EnvironmentRegs env;
    ContextRegs ctx;
    uint32_t contextIndex = 0;
    uint64_t effectivePrim = 0;
    uint32_t clutGeneration = 0;
};

// Chapter 02.9 facts over all vertices of a batch.
struct VertexTrace {
    int32_t xMin = 0, xMax = -1, yMin = 0, yMax = -1;  // pixels
    uint32_t zMin = 0, zMax = 0;
    uint8_t fogMin = 0, fogMax = 0;
    float texelUMin = 0.0f, texelUMax = 0.0f;
    float texelVMin = 0.0f, texelVMax = 0.0f;
    bool texelNaN = false;
    float qMin = 0.0f, qMax = 0.0f;
    uint8_t rgbaMin[4] = {0, 0, 0, 0};
    uint8_t rgbaMax[4] = {0, 0, 0, 0};
    // Bit set = constant over the batch: 0..3 R G B A, 4 x, 5 y, 6 z, 7 f, 8 s, 9 t, 10 q.
    uint32_t constantMask = 0;
    uint8_t vertexAlphaMin = 0, vertexAlphaMax = 0;
    uint8_t fragmentAlphaMin = 0, fragmentAlphaMax = 0;
    enum class Filter : uint8_t { Nearest, Linear, Either };
    Filter filter = Filter::Nearest;
    bool unsafeQ = false;
};

struct Batch {
    BatchState state;
    PrimClass cls = PrimClass::Invalid;
    std::vector<Vertex> vertices;
    std::vector<PrimRecord> prims;
    PixelRect drawRect;
    FlushReason reason = FlushReason::Count;
    VertexTrace trace;
    // NX-2026-12-01-FT: strips the renderer transforms itself (hw_strip3d.hpp). A batch holds either these or
    // primitives. With strips, `vertices` holds four corners that only carry the bounds of the strips' texture
    // coordinates and of the drawn area, for the code that sizes texture reads.
    std::vector<gt4::strip3d::Head> strips;
    std::vector<uint8_t> stripData;  // NX-2026-12-01-GC: the records' vertex data, one after another (Head::data_at)
    // NX-2026-12-01-GD: a batch may hold strip records and primitives together. `segments` is then the draw
    // order: runs of primitives (first, count in `prims`) and runs of records (first, count in `strips`). It is
    // empty for a batch without records. `stripCorner` is the index in `vertices` of the four corner vertices
    // that carry the records' bounds (no primitive refers to them), or -1.
    struct Segment {
        uint32_t first = 0, count = 0;
        bool strips = false;
    };
    std::vector<Segment> segments;
    int32_t stripCorner = -1;

    bool Empty() const { return prims.empty() && strips.empty(); }
    void Clear();
};

// Chapter 02.4: the number of mantissa bits to clear for S (and T) given the
// unbiased exponents of S (or T) and Q. Vector: S = 0.5, Q = 1.0 gives 10.
uint32_t StMantissaBits(int exponentComponent, int exponentQ);

// Unbiased exponent of a float (zero and subnormals report -127).
int UnbiasedExponent(float value);

// Clears the lowest `bits` mantissa bits (truncation towards zero).
float ClearMantissaLowBits(float value, uint32_t bits);

// Chapter 02.4 applied to the batch when it is textured with STQ coordinates
// and is a sprite batch or has constant Z. constantZ is the caller's check.
// Returns true when rounding was applied.
bool ApplyStRounding(Batch& batch, bool constantZ);

// Texel coordinates of one vertex (chapter 01.5). Returns false when a result is NaN.
bool TexelCoordinates(const Vertex& vertex, bool fst, uint32_t twLog2, uint32_t thLog2,
                      float& u, float& v);

// Chapter 02.9 vertex trace. palette may be null (indexed alpha is then the full range).
VertexTrace ComputeVertexTrace(const Batch& batch, const clut::Palette* palette);

// Chapter 02.10 classification of whether primitives of a batch overlap.
enum class OverlapKind : uint8_t { None, Possible, Unknown };
OverlapKind ClassifyOverlap(const Batch& batch);

// Chapter 02.10 draw list for sprite batches: groups in draw order with bounds
// expanded by one pixel for bilinear sampling.
struct DrawGroup {
    PixelRect bounds;
    uint32_t primitiveCount = 0;
};
std::vector<DrawGroup> BuildSpriteDrawList(const Batch& batch);

// Conservative block footprint of a buffer (chapter 02 transfer and flush
// overlap checks): widthUnits are 64-pixel units, height in pixels.
uint32_t FootprintBlocks(uint32_t widthUnits, uint32_t heightPixels);

// True when two block ranges (with 16384-block wrap) share a block.
bool BlockRangesOverlap(uint32_t begin0, uint32_t count0, uint32_t begin1, uint32_t count1);
// The block-by-block definition the constant-time version must equal (fixture reference, IN-360).
bool BlockRangesOverlapByWalk(uint32_t begin0, uint32_t count0, uint32_t begin1, uint32_t count1);

}  // namespace hwgs
