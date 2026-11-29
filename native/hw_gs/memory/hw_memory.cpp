// SPDX-License-Identifier: MIT
// Copyright 2026 GT4Recomp contributors
//
// Written from the TASK-026 specification (docs/hw-renderer-spec), clean room.
// Implements chapters 01.3, 02.7, 09.1, 10.2 and the M2 part of chapter 15.

#include "hw_memory.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>
#if defined(__aarch64__)
#include <arm_neon.h> // NX-2026-11-29-EN: the 32-bit row-pair copy in hostToLocal
#endif

namespace hwgs::memory {
namespace {

constexpr std::uint32_t kLocalMemoryMask = kLocalMemoryBytes - 1u;
constexpr std::uint32_t kPageBitCount = kPageBytes * 8u;

// Block tables (chapter 01.3, block arrangement within a page). Entries are
// block numbers within the page, rows top to bottom.

// CT32, CT24, T8H, T4HL, T4HH and T8 use 8 columns and 4 rows of blocks.
constexpr std::uint8_t kBlockTable8x4[4][8] = {
    {0, 1, 4, 5, 16, 17, 20, 21},
    {2, 3, 6, 7, 18, 19, 22, 23},
    {8, 9, 12, 13, 24, 25, 28, 29},
    {10, 11, 14, 15, 26, 27, 30, 31},
};

// CT16 and T4 use 4 columns and 8 rows of blocks.
constexpr std::uint8_t kBlockTable4x8[8][4] = {
    {0, 2, 8, 10},
    {1, 3, 9, 11},
    {4, 6, 12, 14},
    {5, 7, 13, 15},
    {16, 18, 24, 26},
    {17, 19, 25, 27},
    {20, 22, 28, 30},
    {21, 23, 29, 31},
};

// CT16S uses its own 4 x 8 arrangement.
constexpr std::uint8_t kBlockTable4x8Shuffled[8][4] = {
    {0, 2, 16, 18},
    {1, 3, 17, 19},
    {8, 10, 24, 26},
    {9, 11, 25, 27},
    {4, 6, 20, 22},
    {5, 7, 21, 23},
    {12, 14, 28, 30},
    {13, 15, 29, 31},
};

// 32-bit word order inside one 8x2 pixel column pair (chapter 01.3). Row
// index is by & 1, position is bx & 7.
constexpr std::uint8_t kWordOrder32[2][8] = {
    {0, 1, 4, 5, 8, 9, 12, 13},
    {2, 3, 6, 7, 10, 11, 14, 15},
};

// The same order with the two 4-wide halves of each row swapped. Used by the
// 8-bit and 4-bit layouts when (row >> 1) XOR (column & 1) is 1.
constexpr std::uint8_t kWordOrder32Swapped[2][8] = {
    {8, 9, 12, 13, 0, 1, 4, 5},
    {10, 11, 14, 15, 2, 3, 6, 7},
};

// Halfword order inside one 16x2 pixel row pair (chapter 01.3, 16-bit).
constexpr std::uint8_t kHalfwordOrder16[2][16] = {
    {0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27},
    {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31},
};

constexpr std::uint8_t kZBlockXor = 24;

constexpr std::array<PsmInfo, 13> kPsmTable = {{
    //  psm           name     store  xfer   pageW pageH blkW blkH depth indexed validMask   chan family               zXor
    {Psm::Ct32,  "CT32",   32, 32,  64,  32,  8,  8, false, false, 0xFFFFFFFFu, 0xF, SwizzleFamily::Word32,  false},
    {Psm::Ct24,  "CT24",   32, 24,  64,  32,  8,  8, false, false, 0x00FFFFFFu, 0x7, SwizzleFamily::Word32,  false},
    {Psm::Ct16,  "CT16",   16, 16,  64,  64, 16,  8, false, false, 0x80F8F8F8u, 0xF, SwizzleFamily::Word16,  false},
    {Psm::Ct16S, "CT16S",  16, 16,  64,  64, 16,  8, false, false, 0x80F8F8F8u, 0xF, SwizzleFamily::Word16S, false},
    {Psm::T8,    "T8",      8,  8, 128,  64, 16, 16, false, true,  0x00000000u, 0xF, SwizzleFamily::Byte8,   false},
    {Psm::T4,    "T4",      4,  4, 128, 128, 32, 16, false, true,  0x00000000u, 0xF, SwizzleFamily::Nibble4, false},
    {Psm::T8H,   "T8H",     8,  8,  64,  32,  8,  8, false, true,  0xFF000000u, 0x8, SwizzleFamily::Word32,  false},
    {Psm::T4Hl,  "T4HL",    4,  4,  64,  32,  8,  8, false, true,  0x0F000000u, 0x8, SwizzleFamily::Word32,  false},
    {Psm::T4Hh,  "T4HH",    4,  4,  64,  32,  8,  8, false, true,  0xF0000000u, 0x8, SwizzleFamily::Word32,  false},
    {Psm::Z32,   "Z32",    32, 32,  64,  32,  8,  8, true,  false, 0xFFFFFFFFu, 0xF, SwizzleFamily::Word32,  true},
    {Psm::Z24,   "Z24",    32, 24,  64,  32,  8,  8, true,  false, 0x00FFFFFFu, 0x7, SwizzleFamily::Word32,  true},
    {Psm::Z16,   "Z16",    16, 16,  64,  64, 16,  8, true,  false, 0x0000FFFFu, 0xF, SwizzleFamily::Word16,  true},
    {Psm::Z16S,  "Z16S",   16, 16,  64,  64, 16,  8, true,  false, 0x0000FFFFu, 0xF, SwizzleFamily::Word16S, true},
}};

// Bit-field of one in-page location: block number inside the page (before the
// base is added and before any Z XOR), byte inside the block, and the bit
// placement of the pixel inside that byte group.
struct InPageLocation {
    std::uint8_t tableBlock;  // from the block table, 0..31
    std::uint32_t byteInBlock;
    std::uint8_t bitShift;
    std::uint8_t bitWidth;
};

// Locates (x, y) inside one page. x and y must already be reduced modulo the
// page dimensions.
InPageLocation locateInPage(const PsmInfo& info, std::uint32_t x, std::uint32_t y) {
    switch (info.family) {
    case SwizzleFamily::Word32: {
        // 8x8 blocks, 4 columns of 8x2 pixels, 32-bit words.
        const std::uint32_t blockX = x / 8;
        const std::uint32_t blockY = y / 8;
        const std::uint32_t inX = x % 8;
        const std::uint32_t inY = y % 8;
        const std::uint32_t column = inY / 2;
        const std::uint32_t word = kWordOrder32[inY & 1][inX];
        std::uint8_t shift = 0;
        std::uint8_t width = 32;
        switch (info.psm) {
        case Psm::Ct24:
        case Psm::Z24:
            width = 24;
            break;
        case Psm::T8H:
            shift = 24;
            width = 8;
            break;
        case Psm::T4Hl:
            shift = 24;
            width = 4;
            break;
        case Psm::T4Hh:
            shift = 28;
            width = 4;
            break;
        default:
            break;
        }
        return {kBlockTable8x4[blockY][blockX], column * 64u + word * 4u, shift, width};
    }
    case SwizzleFamily::Word16:
    case SwizzleFamily::Word16S: {
        // 16x8 blocks, 4 columns of 16x2 pixels, 16-bit halfwords.
        const std::uint32_t blockX = x / 16;
        const std::uint32_t blockY = y / 8;
        const std::uint32_t inX = x % 16;
        const std::uint32_t inY = y % 8;
        const std::uint32_t column = inY / 2;
        const std::uint32_t halfword = kHalfwordOrder16[inY & 1][inX];
        const std::uint8_t table = info.family == SwizzleFamily::Word16S
                                       ? kBlockTable4x8Shuffled[blockY][blockX]
                                       : kBlockTable4x8[blockY][blockX];
        return {table, column * 64u + halfword * 2u, 0, 16};
    }
    case SwizzleFamily::Byte8: {
        // 16x16 blocks, 4 columns of 4 rows, 8-bit texels in 32-bit words.
        const std::uint32_t blockX = x / 16;
        const std::uint32_t blockY = y / 16;
        const std::uint32_t inX = x % 16;
        const std::uint32_t inY = y % 16;
        const std::uint32_t column = inY / 4;
        const std::uint32_t row = inY % 4;
        const std::uint32_t swap = ((row >> 1) ^ (column & 1u)) & 1u;
        const std::uint32_t word = swap ? kWordOrder32Swapped[row & 1][inX & 7]
                                        : kWordOrder32[row & 1][inX & 7];
        const std::uint32_t byte = 2u * ((inX >> 3) & 1u) + ((row >> 1) & 1u);
        return {kBlockTable8x4[blockY][blockX], column * 64u + word * 4u + byte, 0, 8};
    }
    case SwizzleFamily::Nibble4: {
        // 32x16 blocks, 4 columns of 4 rows, 4-bit texels as nibbles.
        const std::uint32_t blockX = x / 32;
        const std::uint32_t blockY = y / 16;
        const std::uint32_t inX = x % 32;
        const std::uint32_t inY = y % 16;
        const std::uint32_t column = inY / 4;
        const std::uint32_t row = inY % 4;
        const std::uint32_t swap = ((row >> 1) ^ (column & 1u)) & 1u;
        const std::uint32_t word = swap ? kWordOrder32Swapped[row & 1][inX & 7]
                                        : kWordOrder32[row & 1][inX & 7];
        // Nibble address inside the block is 2 * (64 * column + 4 * word) + nibble.
        const std::uint32_t nibble = 2u * ((inX >> 3) & 3u) + ((row >> 1) & 1u);
        const std::uint32_t byteInBlock = column * 64u + word * 4u + nibble / 2u;
        return {kBlockTable4x8[blockY][blockX], byteInBlock,
                static_cast<std::uint8_t>((nibble & 1u) * 4u), 4};
    }
    }
    return {0, 0, 0, 0};  // unreachable: every family is handled above
}

std::uint64_t bitMask(std::uint32_t width) {
    return (std::uint64_t{1} << width) - 1u;
}

std::uint32_t readStorageBytes(const std::vector<std::uint8_t>& bytes, std::uint32_t address, std::uint32_t count) {
    std::uint64_t raw = 0;
    for (std::uint32_t index = 0; index < count; ++index) {
        raw |= static_cast<std::uint64_t>(bytes[(address + index) & kLocalMemoryMask]) << (8u * index);
    }
    return static_cast<std::uint32_t>(raw);
}

// Depth class of one format for the compatibility predicate.
constexpr int depthClass(Psm psm) {
    switch (psm) {
    case Psm::Ct32:
    case Psm::Ct24:
    case Psm::Z32:
    case Psm::Z24:
        return 32;
    case Psm::Ct16:
    case Psm::Ct16S:
    case Psm::Z16:
    case Psm::Z16S:
        return 16;
    default:
        return 0;  // 8 and 4 bit formats: class is the format itself
    }
}

// Same-swizzle group (chapter 01.3, "Same swizzle").
constexpr int swizzleGroup(Psm psm) {
    switch (psm) {
    case Psm::Ct32:
    case Psm::Ct24:
    case Psm::T8H:
    case Psm::T4Hl:
    case Psm::T4Hh:
        return 0;
    case Psm::Z32:
    case Psm::Z24:
        return 1;
    case Psm::Ct16:
        return 2;
    case Psm::Ct16S:
        return 3;
    case Psm::Z16:
        return 4;
    case Psm::Z16S:
        return 5;
    case Psm::T8:
        return 6;
    case Psm::T4:
        return 7;
    }
    return -1;
}

constexpr bool sharesBitsRule(Psm first, Psm second) {
    auto isLowPrecisionHigh = [](Psm psm) { return psm == Psm::T8H || psm == Psm::T4Hl || psm == Psm::T4Hh; };
    auto isCt24Like = [](Psm psm) { return psm == Psm::Ct24 || psm == Psm::Z24; };
    if (isCt24Like(first) && isLowPrecisionHigh(second)) return false;
    if (isCt24Like(second) && isLowPrecisionHigh(first)) return false;
    if ((first == Psm::T4Hl && second == Psm::T4Hh) || (first == Psm::T4Hh && second == Psm::T4Hl)) return false;
    return true;
}

constexpr bool isValidCode(std::uint32_t code) {
    switch (code) {
    case 0x00: case 0x01: case 0x02: case 0x0A: case 0x13: case 0x14: case 0x1B:
    case 0x24: case 0x2C: case 0x30: case 0x31: case 0x32: case 0x3A:
        return true;
    default:
        return false;
    }
}

template <typename Predicate>
constexpr FormatPredicateTable buildTable(Predicate predicate) {
    FormatPredicateTable table{};
    for (std::uint32_t first = 0; first < 64; ++first) {
        for (std::uint32_t second = 0; second < 64; ++second) {
            if (!isValidCode(first) || !isValidCode(second)) {
                table[first][second] = false;
                continue;
            }
            table[first][second] = predicate(static_cast<Psm>(first), static_cast<Psm>(second));
        }
    }
    return table;
}

constexpr FormatPredicateTable kSharedBitsTable = buildTable(sharesBitsRule);
constexpr FormatPredicateTable kCompatibleDepthTable = buildTable(
    [](Psm first, Psm second) {
        if (first == second) return true;
        const int classFirst = depthClass(first);
        return classFirst != 0 && classFirst == depthClass(second);
    });
constexpr FormatPredicateTable kSameSwizzleTable = buildTable(
    [](Psm first, Psm second) { return swizzleGroup(first) == swizzleGroup(second); });

}  // namespace

// ---------------------------------------------------------------------------
// Formats
// ---------------------------------------------------------------------------

std::optional<Psm> decodePsm(std::uint32_t code) {
    if (code > kPsmCodeMask || !isValidCode(code)) return std::nullopt;
    return static_cast<Psm>(code);
}

bool isValidPsmCode(std::uint32_t code) {
    return decodePsm(code).has_value();
}

// Index of each PSM code in kPsmTable (codes are 6-bit), built once. psmInfo() runs for every pixel access,
// so it is a table lookup rather than a search.
constexpr std::array<std::uint8_t, 64> kPsmTableIndex = [] {
    std::array<std::uint8_t, 64> table{};
    for (std::size_t i = 0; i < kPsmTable.size(); ++i) {
        table[static_cast<std::uint8_t>(kPsmTable[i].psm) & kPsmCodeMask] = static_cast<std::uint8_t>(i);
    }
    return table;
}();

const PsmInfo& psmInfo(Psm psm) {
    const PsmInfo& info = kPsmTable[kPsmTableIndex[static_cast<std::uint8_t>(psm) & kPsmCodeMask]];
    return info.psm == psm ? info : kPsmTable.front();  // unreachable for valid Psm values
}

std::uint8_t PixelSlot::bytesCovered() const {
    return static_cast<std::uint8_t>((bitShift + bitWidth + 7u) / 8u);
}

std::uint32_t pagesPerRow(std::uint32_t bufferWidth, Psm psm) {
    const std::uint32_t pageWidth = psmInfo(psm).pageWidth;
    return std::max<std::uint32_t>(1u, bufferWidth * 64u / pageWidth);
}

// The in-page location of every pixel of a page, per PSM, computed once at start-up from locateInPage (the
// same result, looked up instead of recomputed for every pixel access).
struct InPageTables {
    std::array<std::vector<InPageLocation>, kPsmTable.size()> perPsm;
    InPageTables() {
        for (std::size_t index = 0; index < kPsmTable.size(); ++index) {
            const PsmInfo& info = kPsmTable[index];
            std::vector<InPageLocation>& table = perPsm[index];
            table.resize(static_cast<std::size_t>(info.pageWidth) * info.pageHeight);
            for (std::uint32_t py = 0; py < info.pageHeight; ++py) {
                for (std::uint32_t px = 0; px < info.pageWidth; ++px) {
                    table[static_cast<std::size_t>(py) * info.pageWidth + px] = locateInPage(info, px, py);
                }
            }
        }
    }
};
const InPageTables kInPageTables;

inline const InPageLocation& inPageLocation(const PsmInfo& info, std::uint32_t x, std::uint32_t y) {
    const std::size_t index = static_cast<std::size_t>(&info - kPsmTable.data());
    return kInPageTables.perPsm[index][static_cast<std::size_t>(y) * info.pageWidth + x];
}

GpuAddressTables gpuAddressTables() {
    GpuAddressTables tables;
    tables.directory.assign(64u * 4u, 0u);
    for (std::size_t index = 0; index < kPsmTable.size(); ++index) {
        const PsmInfo& info = kPsmTable[index];
        const std::uint32_t code = static_cast<std::uint32_t>(info.psm) & kPsmCodeMask;
        tables.directory[code * 4u + 0u] = static_cast<std::uint32_t>(tables.entries.size());
        tables.directory[code * 4u + 1u] = info.pageWidth;
        tables.directory[code * 4u + 2u] = info.pageHeight;
        tables.directory[code * 4u + 3u] = info.zBlockXorApplies ? 1u : 0u;
        for (const InPageLocation& location : kInPageTables.perPsm[index]) {
            tables.entries.push_back(static_cast<std::uint32_t>(location.tableBlock) |
                                     (location.byteInBlock << 5) |
                                     (static_cast<std::uint32_t>(location.bitShift) << 13) |
                                     (static_cast<std::uint32_t>(location.bitWidth) << 18));
        }
    }
    return tables;
}

PixelSlot pixelSlot(const BufferView& buffer, std::uint32_t x, std::uint32_t y, ZBlockXorRule zRule) {
    const PsmInfo& info = psmInfo(buffer.psm);
    const std::uint32_t perRow = std::max<std::uint32_t>(1u, buffer.bufferWidth * 64u / info.pageWidth);
    const std::uint32_t page = (y / info.pageHeight) * perRow + (x / info.pageWidth);
    const InPageLocation& inPage = inPageLocation(info, x % info.pageWidth, y % info.pageHeight);

    const std::uint32_t pageBlock = buffer.basePointer + kBlocksPerPage * page;
    std::uint32_t block = 0;
    if (info.zBlockXorApplies && zRule == ZBlockXorRule::BeforeAdd) {
        block = pageBlock + (inPage.tableBlock ^ kZBlockXor);
    } else {
        block = pageBlock + inPage.tableBlock;
        if (info.zBlockXorApplies) block ^= kZBlockXor;
    }
    block %= kBlocksTotal;

    PixelSlot slot{};
    slot.byteOffset = (block * kBlockBytes + inPage.byteInBlock) & kLocalMemoryMask;
    slot.bitShift = inPage.bitShift;
    slot.bitWidth = inPage.bitWidth;
    return slot;
}

PixelSlot pageLocalSlot(Psm psm, std::uint32_t x, std::uint32_t y) {
    // Base 0 and bufferWidth 1 place the page at offset 0. The page index is
    // then 0 for every x inside one page width.
    return pixelSlot(BufferView{0, 1, psm}, x, y, ZBlockXorRule::AfterAdd);
}

// ---------------------------------------------------------------------------
// Local memory
// ---------------------------------------------------------------------------

LocalMemory::LocalMemory() : bytes_(kLocalMemoryBytes, 0) {}

std::uint8_t LocalMemory::byte(std::uint32_t address) const {
    return bytes_[address & kLocalMemoryMask];
}

void LocalMemory::setByte(std::uint32_t address, std::uint8_t value) {
    bytes_[address & kLocalMemoryMask] = value;
}

std::uint32_t LocalMemory::readSlot(const PixelSlot& slot) const {
    if (slot.byteOffset + 4u <= kLocalMemoryBytes) {
        // Every storage unit (4 to 32 bits) lies in the 4 bytes from byteOffset: one little-endian load.
        std::uint32_t word = 0;
        std::memcpy(&word, bytes_.data() + slot.byteOffset, sizeof(word));
        return static_cast<std::uint32_t>((static_cast<std::uint64_t>(word) >> slot.bitShift) & bitMask(slot.bitWidth));
    }
    const std::uint64_t raw = readStorageBytes(bytes_, slot.byteOffset, slot.bytesCovered());
    return static_cast<std::uint32_t>((raw >> slot.bitShift) & bitMask(slot.bitWidth));
}

void LocalMemory::writeSlot(const PixelSlot& slot, std::uint32_t value) {
    if (slot.byteOffset + 4u <= kLocalMemoryBytes) {
        // Read-modify-write of the 4 bytes from byteOffset; bytes outside the field are stored unchanged.
        std::uint32_t word = 0;
        std::memcpy(&word, bytes_.data() + slot.byteOffset, sizeof(word));
        const std::uint64_t fieldMask = bitMask(slot.bitWidth) << slot.bitShift;
        const std::uint64_t merged = (static_cast<std::uint64_t>(word) & ~fieldMask) |
                                     ((static_cast<std::uint64_t>(value) & bitMask(slot.bitWidth)) << slot.bitShift);
        word = static_cast<std::uint32_t>(merged);
        std::memcpy(bytes_.data() + slot.byteOffset, &word, sizeof(word));
        return;
    }
    const std::uint8_t count = slot.bytesCovered();
    std::uint64_t raw = readStorageBytes(bytes_, slot.byteOffset, count);
    const std::uint64_t fieldMask = bitMask(slot.bitWidth) << slot.bitShift;
    raw = (raw & ~fieldMask) | ((static_cast<std::uint64_t>(value) & bitMask(slot.bitWidth)) << slot.bitShift);
    for (std::uint32_t index = 0; index < count; ++index) {
        bytes_[(slot.byteOffset + index) & kLocalMemoryMask] = static_cast<std::uint8_t>(raw >> (8u * index));
    }
}

std::uint32_t LocalMemory::readPixel(const BufferView& buffer, std::uint32_t x, std::uint32_t y) const {
    return readSlot(pixelSlot(buffer, x, y));
}

namespace {

// Slot of (x, y) from a precomputed row: the same arithmetic as pixelSlot with the AfterAdd Z rule.
struct RowWalker {
    const PsmInfo& info;
    const BufferView& buffer;
    std::uint32_t perRow;
    std::uint32_t widthShift;
    std::uint32_t heightShift;

    RowWalker(const PsmInfo& psmInfoRef, const BufferView& view)
        : info(psmInfoRef), buffer(view),
          perRow(std::max<std::uint32_t>(1u, view.bufferWidth * 64u / psmInfoRef.pageWidth)),
          widthShift(static_cast<std::uint32_t>(std::countr_zero(static_cast<std::uint32_t>(psmInfoRef.pageWidth)))),
          heightShift(static_cast<std::uint32_t>(std::countr_zero(static_cast<std::uint32_t>(psmInfoRef.pageHeight)))) {}

    PixelSlot slot(std::uint32_t x, std::uint32_t y, const InPageLocation* rowTable) const {
        const std::uint32_t page = (y >> heightShift) * perRow + (x >> widthShift);
        const InPageLocation& inPage = rowTable[x & (info.pageWidth - 1u)];
        std::uint32_t block = buffer.basePointer + kBlocksPerPage * page + inPage.tableBlock;
        if (info.zBlockXorApplies) block ^= kZBlockXor;
        block %= kBlocksTotal;
        PixelSlot result{};
        result.byteOffset = (block * kBlockBytes + inPage.byteInBlock) & kLocalMemoryMask;
        result.bitShift = inPage.bitShift;
        result.bitWidth = inPage.bitWidth;
        return result;
    }
};

}  // namespace

void LocalMemory::readRect(const BufferView& buffer, std::uint32_t x0, std::uint32_t y0, std::uint32_t width,
                           std::uint32_t height, std::uint32_t* values) const {
    const PsmInfo& info = psmInfo(buffer.psm);
    const RowWalker walker(info, buffer);
    const std::size_t tableIndex = static_cast<std::size_t>(&info - kPsmTable.data());
    for (std::uint32_t row = 0; row < height; ++row) {
        const std::uint32_t y = y0 + row;
        const InPageLocation* rowTable =
            kInPageTables.perPsm[tableIndex].data() + static_cast<std::size_t>(y & (info.pageHeight - 1u)) * info.pageWidth;
        for (std::uint32_t column = 0; column < width; ++column) {
            *values++ = readSlot(walker.slot(x0 + column, y, rowTable));
        }
    }
}

void LocalMemory::writeRect(const BufferView& buffer, std::uint32_t x0, std::uint32_t y0, std::uint32_t width,
                            std::uint32_t height, const std::uint32_t* values) {
    const PsmInfo& info = psmInfo(buffer.psm);
    const RowWalker walker(info, buffer);
    const std::size_t tableIndex = static_cast<std::size_t>(&info - kPsmTable.data());
    for (std::uint32_t row = 0; row < height; ++row) {
        const std::uint32_t y = y0 + row;
        const InPageLocation* rowTable =
            kInPageTables.perPsm[tableIndex].data() + static_cast<std::size_t>(y & (info.pageHeight - 1u)) * info.pageWidth;
        for (std::uint32_t column = 0; column < width; ++column) {
            writeSlot(walker.slot(x0 + column, y, rowTable), *values++);
        }
    }
}

void LocalMemory::writePixel(const BufferView& buffer, std::uint32_t x, std::uint32_t y, std::uint32_t value) {
    writeSlot(pixelSlot(buffer, x, y), value);
}

// ---------------------------------------------------------------------------
// Transfers
// ---------------------------------------------------------------------------

std::size_t hostBytesFor(Psm psm, std::uint32_t width, std::uint32_t height) {
    const std::uint64_t bits = static_cast<std::uint64_t>(width) * height * psmInfo(psm).transferBpp;
    return static_cast<std::size_t>((bits + 7u) / 8u);
}

namespace {

// Decodes host texel `index` of `bpp` bits from packed host data.
// Returns false when the data does not hold the texel.
bool decodeHostTexel(std::span<const std::uint8_t> data, std::uint32_t bpp, std::uint64_t index, std::uint32_t& value) {
    const std::uint64_t firstBit = index * bpp;
    if (firstBit + bpp > static_cast<std::uint64_t>(data.size()) * 8u) return false;
    switch (bpp) {
    case 32:
        value = data[index * 4 + 0] | (data[index * 4 + 1] << 8) | (data[index * 4 + 2] << 16) |
                (static_cast<std::uint32_t>(data[index * 4 + 3]) << 24);
        return true;
    case 24:
        value = data[index * 3 + 0] | (data[index * 3 + 1] << 8) | (static_cast<std::uint32_t>(data[index * 3 + 2]) << 16);
        return true;
    case 16:
        value = data[index * 2 + 0] | (static_cast<std::uint32_t>(data[index * 2 + 1]) << 8);
        return true;
    case 8:
        value = data[index];
        return true;
    default:  // 4 bit: continuous nibble stream, low nibble first
        value = (index & 1u) ? (data[index / 2] >> 4) : (data[index / 2] & 0x0Fu);
        return true;
    }
}

void encodeHostTexel(std::vector<std::uint8_t>& data, std::uint32_t bpp, std::uint64_t index, std::uint32_t value) {
    switch (bpp) {
    case 32:
        for (std::uint32_t byte = 0; byte < 4; ++byte) data[index * 4 + byte] = static_cast<std::uint8_t>(value >> (8u * byte));
        break;
    case 24:
        for (std::uint32_t byte = 0; byte < 3; ++byte) data[index * 3 + byte] = static_cast<std::uint8_t>(value >> (8u * byte));
        break;
    case 16:
        data[index * 2 + 0] = static_cast<std::uint8_t>(value);
        data[index * 2 + 1] = static_cast<std::uint8_t>(value >> 8);
        break;
    case 8:
        data[index] = static_cast<std::uint8_t>(value);
        break;
    default:  // 4 bit
        if (index & 1u) {
            data[index / 2] = static_cast<std::uint8_t>((data[index / 2] & 0x0Fu) | ((value & 0x0Fu) << 4));
        } else {
            data[index / 2] = static_cast<std::uint8_t>((data[index / 2] & 0xF0u) | (value & 0x0Fu));
        }
        break;
    }
}

}  // namespace

// NX-2026-11-27-BD: per format, the byte offset inside a page of every pixel of the page (block
// from the block table * 256 + byte in the block + the byte the field starts in) and, for 4-bit
// fields, the shift of the nibble in that byte. Built once from kInPageTables, so the addressing is
// the reference one by construction. hostToLocal's row-walking path computed a PixelSlot per pixel
// (page, block, modulo, four fields) and branched on it: 280 MB/s on the Switch, 10 ms per frame
// for the 2.8 MiB of texels GT4 uploads per race frame (run BC). `state` 2 = format not usable
// with the tables (Z block order, or a field that is not byte / nibble aligned).
bool g_uploadTablesEnabled = true;  // cleared by the host comparison test only

namespace {

}  // namespace
}  // namespace hwgs::memory
// NX-2026-11-28-DX: pixels stored by the table path of hostToLocal, by transfer format: 32-bit,
// 8-bit, 4-bit. Totals; the Switch GPU backend prints them (writeback_dk.cpp).
extern "C" {
unsigned long long gt4_upload_pixels[3] = {0, 0, 0};
}
namespace hwgs::memory {
namespace {

struct UploadTable {
    std::vector<std::uint16_t> offset;
    std::vector<std::uint8_t> shift;
    int state = 0;
    // NX-2026-11-28-DX: 32-bit formats only. True when, in every row of the page, the eight
    // pixels that start at a multiple of 8 lie at byte offsets o, o+4, o+16, o+20, o+32, o+36,
    // o+48, o+52 from the first one (four pairs, 16 bytes apart: one row of a block). Checked
    // against the table itself when it is built, so the copy below needs one look-up per eight
    // pixels instead of one per pair.
    bool groups8 = false;
    // NX-2026-11-29-EM: groups8, and in every even row the eight pixels of the next row lie 8 bytes after
    // those of this row (o+8, o+12, o+24, ...): rows 2k and 2k+1 share each 16-byte piece of a block
    // column. Checked against the table like groups8.
    bool pairs16 = false;
};

const UploadTable& uploadTable(std::size_t tableIndex, const PsmInfo& info, std::uint32_t bpp) {
    static std::vector<UploadTable> tables(kPsmTable.size());
    UploadTable& table = tables[tableIndex];
    if (table.state == 0) {
        const auto& source = kInPageTables.perPsm[tableIndex];
        table.state = info.zBlockXorApplies ? 2 : 1;
        table.offset.resize(source.size());
        table.shift.resize(source.size());
        for (std::size_t i = 0; i < source.size() && table.state == 1; ++i) {
            const InPageLocation& location = source[i];
            const bool aligned = bpp == 32u  ? (location.bitShift == 0u && location.bitWidth == 32u)
                                 : bpp == 8u ? (location.bitWidth == 8u && (location.bitShift & 7u) == 0u)
                                             : (location.bitWidth == 4u && (location.bitShift & 3u) == 0u);
            const std::uint32_t offset = static_cast<std::uint32_t>(location.tableBlock) * kBlockBytes + location.byteInBlock +
                                         (bpp == 32u ? 0u : static_cast<std::uint32_t>(location.bitShift >> 3));
            if (!aligned || offset > 0xFFFFu || (bpp == 32u && (offset & 3u) != 0u)) {
                table.state = 2;
                break;
            }
            table.offset[i] = static_cast<std::uint16_t>(offset);
            table.shift[i] = static_cast<std::uint8_t>(location.bitShift & 4u);
        }
        // NX-2026-11-28-DX: see UploadTable::groups8.
        if (table.state == 1 && bpp == 32u && info.pageWidth % 8u == 0u && info.pageWidth != 0u &&
            source.size() % info.pageWidth == 0u) {
            static constexpr std::uint32_t kStep[8] = {0u, 4u, 16u, 20u, 32u, 36u, 48u, 52u};
            bool ok = true;
            for (std::size_t i = 0; i + 8u <= source.size() && ok; i += 8u) {
                const std::uint32_t first = table.offset[i];
                for (std::uint32_t k = 0; k < 8u && ok; ++k) ok = table.offset[i + k] == first + kStep[k];
            }
            table.groups8 = ok;
            // NX-2026-11-29-EM: see UploadTable::pairs16.
            if (ok && info.pageHeight % 2u == 0u && source.size() == static_cast<std::size_t>(info.pageWidth) * info.pageHeight) {
                for (std::uint32_t r = 0; r + 1u < info.pageHeight && ok; r += 2u) {
                    for (std::uint32_t x = 0; x < info.pageWidth && ok; x += 8u) {
                        const std::size_t i0 = static_cast<std::size_t>(r) * info.pageWidth + x;
                        ok = table.offset[i0 + info.pageWidth] == table.offset[i0] + 8u;
                    }
                }
                table.pairs16 = ok;
            }
        }
    }
    return table;
}

}  // namespace

std::uint32_t hostToLocal(LocalMemory& memory,
                          const BufferView& destination,
                          const TransferRect& rect,
                          std::span<const std::uint8_t> data) {
    const std::uint32_t bpp = psmInfo(destination.psm).transferBpp;
    if (g_uploadTablesEnabled && (bpp == 32u || bpp == 8u || bpp == 4u) && rect.x + rect.width <= kTransferCoordinateWrap &&
        rect.y + rect.height <= kTransferCoordinateWrap &&
        static_cast<std::uint64_t>(rect.width) * rect.height * bpp <= static_cast<std::uint64_t>(data.size()) * 8u) {
        const PsmInfo& info = psmInfo(destination.psm);
        const std::size_t tableIndex = static_cast<std::size_t>(&info - kPsmTable.data());
        const UploadTable& table = uploadTable(tableIndex, info, bpp);
        if (table.state == 1) {
            const RowWalker walker(info, destination);
            std::uint8_t* bytes = memory.bytes().data();
            const std::uint8_t* src = data.data();
            const std::uint32_t pageWidth = info.pageWidth;
            std::uint64_t index = 0;
            for (std::uint32_t row = 0; row < rect.height; ++row) {
                const std::uint32_t y = rect.y + row;
                const std::size_t rowBase = static_cast<std::size_t>(y & (info.pageHeight - 1u)) * pageWidth;
                const std::uint16_t* rowOffset = table.offset.data() + rowBase;
                const std::uint8_t* rowShift = table.shift.data() + rowBase;
                const std::uint32_t pageRow = (y >> walker.heightShift) * walker.perRow;
                std::uint32_t x = rect.x;
                const std::uint32_t end = rect.x + rect.width;
                // NX-2026-11-29-EM: rows y and y + 1 (y even) together when every group of eight starts on a
                // multiple of 8 (see UploadTable::pairs16): each 64-byte block column piece gets its eight
                // 8-byte pairs, row y and row y + 1 alternating, in one contiguous store. Same bytes at the same
                // addresses as the row-by-row copy below. Run EK, race: hostToLocal was 8.7% of the GS thread,
                // most of it the eight 32-bit images of 64 x 672..1216 the game uploads every frame.
                if (bpp == 32u && table.pairs16 && (y & 1u) == 0u && row + 1u < rect.height && (rect.x & 7u) == 0u &&
                    (rect.width & 7u) == 0u) {
                    const std::uint8_t* src0 = src + index * 4u;
                    const std::uint8_t* src1 = src0 + static_cast<std::size_t>(rect.width) * 4u;
                    while (x < end) {
                        const std::uint32_t pageX = x >> walker.widthShift;
                        const std::uint32_t spanEnd = std::min(end, (pageX + 1u) << walker.widthShift);
                        const std::uint32_t base =
                            ((destination.basePointer + kBlocksPerPage * (pageRow + pageX)) % kBlocksTotal) * kBlockBytes;
                        const std::uint32_t inPage = x & (pageWidth - 1u);
                        const std::uint32_t count = spanEnd - x;
                        gt4_upload_pixels[0] += 2u * count;
                        for (std::uint32_t k = 0; k < count; k += 8u) {
                            const std::uint32_t at = (base + rowOffset[inPage + k]) & kLocalMemoryMask;
                            const std::uint8_t* a = src0 + static_cast<std::size_t>(x - rect.x + k) * 4u;
                            const std::uint8_t* b = src1 + static_cast<std::size_t>(x - rect.x + k) * 4u;
#if defined(__aarch64__)
                            // NX-2026-11-29-EN: the interleave in NEON registers. Run EM built it in an array
                            // on the stack (8-byte stores read back by the 64-byte copy), which the Switch's
                            // CPU cannot forward from store to load: the copy got 43% slower per MiB there,
                            // while it was faster on the PC. Same bytes, same order.
                            if (at + 64u <= kLocalMemoryBytes) {
                                const uint64x2_t a01 = vreinterpretq_u64_u8(vld1q_u8(a));
                                const uint64x2_t a23 = vreinterpretq_u64_u8(vld1q_u8(a + 16));
                                const uint64x2_t b01 = vreinterpretq_u64_u8(vld1q_u8(b));
                                const uint64x2_t b23 = vreinterpretq_u64_u8(vld1q_u8(b + 16));
                                std::uint8_t* to = bytes + at;
                                vst1q_u8(to, vreinterpretq_u8_u64(vzip1q_u64(a01, b01)));
                                vst1q_u8(to + 16, vreinterpretq_u8_u64(vzip2q_u64(a01, b01)));
                                vst1q_u8(to + 32, vreinterpretq_u8_u64(vzip1q_u64(a23, b23)));
                                vst1q_u8(to + 48, vreinterpretq_u8_u64(vzip2q_u64(a23, b23)));
                            } else
#endif
                            if (at + 64u <= kLocalMemoryBytes) {
                                std::uint64_t ra[4], rb[4], out[8];
                                std::memcpy(ra, a, 32);
                                std::memcpy(rb, b, 32);
                                for (int j = 0; j < 4; ++j) {
                                    out[2 * j] = ra[j];
                                    out[2 * j + 1] = rb[j];
                                }
                                std::memcpy(bytes + at, out, 64);
                            } else {
                                for (std::uint32_t j = 0; j < 4u; ++j) {
                                    std::memcpy(bytes + ((at + 16u * j) & kLocalMemoryMask), a + 8u * j, 8);
                                    std::memcpy(bytes + ((at + 16u * j + 8u) & kLocalMemoryMask), b + 8u * j, 8);
                                }
                            }
                        }
                        x = spanEnd;
                    }
                    index += 2u * static_cast<std::uint64_t>(rect.width);
                    ++row;
                    continue;
                }
                while (x < end) {
                    const std::uint32_t pageX = x >> walker.widthShift;
                    const std::uint32_t spanEnd = std::min(end, (pageX + 1u) << walker.widthShift);
                    const std::uint32_t base =
                        ((destination.basePointer + kBlocksPerPage * (pageRow + pageX)) % kBlocksTotal) * kBlockBytes;
                    const std::uint32_t inPage = x & (pageWidth - 1u);
                    const std::uint32_t count = spanEnd - x;
                    if (bpp == 32u) {
                        // NX-2026-11-27-CS: in the 32-bit layouts the pixels of a row sit in memory in
                        // pairs (words 0,1 then 4,5 then 8,9 ... of a column), so two neighbours go in
                        // one 8-byte copy whenever the table says the second follows the first. Same
                        // bytes stored. Run CR: this loop was 31% of the GS thread in the menus that
                        // show a movie (3.5 MiB of 32-bit pixels uploaded per frame).
                        std::uint32_t k = 0;
                        gt4_upload_pixels[0] += count; // NX-2026-11-28-DX
                        while (k < count) {
                            const std::uint32_t offset = rowOffset[inPage + k];
                            const std::uint32_t at = (base + offset) & kLocalMemoryMask;
                            // NX-2026-11-28-DX: eight pixels of one block row in four fixed copies
                            // (see UploadTable::groups8). Same bytes stored. Run DW, race: this
                            // function was 10% of the GS thread.
                            if (table.groups8 && ((inPage + k) & 7u) == 0u && k + 8u <= count && at + 56u <= kLocalMemoryBytes) {
                                const std::uint8_t* from = src + index * 4u;
                                std::uint8_t* to = bytes + at;
                                std::memcpy(to, from, 8);
                                std::memcpy(to + 16, from + 8, 8);
                                std::memcpy(to + 32, from + 16, 8);
                                std::memcpy(to + 48, from + 24, 8);
                                k += 8u;
                                index += 8u;
                                continue;
                            }
                            if (k + 1u < count && rowOffset[inPage + k + 1u] == offset + 4u && at + 8u <= kLocalMemoryBytes) {
                                std::memcpy(bytes + at, src + index * 4u, 8);
                                k += 2u;
                                index += 2u;
                            } else {
                                std::memcpy(bytes + at, src + index * 4u, 4);
                                ++k;
                                ++index;
                            }
                        }
                    } else if (bpp == 8u) {
                        gt4_upload_pixels[1] += count; // NX-2026-11-28-DX
                        for (std::uint32_t k = 0; k < count; ++k, ++index) {
                            bytes[(base + rowOffset[inPage + k]) & kLocalMemoryMask] = src[index];
                        }
                    } else {
                        gt4_upload_pixels[2] += count; // NX-2026-11-28-DX
                        for (std::uint32_t k = 0; k < count; ++k, ++index) {
                            const std::uint32_t value = (index & 1u) ? (src[index >> 1] >> 4) : (src[index >> 1] & 0x0Fu);
                            std::uint8_t& b = bytes[(base + rowOffset[inPage + k]) & kLocalMemoryMask];
                            const std::uint32_t sh = rowShift[inPage + k];
                            b = static_cast<std::uint8_t>((b & ~(0x0Fu << sh)) | (value << sh));
                        }
                    }
                    x = spanEnd;
                }
            }
            return rect.width * rect.height;
        }
    }
    // NX-2026-11-27-AI: row-walking path for 32, 8 and 4 bit uploads that do not wrap and whose data is
    // complete. The loop below it decodes and bounds-checks every texel and writes it through a generic
    // read-modify-write of four bytes; car select uploads about 3.6 MiB of 4 and 8 bit texels per frame
    // (gif_ms 32 per frame in run AH). Same addressing (RowWalker), same bits stored.
    if ((bpp == 32u || bpp == 8u || bpp == 4u) && rect.x + rect.width <= kTransferCoordinateWrap &&
        rect.y + rect.height <= kTransferCoordinateWrap &&
        static_cast<std::uint64_t>(rect.width) * rect.height * bpp <= static_cast<std::uint64_t>(data.size()) * 8u) {
        const PsmInfo& info = psmInfo(destination.psm);
        const RowWalker walker(info, destination);
        const std::size_t tableIndex = static_cast<std::size_t>(&info - kPsmTable.data());
        std::uint8_t* bytes = memory.bytes().data();
        const std::uint8_t* src = data.data();
        std::uint64_t index = 0;
        for (std::uint32_t row = 0; row < rect.height; ++row) {
            const std::uint32_t y = rect.y + row;
            const InPageLocation* rowTable = kInPageTables.perPsm[tableIndex].data() +
                                             static_cast<std::size_t>(y & (info.pageHeight - 1u)) * info.pageWidth;
            for (std::uint32_t column = 0; column < rect.width; ++column, ++index) {
                const PixelSlot slot = walker.slot(rect.x + column, y, rowTable);
                if (bpp == 32u) {
                    if (slot.bitShift == 0u && slot.bitWidth == 32u && slot.byteOffset + 4u <= kLocalMemoryBytes) {
                        std::memcpy(bytes + slot.byteOffset, src + index * 4u, 4);
                    } else {
                        std::uint32_t value = 0;
                        std::memcpy(&value, src + index * 4u, 4);
                        memory.writeSlot(slot, value);
                    }
                } else if (bpp == 8u) {
                    if (slot.bitWidth == 8u && (slot.bitShift & 7u) == 0u) {
                        bytes[(slot.byteOffset + (slot.bitShift >> 3)) & kLocalMemoryMask] = src[index];
                    } else {
                        memory.writeSlot(slot, src[index]);
                    }
                } else {
                    const std::uint32_t value = (index & 1u) ? (src[index >> 1] >> 4) : (src[index >> 1] & 0x0Fu);
                    if (slot.bitWidth == 4u && (slot.bitShift & 3u) == 0u) {
                        std::uint8_t& b = bytes[(slot.byteOffset + (slot.bitShift >> 3)) & kLocalMemoryMask];
                        const std::uint32_t sh = slot.bitShift & 4u;
                        b = static_cast<std::uint8_t>((b & ~(0x0Fu << sh)) | (value << sh));
                    } else {
                        memory.writeSlot(slot, value);
                    }
                }
            }
        }
        return rect.width * rect.height;
    }
    std::uint32_t pixelsWritten = 0;
    for (std::uint32_t row = 0; row < rect.height; ++row) {
        for (std::uint32_t column = 0; column < rect.width; ++column) {
            const std::uint64_t index = static_cast<std::uint64_t>(row) * rect.width + column;
            std::uint32_t value = 0;
            if (!decodeHostTexel(data, bpp, index, value)) return pixelsWritten;
            const std::uint32_t x = (rect.x + column) % kTransferCoordinateWrap;
            const std::uint32_t y = (rect.y + row) % kTransferCoordinateWrap;
            memory.writePixel(destination, x, y, value);
            ++pixelsWritten;
        }
    }
    return pixelsWritten;
}

void localToLocal(LocalMemory& memory,
                  const BufferView& source,
                  std::uint32_t sourceX,
                  std::uint32_t sourceY,
                  const BufferView& destination,
                  std::uint32_t destinationX,
                  std::uint32_t destinationY,
                  std::uint32_t width,
                  std::uint32_t height,
                  TransferDirection direction) {
    const bool upperFirst = direction == TransferDirection::UpperLeftToLowerRight ||
                            direction == TransferDirection::UpperRightToLowerLeft;
    const bool leftFirst = direction == TransferDirection::UpperLeftToLowerRight ||
                           direction == TransferDirection::LowerLeftToUpperRight;

    for (std::uint32_t rowStep = 0; rowStep < height; ++rowStep) {
        const std::uint32_t row = upperFirst ? rowStep : height - 1u - rowStep;
        for (std::uint32_t columnStep = 0; columnStep < width; ++columnStep) {
            const std::uint32_t column = leftFirst ? columnStep : width - 1u - columnStep;
            const std::uint32_t sx = (sourceX + column) % kTransferCoordinateWrap;
            const std::uint32_t sy = (sourceY + row) % kTransferCoordinateWrap;
            const std::uint32_t dx = (destinationX + column) % kTransferCoordinateWrap;
            const std::uint32_t dy = (destinationY + row) % kTransferCoordinateWrap;
            const std::uint32_t value = memory.readPixel(source, sx, sy);
            memory.writePixel(destination, dx, dy, value);
        }
    }
}

TransferStatus localToHost(const LocalMemory& memory,
                           const BufferView& source,
                           const TransferRect& rect,
                           std::vector<std::uint8_t>& hostData) {
    const std::uint32_t bpp = psmInfo(source.psm).transferBpp;
    if (bpp == 4) return TransferStatus::IllegalFormat;

    hostData.assign(hostBytesFor(source.psm, rect.width, rect.height), 0);
    for (std::uint32_t row = 0; row < rect.height; ++row) {
        for (std::uint32_t column = 0; column < rect.width; ++column) {
            const std::uint64_t index = static_cast<std::uint64_t>(row) * rect.width + column;
            const std::uint32_t x = (rect.x + column) % kTransferCoordinateWrap;
            const std::uint32_t y = (rect.y + row) % kTransferCoordinateWrap;
            encodeHostTexel(hostData, bpp, index, memory.readPixel(source, x, y));
        }
    }
    return TransferStatus::Ok;
}

std::optional<std::uint64_t> readbackQwords(std::uint32_t psmCode, std::uint32_t width, std::uint32_t height) {
    const std::uint32_t selector = psmCode & 7u;
    if (selector == 4u) return std::nullopt;  // 4-bit formats are illegal for LOCAL->HOST
    std::uint64_t bpp = 32;
    switch (selector) {
    case 1: bpp = 24; break;
    case 2: bpp = 16; break;
    case 3: bpp = 8; break;
    default: bpp = 32; break;  // 0, and 5..7 count as 32 (chapter 10.2)
    }
    const std::uint64_t bits = static_cast<std::uint64_t>(width) * height * bpp;
    return (bits + 127u) / 128u;
}

// ---------------------------------------------------------------------------
// Reinterpretation maps
// ---------------------------------------------------------------------------

ReinterpMap buildReinterpMap(Psm view, Psm store) {
    const PsmInfo& viewInfo = psmInfo(view);
    const PsmInfo& storeInfo = psmInfo(store);

    // Every store pixel of one page, indexed by the page bit it starts at.
    struct StorePixel {
        std::uint32_t bitStart;
        std::uint8_t bitWidth;
        std::uint16_t x;
        std::uint16_t y;
    };
    std::vector<StorePixel> storePixels;
    std::vector<std::int32_t> bitOwner(kPageBitCount, -1);
    for (std::uint32_t y = 0; y < storeInfo.pageHeight; ++y) {
        for (std::uint32_t x = 0; x < storeInfo.pageWidth; ++x) {
            const PixelSlot slot = pageLocalSlot(store, x, y);
            const std::uint32_t owner = static_cast<std::uint32_t>(storePixels.size());
            storePixels.push_back({slot.bitAddress(), slot.bitWidth, static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y)});
            for (std::uint32_t bit = 0; bit < slot.bitWidth; ++bit) {
                bitOwner[slot.bitAddress() + bit] = static_cast<std::int32_t>(owner);
            }
        }
    }

    ReinterpMap map(static_cast<std::size_t>(viewInfo.pageWidth) * viewInfo.pageHeight);
    for (std::uint32_t y = 0; y < viewInfo.pageHeight; ++y) {
        for (std::uint32_t x = 0; x < viewInfo.pageWidth; ++x) {
            const PixelSlot slot = pageLocalSlot(view, x, y);
            ReinterpTexel& entry = map[static_cast<std::size_t>(y) * viewInfo.pageWidth + x];
            entry = {0, 0, 0, slot.bitWidth, false};

            const std::int32_t first = bitOwner[slot.bitAddress()];
            if (first < 0) continue;
            bool sameOwner = true;
            for (std::uint32_t bit = 0; bit < slot.bitWidth; ++bit) {
                const std::uint32_t address = slot.bitAddress() + bit;
                if (address >= kPageBitCount || bitOwner[address] != first) {
                    sameOwner = false;
                    break;
                }
            }
            if (!sameOwner) continue;

            const StorePixel& pixel = storePixels[static_cast<std::size_t>(first)];
            entry.storeX = pixel.x;
            entry.storeY = pixel.y;
            entry.bitOffset = static_cast<std::uint8_t>(slot.bitAddress() - pixel.bitStart);
            entry.mapped = true;
        }
    }
    return map;
}

// ---------------------------------------------------------------------------
// Format predicates
// ---------------------------------------------------------------------------

bool formatsShareBits(Psm first, Psm second) {
    return kSharedBitsTable[static_cast<std::uint32_t>(first) & kPsmCodeMask][static_cast<std::uint32_t>(second) & kPsmCodeMask];
}

bool formatsCompatibleDepth(Psm first, Psm second) {
    return kCompatibleDepthTable[static_cast<std::uint32_t>(first) & kPsmCodeMask][static_cast<std::uint32_t>(second) & kPsmCodeMask];
}

bool formatsSameSwizzle(Psm first, Psm second) {
    return kSameSwizzleTable[static_cast<std::uint32_t>(first) & kPsmCodeMask][static_cast<std::uint32_t>(second) & kPsmCodeMask];
}

const FormatPredicateTable& sharedBitsTable() {
    return kSharedBitsTable;
}

const FormatPredicateTable& compatibleDepthTable() {
    return kCompatibleDepthTable;
}

const FormatPredicateTable& sameSwizzleTable() {
    return kSameSwizzleTable;
}

std::uint32_t validBitMask(Psm psm) {
    return psmInfo(psm).validBitMask32;
}

}  // namespace hwgs::memory
