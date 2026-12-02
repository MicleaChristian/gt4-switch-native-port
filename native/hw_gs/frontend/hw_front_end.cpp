// Copyright 2026 GT4Recomp contributors. Licensed under the MIT License (see LICENSE).
// Written from the TASK-026 specification (docs/hw-renderer-spec) (clean room).
#include "hw_front_end.hpp"

#include <bit>

#include <algorithm>
#include <cmath>
#include <limits>

namespace hwgs {
namespace {

constexpr uint64_t kTestMask = MaskBits(0, 18);
constexpr uint64_t kScissorMask = MaskBits(0, 10) | MaskBits(16, 26) | MaskBits(32, 42) | MaskBits(48, 58);
constexpr uint64_t kXyoffsetMask = MaskBits(0, 15) | MaskBits(32, 47);
constexpr uint64_t kAlphaMask = MaskBits(0, 39);
constexpr uint64_t kFogcolMask = MaskBits(0, 23);
constexpr uint64_t kFrameMask = MaskBits(0, 8) | MaskBits(16, 21) | MaskBits(24, 29) | MaskBits(32, 63);
constexpr uint64_t kZbufMask = MaskBits(0, 8) | MaskBits(24, 27) | MaskBits(32, 32);
constexpr uint64_t kTex0BaseMask = MaskBits(0, 36);
constexpr uint64_t kTex0IndexedMask = MaskBits(51, 54) | MaskBits(56, 60);
constexpr uint64_t kTex1Mask = MaskBits(0, 0) | MaskBits(2, 9) | MaskBits(19, 20) | MaskBits(32, 43);
constexpr uint64_t kClampMask = MaskBits(0, 43);
constexpr uint64_t kTexaMask = MaskBits(0, 7) | MaskBits(15, 15) | MaskBits(32, 39);
constexpr uint64_t kAllBits = ~uint64_t{0};
constexpr uint32_t kZtstAlways = 1;

constexpr uint32_t kLimitPointLine = 16379;
constexpr uint32_t kLimitSprite = 32765;
constexpr uint32_t kLimitTriangle = 65532;

bool Dirty(uint64_t live, uint64_t snap, uint64_t mask) { return ((live ^ snap) & mask) != 0; }

bool Bit(uint64_t value, unsigned index) { return ((value >> index) & 1u) != 0; }

bool Tme(uint64_t prim) { return Bit(prim, primbit::kTme); }
bool Fst(uint64_t prim) { return Bit(prim, primbit::kFst); }

bool CanWriteColour(uint64_t testReg) {
    const bool cannot = test::Ate(testReg) == 1u && test::Atst(testReg) == kAtstNever &&
                        (test::Afail(testReg) & 1u) == 0u && test::Date(testReg) == 0u;
    return !cannot;
}

bool CanWriteZ(uint64_t testReg) {
    return test::Atst(testReg) != kAtstNever || test::Ate(testReg) == 0u ||
           test::Afail(testReg) == kAfailZbOnly;
}

// Colour channels written by a FRAME register (chapter 02.6 cond. 2): the
// format's channels minus byte lanes that FBMSK protects completely.
uint32_t FrameWrittenChannels(uint64_t frame) {
    uint32_t channels = PsmChannelMask(frame::Psm(frame));
    const uint32_t mask = frame::Fbmsk(frame);
    for (uint32_t lane = 0; lane < 4; ++lane) {
        if (((mask >> (8u * lane)) & 0xFFu) == 0xFFu) {
            channels &= ~(1u << lane);
        }
    }
    return channels;
}

// Texture (or palette) level base for level 0..6 (chapter 01.1, MIPTBP layout).
uint32_t LevelBase(const ContextRegs& ctx, uint32_t level) {
    if (level == 0u) {
        return tex0::Tbp0(ctx.tex0);
    }
    if (level <= 3u) {
        const unsigned shift = 20u * (level - 1u);
        return static_cast<uint32_t>(BitRange(ctx.miptbp1, shift, shift + 13u));
    }
    const unsigned shift = 20u * (level - 4u);
    return static_cast<uint32_t>(BitRange(ctx.miptbp2, shift, shift + 13u));
}

// Wrap or clamp of one texel axis (chapter 01.5 addressing).
void WrapAxis(uint32_t mode, int32_t lo, int32_t hi, int32_t size, uint32_t minv, uint32_t maxv,
              int32_t& outLo, int32_t& outHi) {
    const int32_t regionMin = static_cast<int32_t>(minv);
    const int32_t regionMax = static_cast<int32_t>(maxv);
    switch (mode) {
        case 1u:  // clamp
            outLo = std::clamp(lo, 0, size - 1);
            outHi = std::clamp(hi, 0, size - 1);
            break;
        case 2u:  // region clamp
            outLo = std::clamp(lo, regionMin, regionMax);
            outHi = std::clamp(hi, regionMin, regionMax);
            break;
        case 3u:  // region repeat: (u & MINU) | MAXU
            outLo = (lo & regionMin) | regionMax;
            outHi = (hi & regionMin) | regionMax;
            if (outLo > outHi) {
                std::swap(outLo, outHi);
            }
            break;
        default:  // repeat
            if (hi - lo + 1 >= size) {
                outLo = 0;
                outHi = size - 1;
            } else {
                outLo = lo & (size - 1);
                outHi = hi & (size - 1);
                if (outLo > outHi) {
                    outLo = 0;
                    outHi = size - 1;
                }
            }
            break;
    }
}

void PackLe64(uint64_t value, uint8_t* out) {
    for (int i = 0; i < 8; ++i) {
        out[i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

}  // namespace

FrontEnd::FrontEnd(FrontEndOptions options, BatchSink& batches, SyncSink& sync, TransferSink& memory)
    : options_(options),
      batches_(batches),
      sync_(sync),
      memory_(memory),
      parser_(counters_),
      clut_(counters_),
      transfers_(memory_, MakeTransferHooks(), counters_) {
    zeroMemory_.assign(kLocalMemoryBytes, 0);
    parser_.SetFastStrips(options_.fastPaths);  // IN-366
    localMemory_ = zeroMemory_.data();
    clut_.SetAlwaysLoad(options.clutAlwaysLoad);
}

TransferHooks FrontEnd::MakeTransferHooks() {
    TransferHooks hooks;
    hooks.beforeUpload = [this](const UploadCommit& commit) {
        if (batch_.Empty()) {
            return;
        }
        if (BatchTouches(commit.dbp, FootprintBlocks(commit.dbw, commit.dsay + commit.rrh), true)) {
            counters_.Add(Counter::TransferOverlapFlushes);
            inTransferHook_ = true;
            FlushBatch(FlushReason::Transfer);
            inTransferHook_ = false;
        }
    };
    hooks.afterUpload = [this](const UploadCommit& commit) {
        clut_.NoteBlocksWritten(commit.dbp, FootprintBlocks(commit.dbw, commit.dsay + commit.rrh));
    };
    hooks.beforeMove = [this](const LocalMoveCommit& move) {
        if (batch_.Empty()) {
            return;
        }
        const bool touches =
            BatchTouches(move.sbp, FootprintBlocks(move.sbw, move.ssay + move.rrh), false) ||
            BatchTouches(move.dbp, FootprintBlocks(move.dbw, move.dsay + move.rrh), true);
        if (touches) {
            counters_.Add(Counter::TransferOverlapFlushes);
            inTransferHook_ = true;
            FlushBatch(FlushReason::Transfer);
            inTransferHook_ = false;
        }
    };
    hooks.beforeRead = [this](const LocalToHostSetup& setup) {
        if (batch_.Empty()) {
            return;
        }
        if (BatchTouches(setup.sbp, FootprintBlocks(setup.sbw, setup.ssay + setup.rrh), false)) {
            counters_.Add(Counter::TransferOverlapFlushes);
            inTransferHook_ = true;
            FlushBatch(FlushReason::Transfer);
            inTransferHook_ = false;
        }
    };
    return hooks;
}

}  // namespace hwgs
// NX-2026-11-28-DS: see the palette load in FrontEnd (beforeLocalRead_). Set by the Switch program.
extern "C" {
int gt4_clut_exact_read = 1;
// NX-2026-11-28-DY: 1 = the whole vertex trace for every batch (the desktop tools need it); the
// Switch program sets 0 unless `vtrace.on` is present. See FlushBatch.
int gt4_vertex_trace_full = 1;
}
namespace hwgs {

void FrontEnd::SetBeforeLocalRead(std::function<void(const BlockRange&)> callback) {
    beforeLocalRead_ = std::move(callback);
}

void FrontEnd::SetClutLoaded(std::function<void(const clut::Tex0Write&)> callback) {
    clutLoaded_ = std::move(callback);
}

void FrontEnd::SetLocalMemory(const uint8_t* localMemory) {
    localMemory_ = localMemory != nullptr ? localMemory : zeroMemory_.data();
}

void FrontEnd::GifTransfer(uint32_t path, const Qword* qwords, size_t count) {
    parser_.Transfer(path, qwords, count, *this);
}

bool FrontEnd::GifBusy(uint32_t path) const { return parser_.Busy(path); }

void FrontEnd::GifPathOneEnd() { parser_.EndPathOnePacket(); }

void FrontEnd::GifReset(uint32_t pathMask) {
    parser_.Reset(pathMask);
    transfers_.ForceTrxdirIdle();
}

void FrontEnd::ImageQword(uint32_t path, const Qword& qword) {
    (void)path;
    uint8_t bytes[16];
    PackLe64(qword.lo, bytes);
    PackLe64(qword.hi, bytes + 8);
    transfers_.AcceptData(bytes, sizeof(bytes));
}

// IN-353: a run of image qwords is packed once and handed to the transfer unit in as few calls as possible
// (one per transfer it completes); the bytes, commits and discard counts equal ImageQword per qword.
void FrontEnd::ImageQwords(uint32_t path, const Qword* qwords, size_t count) {
    (void)path;
    // On a little-endian host a Qword {lo, hi} already holds the 16 bytes in GS order (IN-360: no repacking).
    const uint8_t* bytes = nullptr;
    if constexpr (std::endian::native == std::endian::little && sizeof(Qword) == 16) {
        bytes = reinterpret_cast<const uint8_t*>(qwords);
    } else {
        imageBytes_.resize(count * 16);
        for (size_t i = 0; i < count; ++i) {
            PackLe64(qwords[i].lo, imageBytes_.data() + 16 * i);
            PackLe64(qwords[i].hi, imageBytes_.data() + 16 * i + 8);
        }
        bytes = imageBytes_.data();
    }
    size_t done = 0;
    while (done < count) {
        done += transfers_.AcceptImageQwords(bytes + 16 * done, count - done);
    }
}

void FrontEnd::StripVertices(const StripVertex* vertices, size_t count) {
    // IN-467: in a triangle strip a vertex only matters to the drawing kicks up to two vertices after it, and most of
    // GT4's strip vertices do not draw (ADC). Of a run of non-drawing kicks the first goes through Kick (the flush
    // decision: nothing it reads changes during the run) and the last two (the queue the next kick needs, and the
    // registers it leaves); the ones between only count, as Kick would count them.
    const bool skipRuns =
        options_.fastPaths && static_cast<PrimType>(registers_.EffectivePrim() & 7u) == PrimType::TriangleStrip;
    if (skipRuns && options_.stripRun) {  // NX-2026-11-29-EL
        StripRun(vertices, count);
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        st_ = vertices[i].st;  // WriteRegister(ST) and WriteRegister(RGBAQ) only store these
        rgbaq_ = vertices[i].rgbaq;
        Kick(vertices[i].kick);
        if (skipRuns && !vertices[i].kick.drawing) {
            size_t end = i + 1;
            while (end < count && !vertices[end].kick.drawing) ++end;
            if (end - i > 3u) {
                const size_t skipped = end - i - 3u;
                counters_.Add(Counter::Vertices, skipped);
                counters_.Add(Counter::PrimsSkipped, skipped);
                i += skipped;
            }
        }
    }
}

// NX-2026-11-29-EL: StripVertices for a triangle strip with the fast paths on, as one loop. Per vertex it does what
// Kick does, in the same order (fog, the vertex into the queue, the flush decision, then either the queue advance of
// a non-drawing kick or the candidate, ShouldDraw, the auto-flush test, the snapshot, AppendPrimitive and the
// capacity flush), and the IN-467 skip of non-drawing runs is the same. What changes is where values come from: a
// strip packet writes no register, and a flush changes only the batch, so PRIM, the context, XYOFFSET and SCISSOR
// are read once; the three vertices of a triangle are read in the queue instead of being copied into a candidate
// and then into a local array. Run EK, race: Kick, ShouldDraw, AppendPrimitive, MakeVertex, BuildCandidate and
// StripVertices were 15% of the GS thread, for about 520 batches per frame.
void FrontEnd::StripRun(const StripVertex* vertices, size_t count) {
    const uint64_t prim = registers_.EffectivePrim();
    const uint32_t typeBits = static_cast<uint32_t>(prim & 7u);
    const PrimType type = PrimType::TriangleStrip;
    const PrimClass cls = ClassOfType(typeBits);
    const uint32_t contextIndex = static_cast<uint32_t>((prim >> primbit::kCtxt) & 1u);
    const ContextRegs& ctx = registers_.Context(contextIndex);
    const int32_t offsetX = static_cast<int32_t>(BitRange(ctx.xyoffset, 0, 15));
    const int32_t offsetY = static_cast<int32_t>(BitRange(ctx.xyoffset, 32, 47));
    // ShouldDraw's scissor and cull rectangle.
    PixelRect scissorRect;
    scissorRect.x0 = static_cast<int32_t>(BitRange(ctx.scissor, 0, 10));
    scissorRect.x1 = static_cast<int32_t>(BitRange(ctx.scissor, 16, 26));
    scissorRect.y0 = static_cast<int32_t>(BitRange(ctx.scissor, 32, 42));
    scissorRect.y1 = static_cast<int32_t>(BitRange(ctx.scissor, 48, 58));
    const bool scissorOk = scissorWritten_ && scissorRect.x1 >= scissorRect.x0 && scissorRect.y1 >= scissorRect.y0;
    const int32_t cullX0 = scissorRect.x0 * 16 - 8;
    const int32_t cullX1 = scissorRect.x1 * 16 + 8;
    const int32_t cullY0 = scissorRect.y0 * 16 - 8;
    const int32_t cullY1 = scissorRect.y1 * 16 + 8;
    const bool autoflushPossible = options_.autoflush == AutoflushMode::All;  // Sprites mode never splits triangles

    for (size_t i = 0; i < count; ++i) {
        const StripVertex& in = vertices[i];
        st_ = in.st;
        rgbaq_ = in.rgbaq;
        const GifKick& kick = in.kick;
        if (kick.hasFog) {
            fog_ = kick.fog;
        }
        {
            Vertex vertex;  // MakeVertex
            vertex.x4 = static_cast<int32_t>(kick.x) - offsetX;
            vertex.y4 = static_cast<int32_t>(kick.y) - offsetY;
            vertex.z = kick.z;
            vertex.r = static_cast<uint8_t>(BitRange(rgbaq_, 0, 7));
            vertex.g = static_cast<uint8_t>(BitRange(rgbaq_, 8, 15));
            vertex.b = static_cast<uint8_t>(BitRange(rgbaq_, 16, 23));
            vertex.a = static_cast<uint8_t>(BitRange(rgbaq_, 24, 31));
            vertex.q = BitsToFloat(static_cast<uint32_t>(rgbaq_ >> 32));
            vertex.s = BitsToFloat(static_cast<uint32_t>(st_));
            vertex.t = BitsToFloat(static_cast<uint32_t>(st_ >> 32));
            vertex.u = static_cast<uint32_t>(BitRange(uv_, 0, 13));
            vertex.v = static_cast<uint32_t>(BitRange(uv_, 16, 29));
            vertex.fog = fog_;
            queue_.push_back(vertex);
        }
        counters_.Add(Counter::Vertices);

        if (!batch_.Empty()) {
            const ContextRegs& liveSnapCtx = registers_.Context(batch_.state.contextIndex);
            const bool classChanged = cls != batch_.cls;
            const bool xyoffsetDirty = Dirty(liveSnapCtx.xyoffset, batch_.state.ctx.xyoffset, kXyoffsetMask);
            if ((kick.drawing || classChanged || xyoffsetDirty) && flushDecisionStale_) {
                if (const std::optional<FlushReason> reason = DecideFlush()) {
                    FlushBatch(*reason);
                } else {
                    flushDecisionStale_ = false;
                }
            }
        }

        if (!kick.drawing) {
            if (queue_.size() >= 3u) {
                counters_.Add(Counter::PrimsSkipped);
                queue_.erase_first();
            }
            // IN-467 (as in StripVertices): the middle of a run of non-drawing kicks only counts.
            size_t end = i + 1;
            while (end < count && !vertices[end].kick.drawing) ++end;
            if (end - i > 3u) {
                const size_t skipped = end - i - 3u;
                counters_.Add(Counter::Vertices, skipped);
                counters_.Add(Counter::PrimsSkipped, skipped);
                i += skipped;
            }
            continue;
        }

        const size_t n = queue_.size();
        if (n < 3u) {
            continue;  // BuildCandidate: not enough vertices yet (Kick returns before the queue advance)
        }
        const Vertex& v0 = queue_[n - 3];
        const Vertex& v1 = queue_[n - 2];
        const Vertex& v2 = queue_[n - 1];

        // ShouldDraw for a triangle.
        PixelRect rect;
        bool drawable = scissorOk;
        if (drawable) {
            const int32_t minX = std::min(std::min(v0.x4, v1.x4), v2.x4);
            const int32_t maxX = std::max(std::max(v0.x4, v1.x4), v2.x4);
            const int32_t minY = std::min(std::min(v0.y4, v1.y4), v2.y4);
            const int32_t maxY = std::max(std::max(v0.y4, v1.y4), v2.y4);
            if ((v0.x4 == v1.x4 && v0.y4 == v1.y4) || (v0.x4 == v2.x4 && v0.y4 == v2.y4) || (v1.x4 == v2.x4 && v1.y4 == v2.y4)) {
                drawable = false;  // degenerate triangle
            } else if (maxX < cullX0 || minX > cullX1 || maxY < cullY0 || minY > cullY1) {
                drawable = false;
            } else {
                PixelRect raw;
                const int32_t coverX0 = (minX + 15) & ~15;
                const int32_t coverX1 = (maxX - 1) & ~15;
                const int32_t coverY0 = (minY + 15) & ~15;
                const int32_t coverY1 = (maxY - 1) & ~15;
                if (coverX0 > coverX1 || coverY0 > coverY1) {
                    if (options_.cullUncovered) {
                        drawable = false;
                    } else {
                        raw = PixelRect{minX >> 4, minY >> 4, (maxX - 1) >> 4, (maxY - 1) >> 4};
                        if (raw.x1 < raw.x0) raw.x1 = raw.x0;
                        if (raw.y1 < raw.y0) raw.y1 = raw.y0;
                    }
                } else {
                    raw = PixelRect{coverX0 >> 4, coverY0 >> 4, coverX1 >> 4, coverY1 >> 4};
                }
                if (drawable) {
                    rect = IntersectRects(raw, scissorRect);
                    drawable = !rect.Empty();
                }
            }
        }

        if (drawable) {
            if (autoflushPossible && !batch_.Empty()) {
                Candidate candidate;
                candidate.count = 3;
                candidate.vertices[0] = v0;
                candidate.vertices[1] = v1;
                candidate.vertices[2] = v2;
                if (AutoflushWanted(candidate, type)) {
                    counters_.Add(Counter::AutoflushSplits);
                    FlushBatch(FlushReason::Autoflush);
                }
            }
            if (batch_.Empty()) {
                TakeSnapshot(contextIndex);
            }
            // AppendPrimitive for a triangle.
            PrimRecord record;
            record.type = type;
            record.first = static_cast<uint32_t>(batch_.vertices.size());
            record.count = 3;
            record.rect = rect;
            batch_.vertices.push_back(v0);
            batch_.vertices.push_back(v1);
            batch_.vertices.push_back(v2);
            batch_.prims.push_back(record);
            // NX-2026-12-01-GD: in a batch that also holds strip records, the draw order.
            if (!batch_.segments.empty()) {
                if (batch_.segments.back().strips) {
                    batch_.segments.push_back(Batch::Segment{static_cast<uint32_t>(batch_.prims.size() - 1u), 1u, false});
                } else {
                    ++batch_.segments.back().count;
                }
            }
            batch_.drawRect = UnionRects(batch_.drawRect, rect);
            counters_.Add(Counter::PrimsEmitted);
            const uint32_t limit = batch_.cls == PrimClass::Sprite     ? kLimitSprite
                                   : batch_.cls == PrimClass::Triangle ? kLimitTriangle
                                                                       : kLimitPointLine;
            if (batch_.vertices.size() >= limit) {
                FlushBatch(FlushReason::Capacity);
            }
        } else {
            counters_.Add(Counter::PrimsSkipped);
        }
        queue_.erase_first();
    }
}

extern "C" {
extern void (*gt4_gs_native_marker_hook)(std::uint64_t data);  // hw_gs_registers.cpp
extern const unsigned char *gt4_gs_marker_image;  // NX-2026-12-02-GK, hw_gs_registers.cpp
extern unsigned long long gt4_gs_marker_image_qwords;
extern void (*gt4_gs_marker_image_done)();
extern const void *(*gt4_gs_strip_fetch_hook)(std::uint32_t number);  // NX-2026-12-01-FT, hw_gs_registers.cpp
extern int (*gt4_gs_strip_data_hook)(std::uint32_t number);  // NX-2026-12-01-GI
extern int gt4_gs_strip_gpu;
extern int gt4_gs_strip_mix;  // NX-2026-12-01-GD
extern unsigned long long gt4_gs_strip_counts[4];
}

// NX-2026-12-01-FT: a strip record named by a marker in the stream (hw_strip3d.hpp). The packet it stands for held
// the record's vertices transformed, as PACKED STQ, RGBAQ, XYZ2; its tag has already written PRIM.
//
// With gt4_gs_strip_gpu the record goes into the batch as it is and the renderer transforms it. A batch then holds
// only records, and it ends as an ordinary batch ends: on the flush rules (DecideFlush reads the registers and the
// snapshot, not the vertices), on a transfer, a VBlank, or when a primitive arrives. The bounds a batch of
// primitives gets from its vertices are, for records: the drawn area = the range of the records' window
// coordinates (gt4::strip3d::bounds, one pixel wider on every side, inside the scissor rectangle), the texture
// coordinates = the range of the records' own (they are s / q already). The rules that look at single primitives
// (the cull rectangle, degenerate and uncovered triangles, the auto-flush of a batch that draws over its own
// texture) are not applied; the rasteriser drops what covers no pixel.
//
// Otherwise, or for a record the renderer cannot take as it is (flat shading, fog without a fog value in the
// vertices, UV addressing, not a triangle strip), the arithmetic runs here and the result goes through the strip code as the packet's vertices would.
void FrontEnd::NativeStrip(uint32_t number) {
    const auto* record = static_cast<const gt4::strip3d::Record*>(gt4_gs_strip_fetch_hook(number));
    if (record == nullptr) {
        ++gt4_gs_strip_counts[3];
        return;
    }
    const uint64_t prim = registers_.EffectivePrim();
    const uint32_t contextIndex = static_cast<uint32_t>((prim >> primbit::kCtxt) & 1u);
    const ContextRegs& ctx = registers_.Context(contextIndex);
    const bool direct = gt4_gs_strip_gpu != 0 && static_cast<PrimType>(prim & 7u) == PrimType::TriangleStrip &&
                        Bit(prim, primbit::kIip) && !Fst(prim) && (record->xyzf != 0u || !Bit(prim, primbit::kFge));
    if (!direct) {
        // NX-2026-12-01-GI: this path reads the vertices; a record of a kept piece came without them.
        if (record->piece != 0u && (gt4_gs_strip_data_hook == nullptr || gt4_gs_strip_data_hook(number) == 0)) {
            ++gt4_gs_strip_counts[3];
            return;
        }
        gt4::strip3d::ScreenVertex screen[gt4::strip3d::kMaxVertices];
        StripVertex vertices[gt4::strip3d::kMaxVertices];
        gt4::strip3d::transform(*record, screen);
        for (uint32_t k = 0; k < record->vertices; ++k) {
            const gt4::strip3d::ScreenVertex& v = screen[k];
            vertices[k].st = static_cast<uint64_t>(v.s) | (static_cast<uint64_t>(v.t) << 32);
            vertices[k].rgbaq = static_cast<uint64_t>(v.rgba[0]) | (static_cast<uint64_t>(v.rgba[1]) << 8) |
                                (static_cast<uint64_t>(v.rgba[2]) << 16) | (static_cast<uint64_t>(v.rgba[3]) << 24) |
                                (static_cast<uint64_t>(v.q) << 32);
            vertices[k].kick.x = v.x;
            vertices[k].kick.y = v.y;
            vertices[k].kick.z = v.z;
            vertices[k].kick.hasFog = record->xyzf != 0u;
            vertices[k].kick.fog = v.fog;
            vertices[k].kick.drawing = v.drawing;
        }
        StripVertices(vertices, record->vertices);
        ++gt4_gs_strip_counts[1];
        return;
    }

    PixelRect scissorRect;
    scissorRect.x0 = static_cast<int32_t>(BitRange(ctx.scissor, 0, 10));
    scissorRect.x1 = static_cast<int32_t>(BitRange(ctx.scissor, 16, 26));
    scissorRect.y0 = static_cast<int32_t>(BitRange(ctx.scissor, 32, 42));
    scissorRect.y1 = static_cast<int32_t>(BitRange(ctx.scissor, 48, 58));
    if (!scissorWritten_ || scissorRect.x1 < scissorRect.x0 || scissorRect.y1 < scissorRect.y0) {
        ++gt4_gs_strip_counts[3];
        return;  // ShouldDraw: nothing is drawn
    }
    // NX-2026-12-01-FV: the pixels the record can touch. NX-2026-12-01-GC: from the box of its positions, and the
    // range of its texture coordinates in the same pass (stRange: s low, t low, s high, t high).
    float stRange[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    PixelRect recordRect = scissorRect;
    {
        int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        const bool known = record->piece != 0u ? gt4::strip3d::piece_bounds(*record, x0, y0, x1, y1, stRange)
                                               : gt4::strip3d::box_bounds(*record, record->data, x0, y0, x1, y1, stRange);
        if (known) {
            const int32_t offsetX = static_cast<int32_t>(BitRange(ctx.xyoffset, 0, 15));
            const int32_t offsetY = static_cast<int32_t>(BitRange(ctx.xyoffset, 32, 47));
            const PixelRect raw{((x0 - offsetX) >> 4) - 1, ((y0 - offsetY) >> 4) - 1, ((x1 - offsetX) >> 4) + 1,
                                ((y1 - offsetY) >> 4) + 1};
            recordRect = IntersectRects(raw, scissorRect);
        } else {
            ++gt4_gs_strip_counts[3];
        }
    }
    if (recordRect.Empty()) {
        return;  // outside the scissor rectangle
    }
    counters_.Add(Counter::Vertices, record->vertices);
    // NX-2026-12-01-GD: a record joins the open batch when the flush rules allow it, whether that batch holds
    // records, primitives or both (run GB: a batch held one kind only, and a run of draws that alternated
    // between a native strip and another program's primitives in one GS state was cut at every change: 543 ->
    // 646 batches a frame). The batch keeps the draw order in `segments`. `gt4_gs_strip_mix` = 0 (file
    // `strip3d.nomix`) restores one kind a batch.
    if (!batch_.Empty()) {
        if (!batch_.prims.empty() && (gt4_gs_strip_mix == 0 || batch_.cls != PrimClass::Triangle)) {
            FlushBatch(FlushReason::PrimChanged);
        } else if (const std::optional<FlushReason> reason = DecideFlush()) {
            FlushBatch(*reason);
        } else if (batch_.strips.size() >= 96u || batch_.vertices.size() + 4u >= kLimitTriangle) {
            FlushBatch(FlushReason::Capacity);
        }
    }
    const float s0 = stRange[0], t0 = stRange[1], s1 = stRange[2], t1 = stRange[3];
    if (batch_.Empty()) {
        TakeSnapshot(contextIndex);
    }
    if (batch_.strips.empty()) {
        // The first record of the batch: the primitives before it (if any) are the first run of the draw order,
        // and four corner vertices that no primitive refers to carry the records' bounds.
        if (!batch_.prims.empty()) {
            batch_.segments.push_back(Batch::Segment{0u, static_cast<uint32_t>(batch_.prims.size()), false});
        }
        batch_.drawRect = batch_.prims.empty() ? recordRect : UnionRects(batch_.drawRect, recordRect);
        Vertex corner;
        corner.r = corner.g = corner.b = corner.a = 0x80u;
        corner.q = 1.0f;
        batch_.stripCorner = static_cast<int32_t>(batch_.vertices.size());
        batch_.vertices.insert(batch_.vertices.end(), 4, corner);
        Vertex* corners = batch_.vertices.data() + batch_.stripCorner;
        const int32_t x[4] = {recordRect.x0, recordRect.x1, recordRect.x0, recordRect.x1};
        const int32_t y[4] = {recordRect.y0, recordRect.y0, recordRect.y1, recordRect.y1};
        for (size_t i = 0; i < 4; ++i) {
            corners[i].x4 = x[i] * 16;
            corners[i].y4 = y[i] * 16;
            corners[i].s = (i & 1u) ? s1 : s0;
            corners[i].t = (i & 2u) ? t1 : t0;
        }
        ++gt4_gs_strip_counts[2];
    } else {
        Vertex* corners = batch_.vertices.data() + batch_.stripCorner;
        for (size_t i = 0; i < 4; ++i) {
            corners[i].s = (i & 1u) ? std::max(corners[i].s, s1) : std::min(corners[i].s, s0);
            corners[i].t = (i & 2u) ? std::max(corners[i].t, t1) : std::min(corners[i].t, t0);
        }
        batch_.drawRect = UnionRects(batch_.drawRect, recordRect);
        for (size_t i = 0; i < 4; ++i) {
            corners[i].x4 = ((i & 1u) ? batch_.drawRect.x1 : batch_.drawRect.x0) * 16;
            corners[i].y4 = ((i & 2u) ? batch_.drawRect.y1 : batch_.drawRect.y0) * 16;
        }
    }
    if (!batch_.segments.empty() && batch_.segments.back().strips) {
        ++batch_.segments.back().count;
    } else {
        batch_.segments.push_back(Batch::Segment{static_cast<uint32_t>(batch_.strips.size()), 1u, true});
    }
    // NX-2026-12-01-GC: the head, and the bytes of the record's vertices only.
    {
        gt4::strip3d::Head head = *record;
        head.data_at = static_cast<uint32_t>(batch_.stripData.size());
        batch_.strips.push_back(head);
        if (record->piece == 0u) {  // NX-2026-12-01-GI: a kept piece's vertices are in GPU memory already
            batch_.stripData.insert(batch_.stripData.end(), record->data, record->data + static_cast<size_t>(record->vertices) * 48u);
        }
    }
    ++gt4_gs_strip_counts[0];
}

void FrontEnd::WriteRegister(uint8_t address, uint64_t data) {
    switch (address) {
        case reg::kPrim:
            registers_.Write(address, data, counters_);
            queue_.clear();  // a PRIM write discards a partial primitive
            flushDecisionStale_ = true;
            return;
        case reg::kRgbaq:
            rgbaq_ = data;
            return;
        case reg::kSt:
            st_ = data;
            return;
        case reg::kUv:
            uv_ = data;
            return;
        case reg::kFog:
            fog_ = static_cast<uint8_t>(BitRange(data, 56, 63));
            return;
        case reg::kTexflush: {
            bool texDirty = false;
            if (!batch_.Empty()) {
                const ContextRegs& live = registers_.Context(batch_.state.contextIndex);
                const ContextRegs& snap = batch_.state.ctx;
                const bool indexed = IsIndexedPsm(tex0::Psm(snap.tex0));
                const uint64_t mask = kTex0BaseMask | (indexed ? kTex0IndexedMask : 0u);
                texDirty = Dirty(live.tex0, snap.tex0, mask);
            }
            if (!texDirty) {
                texflushPending_ = true;
                counters_.Add(Counter::TexflushSet);
            }
            return;
        }
        case reg::kBitbltbuf:
            transfers_.WriteBitbltbuf(data);
            return;
        case reg::kTrxpos:
            transfers_.WriteTrxpos(data);
            return;
        case reg::kTrxreg:
            transfers_.WriteTrxreg(data);
            return;
        case reg::kTrxdir:
            transfers_.WriteTrxdir(data);
            return;
        case reg::kHwreg: {
            uint8_t bytes[8];
            PackLe64(data, bytes);
            transfers_.AcceptData(bytes, sizeof(bytes));
            return;
        }
        case reg::kSignal:
        case reg::kLabel:
        case reg::kFinish: {
            const SyncKind kind = address == reg::kSignal   ? SyncKind::Signal
                                  : address == reg::kLabel ? SyncKind::Label
                                                           : SyncKind::Finish;
            const uint32_t id = address == reg::kFinish ? 0u : static_cast<uint32_t>(BitRange(data, 0, 31));
            const uint32_t idMask = address == reg::kFinish ? 0u : static_cast<uint32_t>(BitRange(data, 32, 63));
            if (sync_.OnSync(kind, id, idMask)) {
                FlushBatch(FlushReason::Sync);
            }
            return;
        }
        case reg::kNop:
            // NX-2026-12-01-FO: a marker of the Switch port's native graphics layer (see RegisterFile::Write
            // in hw_gs_registers.cpp); the hook is null everywhere else.
            if (gt4_gs_strip_fetch_hook != nullptr && static_cast<uint32_t>(data >> 32) == gt4::strip3d::kSignature) {
                NativeStrip(static_cast<uint32_t>(data));  // NX-2026-12-01-FT
                return;
            }
            if (gt4_gs_native_marker_hook) gt4_gs_native_marker_hook(data);
            if (gt4_gs_marker_image != nullptr) {
                // NX-2026-12-02-GK: the marker stands for the image data of the transfer armed just before it.
                static_assert(sizeof(Qword) == 16);
                const unsigned char* image = gt4_gs_marker_image;
                const size_t qwords = static_cast<size_t>(gt4_gs_marker_image_qwords);
                gt4_gs_marker_image = nullptr;
                size_t done = 0;
                while (done < qwords) {
                    done += transfers_.AcceptImageQwords(image + 16 * done, qwords - done);
                }
                if (gt4_gs_marker_image_done) gt4_gs_marker_image_done();
            }
            return;
        case reg::kAdPacked:
        case reg::kXyzf2:
        case reg::kXyz2:
        case reg::kXyzf3:
        case reg::kXyz3:
            return;  // kicks arrive through Kick()
        default:
            break;
    }

    const bool isTex0 = address == reg::kTex0One || address == reg::kTex0Two ||
                        address == reg::kTex2One || address == reg::kTex2Two;
    const uint32_t contextIndex = address & 1u;
    const uint32_t oldTbp = isTex0 ? tex0::Tbp0(registers_.Context(contextIndex).tex0) : 0u;

    const RegisterWriteResult result = registers_.Write(address, data, counters_);
    flushDecisionStale_ = true;
    if (!result.recognised) {
        return;
    }
    if (address == reg::kScissorOne || address == reg::kScissorTwo) {
        scissorWritten_ = true;
    }
    if (isTex0) {
        const uint32_t primContext = static_cast<uint32_t>((registers_.EffectivePrim() >> primbit::kCtxt) & 1u);
        const uint32_t newTbp = tex0::Tbp0(registers_.Context(contextIndex).tex0);
        if (newTbp != oldTbp && contextIndex == primContext) {
            texflushPending_ = false;
        }
        OnTex0Write(contextIndex);
    }
}

void FrontEnd::OnTex0Write(uint32_t contextIndex) {
    const ContextRegs& ctx = registers_.Context(contextIndex);
    const EnvironmentRegs& env = registers_.Env();
    clut::Tex0Write write;
    write.psm = tex0::Psm(ctx.tex0);
    write.cbp = tex0::Cbp(ctx.tex0);
    write.cpsm = tex0::Cpsm(ctx.tex0);
    write.csm = tex0::Csm(ctx.tex0);
    write.csa = tex0::Csa(ctx.tex0);
    write.cld = tex0::Cld(ctx.tex0);
    write.texclutCbw = static_cast<uint32_t>(BitRange(env.texclut, 0, 5));
    write.texclutCou = static_cast<uint32_t>(BitRange(env.texclut, 6, 11));
    write.texclutCov = static_cast<uint32_t>(BitRange(env.texclut, 12, 21));

    const bool loaded = clut_.ProcessWrite(write, localMemory_, [this, write, contextIndex]() {
        // Chapter 07.3 step 1: an indexed textured batch, or one that writes the
        // CLUT source, renders with the old palette, so it is flushed first.
        bool flush = false;
        if (!batch_.Empty()) {
            const ContextRegs& snapCtx = batch_.state.ctx;
            if (Tme(batch_.state.effectivePrim) && IsIndexedPsm(tex0::Psm(snapCtx.tex0))) {
                flush = true;
            }
            if (BatchTouches(write.cbp, 4, false)) {
                flush = true;
            }
        }
        if (flush) {
            // TASK-027 CPU survey R9: how many of these flushes keep the batch's texture (only the palette changes).
            const uint64_t base = kTex0BaseMask | kTex0IndexedMask;
            if (((registers_.Context(contextIndex).tex0 ^ batch_.state.ctx.tex0) & base) == 0u) ++clutFlushSameTexture_;
            FlushBatch(FlushReason::ClutLoad);
        }
        if (beforeLocalRead_) {
            // CSM1 palettes sit in one page from CBP (a second page covers an unaligned CBP); CSM2 reads a
            // TEXCLUT row anywhere in a CBW-wide buffer, so the whole memory is reported (rare in GT4).
            // NX-2026-11-28-DS: a CSM1 palette is 16x16 pixels (256 entries) or 8x2 (16 entries) at
            // 0,0 of a buffer whose base is CBP: blocks CBP to CBP+3 in every palette format (the
            // batch test above uses the same four). The two whole pages reported until now reached
            // into render targets that only lie near the palette. Run DR, race: palettes at 03ea8 and
            // 03948 caused a write-back of the 64-wide targets at 03ec0 and 03960 in every frame,
            // two of the three write-backs of such a frame. `clutrange.off` restores the two pages.
            const BlockRange range = write.csm != 0 ? BlockRange{0u, kBlocksTotal}
                                     : gt4_clut_exact_read ? BlockRange{write.cbp, 4u}
                                                           : BlockRange{write.cbp & ~31u, 64u};
            beforeLocalRead_(range);
        }
        if (!inTransferHook_) {
            transfers_.CommitPending(TransferReason::ClutLoad);
        }
    });
    if (loaded && clutLoaded_) clutLoaded_(write);
}

void FrontEnd::Kick(const GifKick& kick) {
    const uint64_t prim = registers_.EffectivePrim();
    const uint32_t typeBits = static_cast<uint32_t>(prim & 7u);
    if (kick.hasFog) {
        fog_ = kick.fog;
    }
    if (typeBits == 7u) {  // reserved type: drop the vertex, reset the queue, draw nothing
        queue_.clear();
        return;
    }
    const PrimType type = static_cast<PrimType>(typeBits);
    const uint32_t contextIndex = static_cast<uint32_t>((prim >> primbit::kCtxt) & 1u);
    queue_.push_back(MakeVertex(kick, registers_.Context(contextIndex)));
    counters_.Add(Counter::Vertices);

    if (!batch_.Empty()) {
        // Chapter 02.5: the decision is taken on every drawing kick; a
        // non-drawing kick only when the class changed or XYOFFSET is dirty.
        const ContextRegs& liveSnapCtx = registers_.Context(batch_.state.contextIndex);
        const bool classChanged = ClassOfType(typeBits) != batch_.cls;
        const bool xyoffsetDirty = Dirty(liveSnapCtx.xyoffset, batch_.state.ctx.xyoffset, kXyoffsetMask);
        if (kick.drawing || classChanged || xyoffsetDirty) {
            // IN-366: DecideFlush reads only the registers and the batch snapshot; while neither changed since it last
            // answered "no flush", it would answer the same.
            if (!options_.fastPaths || flushDecisionStale_) {
                if (const std::optional<FlushReason> reason = DecideFlush()) {
                    FlushBatch(*reason);
                } else {
                    flushDecisionStale_ = false;
                }
            }
        }
    }

    if (options_.fastPaths && !kick.drawing) {
        // IN-366: a non-drawing kick (ADC, about 70-80% of GT4's strip vertices) only advances the queue once the
        // primitive has its vertices, exactly as below without the candidate copy and the cull.
        const size_t needed = type == PrimType::Point ? 1u
                              : (type == PrimType::Line || type == PrimType::LineStrip || type == PrimType::Sprite) ? 2u
                                                                                                                     : 3u;
        if (queue_.size() < needed) {
            return;
        }
        counters_.Add(Counter::PrimsSkipped);
        AdvanceQueue(type);
        return;
    }

    Candidate candidate;
    if (!BuildCandidate(type, candidate)) {
        return;  // not enough vertices yet
    }

    PixelRect rect;
    const bool drawable = kick.drawing && ShouldDraw(candidate, type, contextIndex, rect);
    if (drawable) {
        if (!batch_.Empty() && AutoflushWanted(candidate, type)) {
            counters_.Add(Counter::AutoflushSplits);
            FlushBatch(FlushReason::Autoflush);
        }
        if (batch_.Empty()) {
            TakeSnapshot(contextIndex);
        }
        AppendPrimitive(candidate, type, rect);
        const uint32_t limit = batch_.cls == PrimClass::Sprite     ? kLimitSprite
                               : batch_.cls == PrimClass::Triangle ? kLimitTriangle
                                                                   : kLimitPointLine;
        if (batch_.vertices.size() >= limit) {
            FlushBatch(FlushReason::Capacity);
        }
    } else {
        counters_.Add(Counter::PrimsSkipped);
    }
    AdvanceQueue(type);
}

Vertex FrontEnd::MakeVertex(const GifKick& kick, const ContextRegs& ctx) const {
    Vertex vertex;
    const int32_t offsetX = static_cast<int32_t>(BitRange(ctx.xyoffset, 0, 15));
    const int32_t offsetY = static_cast<int32_t>(BitRange(ctx.xyoffset, 32, 47));
    vertex.x4 = static_cast<int32_t>(kick.x) - offsetX;
    vertex.y4 = static_cast<int32_t>(kick.y) - offsetY;
    vertex.z = kick.z;
    vertex.r = static_cast<uint8_t>(BitRange(rgbaq_, 0, 7));
    vertex.g = static_cast<uint8_t>(BitRange(rgbaq_, 8, 15));
    vertex.b = static_cast<uint8_t>(BitRange(rgbaq_, 16, 23));
    vertex.a = static_cast<uint8_t>(BitRange(rgbaq_, 24, 31));
    vertex.q = BitsToFloat(static_cast<uint32_t>(rgbaq_ >> 32));
    vertex.s = BitsToFloat(static_cast<uint32_t>(st_));
    vertex.t = BitsToFloat(static_cast<uint32_t>(st_ >> 32));
    vertex.u = static_cast<uint32_t>(BitRange(uv_, 0, 13));
    vertex.v = static_cast<uint32_t>(BitRange(uv_, 16, 29));
    vertex.fog = fog_;
    return vertex;
}

bool FrontEnd::BuildCandidate(PrimType type, Candidate& candidate) const {
    const size_t n = queue_.size();
    switch (type) {
        case PrimType::Point:
            if (n < 1) return false;
            candidate.count = 1;
            candidate.vertices[0] = queue_[n - 1];
            return true;
        case PrimType::Line:
        case PrimType::LineStrip:
        case PrimType::Sprite:
            if (n < 2) return false;
            candidate.count = 2;
            candidate.vertices[0] = queue_[n - 2];
            candidate.vertices[1] = queue_[n - 1];
            return true;
        case PrimType::Triangle:
        case PrimType::TriangleStrip:
            if (n < 3) return false;
            candidate.count = 3;
            candidate.vertices[0] = queue_[n - 3];
            candidate.vertices[1] = queue_[n - 2];
            candidate.vertices[2] = queue_[n - 1];
            return true;
        case PrimType::TriangleFan:
            if (n < 3) return false;
            candidate.count = 3;
            candidate.vertices[0] = queue_[0];
            candidate.vertices[1] = queue_[n - 2];
            candidate.vertices[2] = queue_[n - 1];
            return true;
        default:
            return false;
    }
}

void FrontEnd::AdvanceQueue(PrimType type) {
    switch (type) {
        case PrimType::LineStrip:
        case PrimType::TriangleStrip:
            queue_.erase_first();  // advance by one vertex
            break;
        case PrimType::TriangleFan:
            queue_.keep_first_and_last();  // keep centre and last
            break;
        default:
            queue_.clear();  // lists and sprites drop the queued vertices
            break;
    }
}

bool FrontEnd::ShouldDraw(const Candidate& candidate, PrimType type, uint32_t contextIndex,
                          PixelRect& rect) const {
    if (!scissorWritten_) {
        return false;  // cull rectangle is "nothing" until SCISSOR is written
    }
    const uint64_t scissor = registers_.Context(contextIndex).scissor;
    PixelRect scissorRect;
    scissorRect.x0 = static_cast<int32_t>(BitRange(scissor, 0, 10));
    scissorRect.x1 = static_cast<int32_t>(BitRange(scissor, 16, 26));
    scissorRect.y0 = static_cast<int32_t>(BitRange(scissor, 32, 42));
    scissorRect.y1 = static_cast<int32_t>(BitRange(scissor, 48, 58));
    if (scissorRect.x1 < scissorRect.x0 || scissorRect.y1 < scissorRect.y0) {
        return false;
    }

    int32_t minX = candidate.vertices[0].x4;
    int32_t maxX = minX;
    int32_t minY = candidate.vertices[0].y4;
    int32_t maxY = minY;
    for (uint32_t k = 1; k < candidate.count; ++k) {
        minX = std::min(minX, candidate.vertices[k].x4);
        maxX = std::max(maxX, candidate.vertices[k].x4);
        minY = std::min(minY, candidate.vertices[k].y4);
        maxY = std::max(maxY, candidate.vertices[k].y4);
    }

    const PrimClass cls = ClassOfType(static_cast<uint32_t>(type));
    if (cls == PrimClass::Triangle) {
        for (uint32_t i = 0; i < candidate.count; ++i) {
            for (uint32_t j = i + 1u; j < candidate.count; ++j) {
                if (candidate.vertices[i].x4 == candidate.vertices[j].x4 &&
                    candidate.vertices[i].y4 == candidate.vertices[j].y4) {
                    return false;  // degenerate triangle
                }
            }
        }
    }

    // Cull rectangle: scissor with half a pixel of slack (12.4 units).
    const int32_t cullX0 = scissorRect.x0 * 16 - 8;
    const int32_t cullX1 = scissorRect.x1 * 16 + 8;
    const int32_t cullY0 = scissorRect.y0 * 16 - 8;
    const int32_t cullY1 = scissorRect.y1 * 16 + 8;
    if (maxX < cullX0 || minX > cullX1 || maxY < cullY0 || minY > cullY1) {
        return false;
    }

    PixelRect raw;
    if (cls == PrimClass::Point) {
        const int32_t px = (candidate.vertices[0].x4 + 8) >> 4;  // nearest pixel (Hypothesis, V-01-6)
        const int32_t py = (candidate.vertices[0].y4 + 8) >> 4;
        raw = PixelRect{px, py, px, py};
    } else if (cls == PrimClass::Line) {
        raw = PixelRect{minX >> 4, minY >> 4, maxX >> 4, maxY >> 4};
    } else {
        // Coverage box (chapter 02.3): first and last pixel centres inside the box.
        const int32_t coverX0 = (minX + 15) & ~15;
        const int32_t coverX1 = (maxX - 1) & ~15;
        const int32_t coverY0 = (minY + 15) & ~15;
        const int32_t coverY1 = (maxY - 1) & ~15;
        if (coverX0 > coverX1 || coverY0 > coverY1) {
            if (options_.cullUncovered) {
                return false;  // covers no pixel centre
            }
            // IN-403 (at scale): kept, with the pixels its box touches as its rectangle (the rasteriser, not this
            // rectangle, decides the samples it covers; the rectangle only sizes the target and the scissor).
            raw = PixelRect{minX >> 4, minY >> 4, (maxX - 1) >> 4, (maxY - 1) >> 4};
            if (raw.x1 < raw.x0) raw.x1 = raw.x0;
            if (raw.y1 < raw.y0) raw.y1 = raw.y0;
        } else {
            raw = PixelRect{coverX0 >> 4, coverY0 >> 4, coverX1 >> 4, coverY1 >> 4};
        }
    }

    rect = IntersectRects(raw, scissorRect);
    return !rect.Empty();
}

void FrontEnd::TakeSnapshot(uint32_t contextIndex) {
    flushDecisionStale_ = true;
    batch_.state.env = registers_.Env();
    batch_.state.ctx = registers_.Context(contextIndex);
    batch_.state.contextIndex = contextIndex;
    batch_.state.effectivePrim = registers_.EffectivePrim();
    batch_.state.clutGeneration = clut_.Generation();
    batch_.cls = ClassOfType(static_cast<uint32_t>(batch_.state.effectivePrim & 7u));
}

void FrontEnd::AppendPrimitive(const Candidate& candidate, PrimType type, const PixelRect& rect) {
    PrimRecord record;
    record.type = type;
    record.first = static_cast<uint32_t>(batch_.vertices.size());
    record.count = candidate.count;
    record.rect = rect;

    Vertex vertices[3] = {candidate.vertices[0], candidate.vertices[1], candidate.vertices[2]};
    // Sprites with FST = 0 take the first vertex's Q from the second.
    if (type == PrimType::Sprite && !Fst(batch_.state.effectivePrim)) {
        vertices[0].q = vertices[1].q;
    }
    for (uint32_t k = 0; k < candidate.count; ++k) {
        batch_.vertices.push_back(vertices[k]);
    }
    batch_.prims.push_back(record);
    // NX-2026-12-01-GD: in a batch that also holds strip records, the draw order.
    if (!batch_.segments.empty()) {
        if (batch_.segments.back().strips) {
            batch_.segments.push_back(Batch::Segment{static_cast<uint32_t>(batch_.prims.size() - 1u), 1u, false});
        } else {
            ++batch_.segments.back().count;
        }
    }
    batch_.drawRect = UnionRects(batch_.drawRect, rect);
    counters_.Add(Counter::PrimsEmitted);
}

std::optional<FlushReason> FrontEnd::DecideFlush() const {
    const EnvironmentRegs& liveEnv = registers_.Env();
    const EnvironmentRegs& snapEnv = batch_.state.env;
    const uint32_t index = batch_.state.contextIndex;
    const ContextRegs& liveCtx = registers_.Context(index);
    const ContextRegs& snapCtx = batch_.state.ctx;
    const uint64_t snapPrim = batch_.state.effectivePrim;
    const uint64_t livePrim = registers_.EffectivePrim();

    // Rule 1: primitive class or attributes changed.
    const uint64_t primDiff = livePrim ^ snapPrim;
    if ((primDiff & 0x7FFu) != 0u &&
        (ClassOfType(static_cast<uint32_t>(livePrim & 7u)) != ClassOfType(static_cast<uint32_t>(snapPrim & 7u)) ||
         (primDiff & MaskBits(3, 10)) != 0u)) {
        return FlushReason::PrimChanged;
    }
    // Rule 2.
    if (Dirty(liveCtx.test, snapCtx.test, kTestMask) ||
        Dirty(liveCtx.scissor, snapCtx.scissor, kScissorMask) ||
        Dirty(liveCtx.xyoffset, snapCtx.xyoffset, kXyoffsetMask) ||
        Dirty(liveEnv.scanmsk, snapEnv.scanmsk, 0x3u) || Dirty(liveEnv.dthe, snapEnv.dthe, 1u)) {
        return FlushReason::TestOrScissor;
    }
    // Rule 3.
    if ((snapEnv.dthe & 1u) != 0u && Dirty(liveEnv.dimx, snapEnv.dimx, kAllBits)) {
        return FlushReason::DitherDimx;
    }
    // Rule 4.
    if (Bit(snapPrim, primbit::kAbe) &&
        (Dirty(liveCtx.alpha, snapCtx.alpha, kAlphaMask) || Dirty(liveEnv.pabe, snapEnv.pabe, 1u))) {
        return FlushReason::AlphaBlend;
    }
    // Rule 5.
    if (Bit(snapPrim, primbit::kFge) && Dirty(liveEnv.fogcol, snapEnv.fogcol, kFogcolMask)) {
        return FlushReason::FogColour;
    }
    // Rule 6.
    const bool colourDirty = Dirty(liveCtx.frame, snapCtx.frame, kFrameMask) ||
                             Dirty(liveEnv.colclamp, snapEnv.colclamp, 1u) ||
                             Dirty(liveCtx.fba, snapCtx.fba, 1u);
    if (colourDirty && CanWriteColour(snapCtx.test)) {
        return FlushReason::ColourWrite;
    }
    // Rule 7.
    if (Dirty(liveCtx.zbuf, snapCtx.zbuf, kZbufMask) && CanWriteZ(snapCtx.test)) {
        return FlushReason::DepthWrite;
    }
    // Rule 8.
    if (Tme(snapPrim)) {
        const bool indexed = IsIndexedPsm(tex0::Psm(snapCtx.tex0)) || IsIndexedPsm(tex0::Psm(liveCtx.tex0));
        const uint64_t tex0Mask = kTex0BaseMask | (indexed ? kTex0IndexedMask : 0u);
        if (Dirty(liveCtx.tex0, snapCtx.tex0, tex0Mask) || Dirty(liveCtx.tex1, snapCtx.tex1, kTex1Mask) ||
            Dirty(liveCtx.clamp, snapCtx.clamp, kClampMask) || Dirty(liveEnv.texa, snapEnv.texa, kTexaMask)) {
            return FlushReason::Texture;
        }
    }
    if (tex1::Mxl(snapCtx.tex1) > 0u &&
        (Dirty(liveCtx.miptbp1, snapCtx.miptbp1, kAllBits) || Dirty(liveCtx.miptbp2, snapCtx.miptbp2, kAllBits))) {
        return FlushReason::Texture;
    }
    return std::nullopt;
}

bool FrontEnd::FrameWritesColour(const ContextRegs& ctx) const {
    return CanWriteColour(ctx.test) && FrameWrittenChannels(ctx.frame) != 0u;
}

bool FrontEnd::ZbufWritten(const ContextRegs& ctx) const {
    return zbuf::Zmsk(ctx.zbuf) == 0u && CanWriteZ(ctx.test);
}

bool FrontEnd::ZbufUsed(const ContextRegs& ctx) const {
    const bool tested = test::Zte(ctx.test) != 0u && test::Ztst(ctx.test) != kZtstAlways;
    return ZbufWritten(ctx) || tested;
}

bool FrontEnd::BatchTouches(uint32_t begin, uint32_t count, bool asDestination) const {
    if (batch_.Empty()) {
        return false;
    }
    const ContextRegs& ctx = batch_.state.ctx;
    const uint32_t rows = batch_.drawRect.y1 >= 0 ? static_cast<uint32_t>(batch_.drawRect.y1) + 1u : 1u;
    const bool frameUsed = FrameWritesColour(ctx) || test::Date(ctx.test) != 0u;
    if (frameUsed) {
        const uint32_t base = frame::Fbp(ctx.frame) * kBlocksPerPage;
        if (BlockRangesOverlap(base, FootprintBlocks(frame::Fbw(ctx.frame), rows), begin, count)) {
            return true;
        }
    }
    if (ZbufUsed(ctx)) {
        const uint32_t base = zbuf::Zbp(ctx.zbuf) * kBlocksPerPage;
        if (BlockRangesOverlap(base, FootprintBlocks(frame::Fbw(ctx.frame), rows), begin, count)) {
            return true;
        }
    }
    if (asDestination && Tme(batch_.state.effectivePrim)) {
        const uint32_t texBlocks = FootprintBlocks(tex0::Tbw(ctx.tex0), 1u << tex0::Th(ctx.tex0));
        if (BlockRangesOverlap(tex0::Tbp0(ctx.tex0), texBlocks, begin, count)) {
            return true;
        }
        if (MipLevelsTouch(ctx, texBlocks, begin, count)) {
            return true;
        }
    }
    return false;
}

// TASK-149: a mipmapped draw also reads its levels 1..MXL, at MIPTBP1 (levels 1-3) and MIPTBP2 (levels 4-6), or with MTBA
// packed after level 0. An upload over any level must draw the pending batch first: GT4 streams textures by PATH3 over the
// Nordschleife fences' level 2 right after sending the fences, which then showed another texture's pixels. The level
// footprints are as conservative as level 0's (whole page rows); MTBA counts the next level-0 footprint.
bool FrontEnd::MipLevelsTouch(const ContextRegs& ctx, uint32_t levelZeroBlocks, uint32_t begin, uint32_t count) const {
    const uint32_t mxl = std::min<uint32_t>(tex1::Mxl(ctx.tex1), 6u);
    const uint32_t mmin = tex1::Mmin(ctx.tex1);
    if (mxl == 0u || mmin < 2u || mmin > 5u) {
        return false;
    }
    if (tex1::Mtba(ctx.tex1) != 0u &&
        BlockRangesOverlap((tex0::Tbp0(ctx.tex0) + levelZeroBlocks) % kBlocksTotal, levelZeroBlocks, begin, count)) {
        return true;
    }
    const uint32_t height = 1u << tex0::Th(ctx.tex0);
    for (uint32_t level = 1; level <= mxl; ++level) {
        const uint64_t miptbp = level <= 3u ? ctx.miptbp1 : ctx.miptbp2;
        const uint32_t shift = 20u * ((level - 1u) % 3u);
        const uint32_t tbp = static_cast<uint32_t>((miptbp >> shift) & 0x3FFFu);
        const uint32_t tbw = static_cast<uint32_t>((miptbp >> (shift + 14u)) & 0x3Fu);
        if (BlockRangesOverlap(tbp, FootprintBlocks(tbw, std::max(1u, height >> level)), begin, count)) {
            return true;
        }
    }
    return false;
}

void FrontEnd::NoteBatchWritesToClut() {
    const ContextRegs& ctx = batch_.state.ctx;
    const uint32_t rows = batch_.drawRect.y1 >= 0 ? static_cast<uint32_t>(batch_.drawRect.y1) + 1u : 1u;
    if (FrameWritesColour(ctx)) {
        clut_.NoteBlocksWritten(frame::Fbp(ctx.frame) * kBlocksPerPage,
                                FootprintBlocks(frame::Fbw(ctx.frame), rows));
    }
    if (ZbufWritten(ctx)) {
        clut_.NoteBlocksWritten(zbuf::Zbp(ctx.zbuf) * kBlocksPerPage,
                                FootprintBlocks(frame::Fbw(ctx.frame), rows));
    }
}

FrontEnd::TexelRect FrontEnd::ComputeTexelRect(const Candidate& candidate) const {
    TexelRect result;
    const ContextRegs& ctx = batch_.state.ctx;
    const bool fst = Fst(batch_.state.effectivePrim);
    const uint32_t tw = tex0::Tw(ctx.tex0);
    const uint32_t th = tex0::Th(ctx.tex0);
    const int32_t sizeU = static_cast<int32_t>(1u << tw);
    const int32_t sizeV = static_cast<int32_t>(1u << th);

    int32_t minU = std::numeric_limits<int32_t>::max();
    int32_t maxU = std::numeric_limits<int32_t>::min();
    int32_t minV = minU;
    int32_t maxV = maxU;
    for (uint32_t k = 0; k < candidate.count; ++k) {
        const Vertex& vertex = candidate.vertices[k];
        int32_t u = 0;
        int32_t v = 0;
        if (fst) {
            u = static_cast<int32_t>(vertex.u >> 4);
            v = static_cast<int32_t>(vertex.v >> 4);
        } else {
            float fu = 0.0f;
            float fv = 0.0f;
            if (!TexelCoordinates(vertex, false, tw, th, fu, fv)) {
                return result;  // NaN: no texel rectangle
            }
            // S/Q is clamped to 1.0 times the texture size before rounding.
            fu = std::clamp(fu, 0.0f, static_cast<float>(sizeU));
            fv = std::clamp(fv, 0.0f, static_cast<float>(sizeV));
            u = std::min(static_cast<int32_t>(std::floor(fu)), sizeU - 1);
            v = std::min(static_cast<int32_t>(std::floor(fv)), sizeV - 1);
        }
        minU = std::min(minU, u);
        maxU = std::max(maxU, u);
        minV = std::min(minV, v);
        maxV = std::max(maxV, v);
    }

    int32_t loU = 0, hiU = 0, loV = 0, hiV = 0;
    WrapAxis(clampreg::Wms(ctx.clamp), minU, maxU, sizeU, clampreg::Minu(ctx.clamp),
             clampreg::Maxu(ctx.clamp), loU, hiU);
    WrapAxis(clampreg::Wmt(ctx.clamp), minV, maxV, sizeV, clampreg::Minv(ctx.clamp),
             clampreg::Maxv(ctx.clamp), loV, hiV);
    result.rect = PixelRect{loU, loV, hiU, hiV};
    result.valid = true;
    return result;
}

bool FrontEnd::AutoflushWanted(const Candidate& candidate, PrimType type) const {
    if (options_.autoflush == AutoflushMode::Off) {
        return false;
    }
    const uint64_t prim = batch_.state.effectivePrim;
    const ContextRegs& ctx = batch_.state.ctx;
    if (!Tme(prim)) {
        return false;  // cond. 1
    }
    if (options_.autoflush == AutoflushMode::Sprites && type != PrimType::Sprite && type != PrimType::Point) {
        return false;
    }
    // Cond. 3 (recognised shuffles) is not implemented yet; see the journal entry.

    const uint32_t texFormat = tex0::Psm(ctx.tex0);
    const uint32_t frameFormat = frame::Psm(ctx.frame);
    const uint32_t zFormat = zbuf::Psm(ctx.zbuf);
    const uint32_t frameChannels = FrameWrittenChannels(ctx.frame);
    if ((PsmChannelMask(texFormat) & frameChannels) == 0u) {
        return false;  // cond. 2
    }

    // Cond. 4: candidate levels whose base matches the frame or Z buffer.
    uint32_t levels[7] = {0, 0, 0, 0, 0, 0, 0};
    uint32_t levelCount = 1;
    const uint32_t mxl = tex1::Mxl(ctx.tex1);
    const uint32_t mmin = tex1::Mmin(ctx.tex1);
    if (mxl > 0u && mmin >= 2u) {
        levelCount = 0;
        if (tex1::Lcm(ctx.tex1) == 1u) {
            const int32_t k = tex1::K(ctx.tex1);
            const int32_t lo = std::clamp(k >> 4, 0, static_cast<int32_t>(mxl));
            const int32_t hi = std::clamp((k + 15) >> 4, 0, static_cast<int32_t>(mxl));
            for (int32_t level = lo; level <= hi; ++level) {
                levels[levelCount++] = static_cast<uint32_t>(level);
            }
        } else {
            for (uint32_t level = 0; level <= mxl; ++level) {
                levels[levelCount++] = level;
            }
        }
    }

    const uint32_t frameBase = frame::Fbp(ctx.frame) * kBlocksPerPage;
    const uint32_t zBase = zbuf::Zbp(ctx.zbuf) * kBlocksPerPage;
    const bool frameWritten = FrameWritesColour(ctx);
    const bool zWritten = ZbufWritten(ctx);
    bool allowedFrame = false;
    bool allowedZ = false;
    for (uint32_t i = 0; i < levelCount; ++i) {
        const uint32_t base = LevelBase(ctx, levels[i]);
        if (frameWritten && base == frameBase) {
            allowedFrame = true;
        }
        if (zWritten && base == zBase) {
            allowedZ = true;
        }
    }
    // Cond. 5: a co-resident pair does not split.
    if (allowedFrame && PsmCoResident(texFormat, frameFormat)) {
        allowedFrame = false;
    }
    if (allowedZ && PsmCoResident(texFormat, zFormat)) {
        allowedZ = false;
    }
    if (!allowedFrame && !allowedZ) {
        return false;
    }

    // Cond. 6: texel rectangle against the batch's draw rectangle.
    const TexelRect texel = ComputeTexelRect(candidate);
    if (!texel.valid || batch_.drawRect.Empty() || !RectsOverlap(texel.rect, batch_.drawRect)) {
        return false;
    }
    if (texflushPending_) {
        return true;
    }
    // Different texture page than the previous primitive's last texel
    // (64 x 32 texel pages, an approximation noted in the journal).
    const PrimRecord& previous = batch_.prims.back();
    const Vertex& lastVertex = batch_.vertices[previous.first + previous.count - 1u];
    float prevU = 0.0f;
    float prevV = 0.0f;
    if (!TexelCoordinates(lastVertex, Fst(prim), tex0::Tw(ctx.tex0), tex0::Th(ctx.tex0), prevU, prevV)) {
        return true;
    }
    const int32_t prevPageX = static_cast<int32_t>(std::floor(prevU)) >> 6;
    const int32_t prevPageY = static_cast<int32_t>(std::floor(prevV)) >> 5;
    if (texel.rect.x0 >> 6 == prevPageX && texel.rect.y0 >> 5 == prevPageY) {
        return false;
    }
    for (const PrimRecord& earlier : batch_.prims) {
        if (earlier.type == PrimType::Sprite && RectsOverlap(earlier.rect, texel.rect)) {
            return true;
        }
    }
    return false;
}

void FrontEnd::FlushBatch(FlushReason reason) {
    if (flushing_) {
        return;
    }
    flushing_ = true;
    if (!batch_.Empty()) {
        const uint64_t prim = batch_.state.effectivePrim;
        const ContextRegs& ctx = batch_.state.ctx;
        const bool textured = Tme(prim);
        const bool discard = test::Zte(ctx.test) != 0u && test::Ztst(ctx.test) == kZtstNever;
        if (discard) {
            counters_.Add(Counter::BatchesDiscarded);
        } else if (!batch_.strips.empty()) {
            // NX-2026-12-01-FT: strip records. The bounds are those of the records; nothing is rounded.
            VertexTrace trace;
            trace.xMin = batch_.drawRect.x0;
            trace.xMax = batch_.drawRect.x1;
            trace.yMin = batch_.drawRect.y0;
            trace.yMax = batch_.drawRect.y1;
            batch_.trace = trace;
            NoteBatchWritesToClut();
            batch_.reason = reason;
            flushCounts_[static_cast<size_t>(reason)]++;
            counters_.Add(Counter::BatchesEmitted);
            Batch out = std::move(batch_);
            batch_ = Batch{};
            batches_.OnBatch(std::move(out));
            out.vertices.clear();
            out.prims.clear();
            out.strips.clear();
            out.stripData.clear();
            out.segments.clear();
            batch_.vertices.swap(out.vertices);
            batch_.prims.swap(out.prims);
            batch_.strips.swap(out.strips);
            batch_.stripData.swap(out.stripData);
            batch_.segments.swap(out.segments);
        } else {
            bool constantZ = true;
            for (const Vertex& vertex : batch_.vertices) {
                if (vertex.z != batch_.vertices.front().z) {
                    constantZ = false;
                    break;
                }
            }
            ApplyStRounding(batch_, constantZ);

            if (options_.vertexTrace && !gt4_vertex_trace_full) {
                // NX-2026-11-28-DY: bounds only. The trace (ranges of every vertex attribute, the
                // texel range in double precision, the palette's alpha range) is read by the
                // desktop renderers; the Switch GPU backend and the CPU renderer behind it read
                // none of it, yet run DX spent 8.5% of the GS thread computing it and another 4%
                // decoding the palette for it. The pixel bounds are kept (same rules as
                // ComputeVertexTrace); everything else stays at its default. `vtrace.on` next to
                // the program restores the full trace.
                VertexTrace trace;
                int32_t x0 = std::numeric_limits<int32_t>::max(), y0 = x0;
                int32_t x1 = std::numeric_limits<int32_t>::min(), y1 = x1;
                for (const PrimRecord& record : batch_.prims) {
                    for (uint32_t k = 0; k < record.count; ++k) {
                        const Vertex& vertex = batch_.vertices[record.first + k];
                        x0 = std::min(x0, vertex.x4 >> 4);
                        x1 = std::max(x1, vertex.x4 >> 4);
                        y0 = std::min(y0, vertex.y4 >> 4);
                        y1 = std::max(y1, vertex.y4 >> 4);
                    }
                }
                if (x0 > x1) x0 = x1 = 0;
                if (y0 > y1) y0 = y1 = 0;
                trace.xMin = x0;
                trace.xMax = x1;
                trace.yMin = y0;
                trace.yMax = y1;
                batch_.trace = trace;
            } else if (options_.vertexTrace) {
                clut::Palette palette;
                const clut::Palette* palettePtr = nullptr;
                if (textured && IsIndexedPsm(tex0::Psm(ctx.tex0))) {
                    palette = clut_.Decode(tex0::Psm(ctx.tex0), tex0::Cpsm(ctx.tex0), tex0::Csa(ctx.tex0),
                                           batch_.state.env.texa);
                    palettePtr = &palette;
                }
                batch_.trace = ComputeVertexTrace(batch_, palettePtr);
            }
            NoteBatchWritesToClut();

            batch_.reason = reason;
            flushCounts_[static_cast<size_t>(reason)]++;
            counters_.Add(Counter::BatchesEmitted);
            Batch out = std::move(batch_);
            batch_ = Batch{};
            batches_.OnBatch(std::move(out));
            // IN-360: a sink that did not keep the batch leaves its storage here; the next batch reuses it
            // (cleared, capacity kept) instead of growing new vectors.
            out.vertices.clear();
            out.prims.clear();
            batch_.vertices.swap(out.vertices);
            batch_.prims.swap(out.prims);
        }
        if (textured) {
            texflushPending_ = false;  // a textured batch flushed clears the flag
        }
    }
    batch_.Clear();
    if (!inTransferHook_) {
        transfers_.CommitPending(TransferReason::BatchFlush);
    }
    flushing_ = false;
}

void FrontEnd::VBlank(const BlockRange* displays, size_t count) {
    if (!inTransferHook_) {
        transfers_.CommitPending(TransferReason::VBlank);
    }
    if (batch_.Empty()) {
        return;
    }
    const ContextRegs& ctx = batch_.state.ctx;
    const uint32_t rows = batch_.drawRect.y1 >= 0 ? static_cast<uint32_t>(batch_.drawRect.y1) + 1u : 1u;
    const uint32_t frameBase = frame::Fbp(ctx.frame) * kBlocksPerPage;
    const uint32_t frameBlocks = FootprintBlocks(frame::Fbw(ctx.frame), rows);
    for (size_t i = 0; i < count; ++i) {
        if (BlockRangesOverlap(frameBase, frameBlocks, displays[i].begin, displays[i].count)) {
            FlushBatch(FlushReason::VBlank);
            return;
        }
    }
}

void FrontEnd::ResetGs() {
    batch_.Clear();
    batch_ = Batch{};
    queue_.clear();
    registers_.Reset();
    flushDecisionStale_ = true;
    clut_.Reset();
    transfers_.Reset();
    texflushPending_ = false;
    scissorWritten_ = false;
    rgbaq_ = 0;
    st_ = 0;
    uv_ = 0;
    fog_ = 0;
    flushing_ = false;
    inTransferHook_ = false;
}

}  // namespace hwgs
