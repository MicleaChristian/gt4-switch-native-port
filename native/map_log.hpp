// Copyright 2026 GT4Recomp contributors. Licensed under the MIT License (see LICENSE).
#pragma once

// P1 step 0 (docs/switch/PRIORITIES.md): the per-screen map of VU1 programs and GS draw kinds, recorded on the PC build.
//
// Off by default. A build made with -DGT4_MAP_LOG=ON and a port made with `prepare_external_vulkan.py --map-hooks`
// carries the hooks; they record only when the environment variable GT4_MAP_LOG names an output file. When it is unset,
// every hook is one test of a plain bool that never changes after start.
//
// What is recorded, per time window (one line of JSON per window, file named by GT4_MAP_LOG):
// - every VU1 program run: program key (the donor's program_key over the reachable code), entry address, calls;
// - every GS primitive, grouped by draw kind: GIF path, primitive type, texture format and palette format, blending,
//   alpha and depth test, frame and depth formats, with the number of primitives and of runs (a run starts when the
//   draw kind differs from the previous primitive's);
// - every GS image transfer: direction (upload, read-back, local copy), formats, count and pixels.
// Windows close at each screen mark and every 600 VBlanks. Recording starts on the first label; the player marks
// screen changes with F5 (next label) and F6 (previous label). The labels come from the text file named by
// GT4_MAP_SCREENS (one per line; empty lines and lines starting with # are skipped), otherwise "screen N". The game
// window's title shows the current label.
//
// Unattended replay: with GT4_INPUT_REPLAY replaying a pad recording of an earlier run, GT4_MAP_MARKS may name that run's
// map log; its screen marks are applied again at the same VBlanks.
//
// Threads: VU1 runs, GS primitives and transfers and VBlanks may come from different threads; each table has its own
// mutex. GS primitives are counted in a per-thread run first and added to the table when the kind changes or after
// 4,096 primitives, so up to one run per thread can be counted in the window after the one it was drawn in.

#include <cstdint>
#include <string>

namespace gt4::map_log {

// Set once by start_from_environment() before the guest runs; read-only afterwards.
extern bool g_enabled;
inline bool enabled() { return g_enabled; }

// Reads GT4_MAP_LOG (output path) and GT4_MAP_SCREENS (labels). Returns true when recording is on.
bool start_from_environment();

// VU1 thread: one call of the program with this key at this entry (byte address in VU1 micro memory).
void on_vu1_program(std::uint64_t key, std::uint32_t entry);

// GS thread: the GIF path (0..3) of the packet being drawn now (gif::render).
void set_gif_path(int path);

// GS thread: one primitive drawn. prim_type is PRIM bits 0..2; attributes is the PRIM or PRMODE value that applies
// (PRMODECONT); the context registers are those of the context the attributes select.
void on_gs_primitive(std::uint32_t prim_type, std::uint64_t attributes, std::uint64_t tex0, std::uint64_t alpha,
                     std::uint64_t test, std::uint64_t frame, std::uint64_t zbuf);

// GS thread: a TRXDIR write starts an image transfer (0 upload, 1 read-back, 2 local copy).
void on_gs_transfer(std::uint64_t trxdir, std::uint64_t bitbltbuf, std::uint64_t trxreg);

// Emulation thread, once per guest VBlank. Returns true when a replayed mark (GT4_MAP_MARKS) changed the screen.
bool on_vblank();

// Window thread: step to the next (+1) or previous (-1) screen label. Closes the open window first.
void mark(int step);

// Current label for the window title, for example "GT4 map [3/12] Garage - F5 next, F6 back".
std::string title();

// Writes the open window and closes the file. Safe to call more than once.
void finish();

} // namespace gt4::map_log
