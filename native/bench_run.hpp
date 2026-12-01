#pragma once
// Fixed benchmark scene for the Switch build: one recorded pad session, replayed at the same guest VBlanks on
// every later build, so two builds are measured on the same frames without anyone navigating the menus.
// No platform calls here; switch/source/game_main_nx.cpp feeds it and tools/emu-debug/bench_run_test.cpp checks it.
//
// Files next to the NRO:
//   bench.rec           empty file made by the player: this run records. Delete it afterwards.
//   bench.txt           the recording (format of input_recording.hpp). Present without bench.rec: this run replays.
//   bench_card.ps2      the memory card as it was when the recording started
//   bench_card_run.ps2  the copy a replay plays on, so the player's own card is never written
//   bench.sig2          draws per 60 VBlanks of the scene; a replay compares its own against it. Written by the
//                       recording run, or by the first replay when it is missing (result says scene=baseline).
//                       (bench.sig of build FI summed a running total and is no longer read.)
//   bench_result.txt    one line appended per finished replay: build, measured window, frames per second
//
// Recording ends when the run ends. The abort hold (Plus for one second) is not part of it: pad states are held back
// while the abort button is down and dropped when the run is aborted, written late when the button was only tapped.
// A replay measures the last `window` VBlanks before the recording's end and then stops the run.

#include "input_recording.hpp"

#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace gt4::bench {

enum class Mode { off, record, replay };

class Run {
public:
  static constexpr std::uint64_t kSigVblanks = 60;
  static constexpr std::uint64_t kWindowMax = 1200;  // 20 s of guest time

  // `memcard_path` is the card the run would use; a replay changes it to its working copy. `message` is one log line.
  Mode start(const std::string &dir, std::string &memcard_path, std::string &message) {
    namespace fs = std::filesystem;
    dir_ = dir;
    mode_ = Mode::off;
    std::error_code ec;
    const std::string recording = dir + "/bench.txt";
    if (fs::exists(dir + "/bench.rec", ec)) {
      fs::remove(dir + "/bench.sig2", ec);
      if (fs::exists(memcard_path, ec)) {
        fs::copy_file(memcard_path, dir + "/bench_card.ps2", fs::copy_options::overwrite_existing, ec);
      } else {
        fs::remove(dir + "/bench_card.ps2", ec);
      }
      std::string error;
      if (!recorder_.open(recording, error)) {
        message = "bench: record failed: " + error;
        return mode_;
      }
      mode_ = Mode::record;
      message = "bench: RECORDING to bench.txt (bench.rec found); hold Plus to end, then delete bench.rec";
      return mode_;
    }
    if (!fs::exists(recording, ec)) {
      message = "bench: off (no bench.txt)";
      return mode_;
    }
    std::string error;
    last_change_ = 0;
    {
      // The VBlank of the recording's last pad change (its last `v` line).
      std::ifstream lines(recording);
      std::string kind, rest;
      std::uint64_t at = 0;
      while (lines >> kind) {
        if (kind == "v" && (lines >> at)) last_change_ = at;
        std::getline(lines, rest);
      }
    }
    if (!player_.load(recording, error) || player_.end() < 2 * kSigVblanks) {
      message = "bench: bench.txt not usable (" + (error.empty() ? std::string("too short") : error) + "); normal run";
      return mode_;
    }
    if (fs::exists(dir + "/bench_card.ps2", ec)) {
      const std::string work = dir + "/bench_card_run.ps2";
      fs::copy_file(dir + "/bench_card.ps2", work, fs::copy_options::overwrite_existing, ec);
      if (!ec) memcard_path = work;
    }
    {
      std::ifstream sig(dir + "/bench.sig2");
      std::uint64_t index = 0, sum = 0;
      while (sig >> index >> sum) recorded_sig_.push_back(sum);
    }
    window_ = player_.end() / 2 < kWindowMax ? player_.end() / 2 : kWindowMax;
    // The measured screen is the one reached by the last input: when the recording holds still for at least
    // 120 VBlanks after its last pad change (plus 60 for the screen to settle), measure that part only.
    {
      const std::uint64_t still_from = last_change_ + 60u;
      if (last_change_ != 0 && still_from + 120u <= player_.end()) {
        const std::uint64_t still = player_.end() - still_from;
        window_ = still < kWindowMax ? still : kWindowMax;
      }
    }
    mode_ = Mode::replay;
    char line[200];
    std::snprintf(line, sizeof line,
                  "bench: REPLAY of bench.txt, %zu pad changes, end at VBlank %" PRIu64 ", measured window %" PRIu64
                  " VBlanks; delete bench.txt to play",
                  player_.changes(), player_.end(), window_);
    message = line;
    return mode_;
  }

  Mode mode() const { return mode_; }
  bool finished() const { return finished_; }
  // First VBlank of a replay's measured window, 0 when no replay runs.
  std::uint64_t window_first() const { return mode_ == Mode::replay ? player_.end() - window_ : 0; }

  // Once per guest VBlank, VBlanks rising. `live` is the console's pad, `abort_held` the abort button, `draws` a
  // running total of the scene's draws (its growth per 60 VBlanks is the scene's signature). Returns the guest's pad.
  gt4::pad::PadState vblank(std::uint64_t v, const gt4::pad::PadState &live, bool abort_held, std::uint64_t now_ns,
                            std::uint64_t draws) {
    if (mode_ == Mode::off || v == 0) return live;
    last_vblank_ = v;
    sig_sum_ += draws >= prev_draws_ ? draws - prev_draws_ : draws;
    prev_draws_ = draws;
    if (v % kSigVblanks == 0) {
      sig_.push_back(sig_sum_);
      sig_sum_ = 0;
    }
    if (mode_ == Mode::record) {
      if (abort_held) {
        held_.push_back({v, live});
      } else {
        for (const auto &h : held_) recorder_.vblank(h.vblank, h.pad);
        held_.clear();
        recorder_.vblank(v, live);
      }
      return live;
    }
    if (v >= player_.end()) {
      if (!finished_) t1_ns_ = now_ns;
      finished_ = true;
      return gt4::pad::PadState{};
    }
    if (v == player_.end() - window_) t0_ns_ = now_ns;
    return player_.at(v);
  }

  // At the end of the run. Returns the result line (also appended to bench_result.txt after a complete replay).
  std::string finish(const char *build_id) {
    char line[256];
    if (mode_ == Mode::record) {
      std::uint64_t end = held_.empty() ? last_vblank_ : held_.front().vblank - 1;
      if (end < 1) end = 1;
      const std::uint64_t changes = recorder_.finish(end);
      write_sig(end);
      std::snprintf(line, sizeof line, "bench: recorded %" PRIu64 " pad changes, end at VBlank %" PRIu64, changes, end);
      mode_ = Mode::off;
      return line;
    }
    if (mode_ != Mode::replay) return {};
    mode_ = Mode::off;
    if (!finished_ || t1_ns_ <= t0_ns_ || t0_ns_ == 0) {
      std::snprintf(line, sizeof line, "bench: replay stopped at VBlank %" PRIu64 " of %" PRIu64 ", no result",
                    last_vblank_, player_.end());
      return line;
    }
    const double seconds = static_cast<double>(t1_ns_ - t0_ns_) * 1e-9;
    const double fps = static_cast<double>(window_) / seconds;
    // Scene check: the windows inside the measured part, replay against recording. A replay that drifted off the
    // recorded screens shows as a large difference; the figure is the largest relative difference of one window.
    const std::size_t first = static_cast<std::size_t>((player_.end() - window_) / kSigVblanks);
    const std::size_t last = static_cast<std::size_t>(player_.end() / kSigVblanks);
    double worst = -1.0;
    std::size_t compared = 0;
    for (std::size_t i = first; i < last && i < sig_.size() && i < recorded_sig_.size(); ++i) {
      const double a = static_cast<double>(recorded_sig_[i]), b = static_cast<double>(sig_[i]);
      const double base = a > b ? a : b;
      const double diff = base > 0 ? (a > b ? a - b : b - a) / base : 0.0;
      if (diff > worst) worst = diff;
      ++compared;
    }
    char scene[64];
    if (recorded_sig_.empty()) {
      write_sig(player_.end());
      std::snprintf(scene, sizeof scene, "scene=baseline");
    } else if (compared == 0) std::snprintf(scene, sizeof scene, "scene=unchecked");
    else std::snprintf(scene, sizeof scene, "scene_diff=%.1f%%/%zu", worst * 100.0, compared);
    std::snprintf(line, sizeof line, "bench: %s end=%" PRIu64 " window=%" PRIu64 " fps=%.2f ms_per_frame=%.3f %s",
                  build_id ? build_id : "?", player_.end(), window_, fps, 1000.0 / fps, scene);
    if (std::FILE *f = std::fopen((dir_ + "/bench_result.txt").c_str(), "a")) {
      std::fprintf(f, "%s\n", line);
      std::fclose(f);
    }
    return line;
  }

private:
  void write_sig(std::uint64_t end) {
    std::ofstream sig(dir_ + "/bench.sig2", std::ios::trunc);
    for (std::size_t i = 0; i < sig_.size() && (i + 1) * kSigVblanks <= end; ++i) sig << i << ' ' << sig_[i] << '\n';
  }

  Mode mode_ = Mode::off;
  std::string dir_;
  gt4::input_recording::Recorder recorder_;
  gt4::input_recording::Player player_;
  std::vector<gt4::input_recording::Player::Change> held_;
  std::vector<std::uint64_t> sig_, recorded_sig_;
  std::uint64_t last_change_ = 0;
  std::uint64_t sig_sum_ = 0, prev_draws_ = 0, last_vblank_ = 0, window_ = 0, t0_ns_ = 0, t1_ns_ = 0;
  bool finished_ = false;
};

}  // namespace gt4::bench
