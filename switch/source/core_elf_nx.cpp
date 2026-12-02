// Makes core.elf from the game's disc image, on the console.
//
// The game's program is the file CORE.GT4 in the root of the disc: a six-byte header (flags, size of the unpacked
// image) and a raw deflate stream. Unpacked it is a list of sections (address, size, bytes) and an entry address.
// The runtime wants an ELF file, so the sections are merged into segments and written with program headers. This is
// the same work as the donor's scripts/gt4_core.py and scripts/disc.py on the PC (switch/tools/prepare-ee-from-iso.sh),
// byte for byte: tools/emu-debug/core_elf_test.sh compares the two results.
//
// NX-2026-12-02-GO: before this the user had to copy a core.elf made on the PC next to the program.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>

#if !defined(O_BINARY)
#define O_BINARY 0
#endif

namespace {

constexpr std::uint32_t kSector = 2048;

std::uint32_t le32(const std::uint8_t *p) {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}
std::uint32_t le16(const std::uint8_t *p) { return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8); }

void say(char *message, std::size_t cap, const char *text) {
  if (message && cap) std::snprintf(message, cap, "%s", text);
}

// The image is read through a file descriptor: a disc image is larger than 2 GiB and the offsets must be 64 bits.
bool read_at(int file, std::uint64_t offset, std::uint8_t *out, std::size_t bytes) {
  if (lseek(file, static_cast<off_t>(offset), SEEK_SET) == static_cast<off_t>(-1)) return false;
  std::size_t done = 0;
  while (done < bytes) {
    const ssize_t got = read(file, out + done, bytes - done);
    if (got <= 0) return false;
    done += static_cast<std::size_t>(got);
  }
  return true;
}

// The extent of CORE.GT4 in the root directory of the image's first layer.
bool find_core(int iso, std::uint32_t &sector, std::uint32_t &size) {
  std::uint8_t pvd[kSector];
  if (!read_at(iso, 16ull * kSector, pvd, kSector) || std::memcmp(pvd, "\x01" "CD001", 6) != 0) return false;
  const std::uint32_t root_sector = le32(pvd + 158), root_size = le32(pvd + 166);
  if (root_size == 0 || root_size > (4u << 20)) return false;
  std::vector<std::uint8_t> root((root_size + kSector - 1) / kSector * kSector);
  if (!read_at(iso, static_cast<std::uint64_t>(root_sector) * kSector, root.data(), root.size())) return false;
  std::uint32_t offset = 0;
  while (offset < root_size) {
    const std::uint32_t length = root[offset];
    if (length == 0) {
      offset = (offset / kSector + 1) * kSector;
      continue;
    }
    if (offset + length > root.size() || length < 34) return false;
    const std::uint8_t *record = root.data() + offset;
    offset += length;
    std::uint32_t name_length = record[32];
    if (33 + name_length > length || (record[25] & 2)) continue;
    std::string name(reinterpret_cast<const char *>(record + 33), name_length);
    const std::size_t version = name.find(';');
    if (version != std::string::npos) name.resize(version);
    for (char &c : name)
      if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (name == "CORE.GT4") {
      sector = le32(record + 2);
      size = le32(record + 10);
      return true;
    }
  }
  return false;
}

// A raw deflate stream (RFC 1951) into `out`, which must come out at exactly `expected` bytes.
class Inflater {
 public:
  Inflater(const std::uint8_t *data, std::size_t size) : data_(data), size_(size) {}

  bool run(std::vector<std::uint8_t> &out, std::size_t expected) {
    out.clear();
    out.reserve(expected);
    for (;;) {
      const std::uint32_t last = bits(1), type = bits(2);
      if (bad_) return false;
      if (type == 0) {
        bit_count_ = 0;  // to the next byte
        bit_buffer_ = 0;
        if (at_ + 4 > size_) return false;
        const std::uint32_t length = le16(data_ + at_), check = le16(data_ + at_ + 2);
        at_ += 4;
        if ((length ^ check) != 0xFFFFu || at_ + length > size_ || out.size() + length > expected) return false;
        out.insert(out.end(), data_ + at_, data_ + at_ + length);
        at_ += length;
      } else if (type == 1) {
        if (!fixed_made_) make_fixed();
        if (!block(out, expected, fixed_literals_, fixed_distances_)) return false;
      } else if (type == 2) {
        Table literals, distances;
        if (!dynamic(literals, distances) || !block(out, expected, literals, distances)) return false;
      } else {
        return false;
      }
      if (last) break;
    }
    return !bad_ && out.size() == expected;
  }

 private:
  struct Table {
    std::uint16_t count[16] = {};
    std::uint16_t symbol[288] = {};
  };

  std::uint32_t bits(std::uint32_t n) {
    while (bit_count_ < n) {
      if (at_ >= size_) {
        bad_ = true;
        return 0;
      }
      bit_buffer_ |= static_cast<std::uint32_t>(data_[at_++]) << bit_count_;
      bit_count_ += 8;
    }
    const std::uint32_t value = bit_buffer_ & ((1u << n) - 1u);
    bit_buffer_ >>= n;
    bit_count_ -= n;
    return value;
  }

  static bool build(Table &table, const std::uint8_t *lengths, std::uint32_t n) {
    std::memset(table.count, 0, sizeof table.count);
    for (std::uint32_t i = 0; i < n; ++i) ++table.count[lengths[i]];
    table.count[0] = 0;
    int left = 1;
    for (int length = 1; length < 16; ++length) {
      left = (left << 1) - table.count[length];
      if (left < 0) return false;  // more codes than the lengths allow
    }
    std::uint16_t offsets[16];
    offsets[1] = 0;
    for (int length = 1; length < 15; ++length) offsets[length + 1] = static_cast<std::uint16_t>(offsets[length] + table.count[length]);
    for (std::uint32_t i = 0; i < n; ++i)
      if (lengths[i] != 0) table.symbol[offsets[lengths[i]]++] = static_cast<std::uint16_t>(i);
    return true;
  }

  int decode(const Table &table) {
    int code = 0, first = 0, index = 0;
    for (int length = 1; length < 16; ++length) {
      code |= static_cast<int>(bits(1));
      if (bad_) return -1;
      const int count = table.count[length];
      if (code - count < first) return table.symbol[index + (code - first)];
      index += count;
      first += count;
      first <<= 1;
      code <<= 1;
    }
    return -1;
  }

  void make_fixed() {
    std::uint8_t lengths[288];
    for (int i = 0; i < 144; ++i) lengths[i] = 8;
    for (int i = 144; i < 256; ++i) lengths[i] = 9;
    for (int i = 256; i < 280; ++i) lengths[i] = 7;
    for (int i = 280; i < 288; ++i) lengths[i] = 8;
    build(fixed_literals_, lengths, 288);
    for (int i = 0; i < 30; ++i) lengths[i] = 5;
    build(fixed_distances_, lengths, 30);
    fixed_made_ = true;
  }

  bool dynamic(Table &literals, Table &distances) {
    static const std::uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const std::uint32_t literal_count = bits(5) + 257, distance_count = bits(5) + 1, code_count = bits(4) + 4;
    if (bad_ || literal_count > 286 || distance_count > 30) return false;
    std::uint8_t lengths[320] = {};
    for (std::uint32_t i = 0; i < code_count; ++i) lengths[order[i]] = static_cast<std::uint8_t>(bits(3));
    Table codes;
    if (bad_ || !build(codes, lengths, 19)) return false;
    std::uint32_t index = 0;
    std::memset(lengths, 0, sizeof lengths);
    while (index < literal_count + distance_count) {
      const int symbol = decode(codes);
      if (symbol < 0) return false;
      if (symbol < 16) {
        lengths[index++] = static_cast<std::uint8_t>(symbol);
        continue;
      }
      std::uint8_t value = 0;
      std::uint32_t repeat;
      if (symbol == 16) {
        if (index == 0) return false;
        value = lengths[index - 1];
        repeat = 3 + bits(2);
      } else if (symbol == 17) {
        repeat = 3 + bits(3);
      } else {
        repeat = 11 + bits(7);
      }
      if (bad_ || index + repeat > literal_count + distance_count) return false;
      while (repeat--) lengths[index++] = value;
    }
    if (lengths[256] == 0) return false;  // no end-of-block code
    return build(literals, lengths, literal_count) && build(distances, lengths + literal_count, distance_count);
  }

  bool block(std::vector<std::uint8_t> &out, std::size_t expected, const Table &literals, const Table &distances) {
    static const std::uint16_t length_base[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                  31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const std::uint8_t length_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const std::uint16_t distance_base[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                                    193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const std::uint8_t distance_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
      int symbol = decode(literals);
      if (symbol < 0) return false;
      if (symbol < 256) {
        if (out.size() >= expected) return false;
        out.push_back(static_cast<std::uint8_t>(symbol));
        continue;
      }
      if (symbol == 256) return true;
      symbol -= 257;
      if (symbol >= 29) return false;
      const std::uint32_t length = length_base[symbol] + bits(length_extra[symbol]);
      const int distance_symbol = decode(distances);
      if (distance_symbol < 0 || distance_symbol >= 30) return false;
      const std::uint32_t distance = distance_base[distance_symbol] + bits(distance_extra[distance_symbol]);
      if (bad_ || distance > out.size() || out.size() + length > expected) return false;
      std::size_t from = out.size() - distance;
      for (std::uint32_t i = 0; i < length; ++i) out.push_back(out[from++]);  // may overlap what it writes
    }
  }

  const std::uint8_t *data_;
  std::size_t size_;
  std::size_t at_ = 0;
  std::uint32_t bit_buffer_ = 0, bit_count_ = 0;
  bool bad_ = false;
  bool fixed_made_ = false;
  Table fixed_literals_, fixed_distances_;
};

struct Part {
  std::uint32_t address;
  std::vector<std::uint8_t> bytes;
};

void put32(std::vector<std::uint8_t> &out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}
void put16(std::vector<std::uint8_t> &out, std::uint32_t value) {
  out.push_back(static_cast<std::uint8_t>(value));
  out.push_back(static_cast<std::uint8_t>(value >> 8));
}

// The unpacked image into an ELF file: sections merged into segments, one program header each.
bool image_to_elf(const std::vector<std::uint8_t> &image, std::vector<std::uint8_t> &elf) {
  std::size_t offset = 0;
  for (int i = 0; i < 2; ++i) {
    if (offset + 2 > image.size()) return false;
    offset += 2 + le16(image.data() + offset);
  }
  if (offset + 8 > image.size()) return false;
  const std::int32_t count = static_cast<std::int32_t>(le32(image.data() + offset));
  const std::uint32_t entry = le32(image.data() + offset + 4);
  offset += 8;
  if (count <= 0 || count > 4096) return false;
  std::vector<Part> parts;
  for (std::int32_t i = 0; i < count; ++i) {
    if (offset + 8 > image.size()) return false;
    const std::uint32_t address = le32(image.data() + offset), size = le32(image.data() + offset + 4);
    if (offset + 8 + static_cast<std::size_t>(size) > image.size()) return false;
    parts.push_back(Part{address, std::vector<std::uint8_t>(image.begin() + offset + 8, image.begin() + offset + 8 + size)});
    offset += 8 + size;
  }
  if (offset != image.size()) return false;
  // By address, the longer one first where two start at the same place.
  std::stable_sort(parts.begin(), parts.end(), [](const Part &a, const Part &b) {
    return a.address != b.address ? a.address < b.address : a.bytes.size() > b.bytes.size();
  });
  std::vector<Part> segments;
  for (Part &part : parts) {
    if (!segments.empty()) {
      Part &last = segments.back();
      const std::uint64_t end = static_cast<std::uint64_t>(last.address) + last.bytes.size();
      if (part.address < end) {
        const std::size_t at = part.address - last.address;
        const std::size_t shared = std::min(part.bytes.size(), last.bytes.size() - at);
        if (std::memcmp(last.bytes.data() + at, part.bytes.data(), shared) != 0) return false;  // overlap with other bytes
        if (static_cast<std::uint64_t>(part.address) + part.bytes.size() > end)
          last.bytes.insert(last.bytes.end(), part.bytes.begin() + (end - part.address), part.bytes.end());
        continue;
      }
    }
    segments.push_back(std::move(part));
  }
  constexpr std::uint32_t kHeader = 52, kProgramHeader = 32;
  const std::uint32_t data_at = (kHeader + kProgramHeader * static_cast<std::uint32_t>(segments.size()) + 0xFFFu) & ~0xFFFu;
  std::vector<std::uint8_t> headers, bodies;
  for (const Part &segment : segments) {
    const std::uint32_t pad = (0u - (data_at + static_cast<std::uint32_t>(bodies.size()))) & 0x7Fu;
    bodies.insert(bodies.end(), pad, 0);
    put32(headers, 1);                                                       // PT_LOAD
    put32(headers, data_at + static_cast<std::uint32_t>(bodies.size()));     // offset in the file
    put32(headers, segment.address);
    put32(headers, segment.address);
    put32(headers, static_cast<std::uint32_t>(segment.bytes.size()));
    put32(headers, static_cast<std::uint32_t>(segment.bytes.size()));
    put32(headers, 7);                                                       // read, write, execute
    put32(headers, 0x80);
    bodies.insert(bodies.end(), segment.bytes.begin(), segment.bytes.end());
  }
  elf.clear();
  static const std::uint8_t ident[16] = {0x7F, 'E', 'L', 'F', 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  elf.insert(elf.end(), ident, ident + 16);
  put16(elf, 2);           // executable
  put16(elf, 8);           // MIPS
  put32(elf, 1);
  put32(elf, entry);
  put32(elf, kHeader);     // program headers follow the header
  put32(elf, 0);
  put32(elf, 0x20924001);  // R5900 flags
  put16(elf, kHeader);
  put16(elf, kProgramHeader);
  put16(elf, static_cast<std::uint32_t>(segments.size()));
  put16(elf, 40);
  put16(elf, 0);
  put16(elf, 0);
  elf.insert(elf.end(), headers.begin(), headers.end());
  elf.resize(data_at, 0);
  elf.insert(elf.end(), bodies.begin(), bodies.end());
  return true;
}

}  // namespace

// Writes `elf_path` from the CORE.GT4 of the disc image at `iso_path`. Returns 0, or a number above 0 with a
// sentence in `message` saying what failed. An existing file at `elf_path` is replaced only when all went well.
extern "C" int gt4_make_core_elf(const char *iso_path, const char *elf_path, char *message, std::size_t message_cap) {
  static_assert(sizeof(off_t) == 8, "disc images are larger than 2 GiB");
  const int iso = open(iso_path, O_RDONLY | O_BINARY);
  if (iso < 0) {
    say(message, message_cap, "core.elf: cannot open the disc image.");
    return 1;
  }
  std::uint32_t sector = 0, size = 0;
  std::vector<std::uint8_t> packed;
  bool ok = find_core(iso, sector, size);
  if (!ok) {
    say(message, message_cap, "core.elf: no CORE.GT4 in the disc image (is it Gran Turismo 4?).");
  } else if (size < 8 || size > (64u << 20)) {
    ok = false;
    say(message, message_cap, "core.elf: CORE.GT4 has an unexpected size.");
  } else {
    packed.resize(size);
    ok = read_at(iso, static_cast<std::uint64_t>(sector) * kSector, packed.data(), size);
    if (!ok) say(message, message_cap, "core.elf: cannot read CORE.GT4 from the disc image.");
  }
  close(iso);
  if (!ok) return 2;

  const std::uint32_t unpacked_size = le32(packed.data() + 2);
  std::vector<std::uint8_t> image;
  if (unpacked_size == 0 || unpacked_size > (128u << 20) ||
      !Inflater(packed.data() + 6, packed.size() - 6).run(image, unpacked_size)) {
    say(message, message_cap, "core.elf: CORE.GT4 could not be unpacked (another game version?).");
    return 3;
  }
  packed.clear();
  packed.shrink_to_fit();
  std::vector<std::uint8_t> elf;
  if (!image_to_elf(image, elf)) {
    say(message, message_cap, "core.elf: the unpacked CORE.GT4 has an unexpected layout.");
    return 4;
  }
  const std::string temporary = std::string(elf_path) + ".tmp";
  std::FILE *out = std::fopen(temporary.c_str(), "wb");
  if (!out) {
    say(message, message_cap, "core.elf: cannot write next to the program (is the card full or read-only?).");
    return 5;
  }
  const bool written = std::fwrite(elf.data(), 1, elf.size(), out) == elf.size();
  const bool closed = std::fclose(out) == 0;
  if (!written || !closed) {
    std::remove(temporary.c_str());
    say(message, message_cap, "core.elf: writing failed (is the card full?).");
    return 5;
  }
  std::remove(elf_path);
  if (std::rename(temporary.c_str(), elf_path) != 0) {
    std::remove(temporary.c_str());
    say(message, message_cap, "core.elf: could not put the new file in place.");
    return 5;
  }
  say(message, message_cap, "core.elf made from the disc image.");
  return 0;
}

#if defined(GT4_CORE_ELF_TEST)
int main(int argc, char **argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: core_elf_test <iso> <output elf>\n");
    return 2;
  }
  char message[160] = "";
  const int result = gt4_make_core_elf(argv[1], argv[2], message, sizeof message);
  std::printf("%d %s\n", result, message);
  return result;
}
#endif
