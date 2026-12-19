//
//  Tests for fkcpp::io — the IoObject (regular object since the 2026-12-15
//  refactoring) on top of fkcpp::posix.
//
//  Runnable standalone; non-TTY checks run in any environment, and the
//  raw-mode round-trip runs when stdin is a real terminal (e.g. under
//  `script -qec ./build/test_io /dev/null`).
//

#include <fkcpp/io_object.hpp>
#include <fkcpp/posix.hpp>
#include <fkcpp/terminal.hpp>

#include <iostream>
#include <string>
#include <string_view>

namespace {

int failures = 0;

void check(bool condition, const char *what) {
  if (condition) {
    std::cout << "ok   " << what << "\n";
  } else {
    std::cout << "FAIL " << what << "\n";
    ++failures;
  }
}

// ---------------------------------------------------------------------------
// Write path: all three text forms must flush through the event loop and
// produce WRITE_COMPLETED events. The marker goes to real stdout so the
// harness can verify byte delivery independently.
void test_write_flush() {
  fkcpp::io::IoObject io;
  io.write("IO-MARKER-42\n");  // const char*
  io.write(std::string("via std::string "));
  io.write(std::string_view{"via string_view"});

  // Queued writes flush first, before any read waiting; with nothing
  // registered for reading this pass returns immediately.
  bool completed = false;
  for (const auto &event : io.get_events()) {
    if (dynamic_cast<const fkcpp::io::write_completed_event *>(event.get())) {
      completed = true;
    }
  }
  check(completed, "queued writes flush via get_events");

  // A second pass with nothing queued and a bounded timeout must not hang
  // or fail.
  io.set_timeout(std::chrono::milliseconds(100));
  auto idle = io.get_events();
  (void)idle;
  check(true, "idle get_events returns without hanging");
}

// ---------------------------------------------------------------------------
// Raw mode on a real terminal: initialize enters it, finalize restores the
// original device state (design doc §12.2 public surface — enter/exit_raw_mode
// are private implementation details now).
void test_raw_mode_round_trip() {
  if (!fkcpp::term::is_tty()) {
    std::cout << "skip raw-mode round trip (stdin is not a TTY)\n";
    return;
  }

  // Baseline: a normal terminal has canonical mode and echo on.
  auto baseline =
    fkcpp::posix::terminal_attributes::get(fkcpp::posix::stdin_fd);
  const bool was_canonical = baseline.use_canonical_mode();
  const bool was_echo = baseline.echo_characters();

  // initialize(io): size query + raw mode + setup escapes (direct io) +
  // resource registration. Throws on failure — the is_tty() gate above makes
  // that near-impossible, and a throw here should fail the test loudly.
  fkcpp::io::IoObject io;
  fkcpp::term::Terminal screen;   // declared after io: destroyed before it
  screen.initialize(io);

  auto raw = fkcpp::posix::terminal_attributes::get(fkcpp::posix::stdin_fd);
  check(!raw.use_canonical_mode(), "raw mode: ICANON cleared on device");
  check(!raw.echo_characters(), "raw mode: ECHO cleared on device");
  check(raw.minimum_characters_for_canonical_read() == 1,
        "raw mode: VMIN is 1 on device");

  screen.finalize();

  auto restored =
    fkcpp::posix::terminal_attributes::get(fkcpp::posix::stdin_fd);
  check(restored.use_canonical_mode() == was_canonical,
        "finalize restores canonical flag");
  check(restored.echo_characters() == was_echo,
        "finalize restores echo flag");
}

}  // namespace

int main() {
  std::cout << "fkcpp::io tests\n";
  test_write_flush();
  test_raw_mode_round_trip();

  if (failures == 0) {
    std::cout << "\nall io tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}