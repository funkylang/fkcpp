//
//  Tests for fkcpp::io — the I/O singleton on top of fkcpp::posix.
//
//  Runnable standalone; non-TTY checks run in any environment, and the
//  raw-mode round-trip runs when stdout is a real terminal (e.g. under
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
  fkcpp::io::write("IO-MARKER-42\n");        // const char*
  fkcpp::io::write(std::string("via std::string "));
  fkcpp::io::write(std::string_view{"via string_view"});

  bool completed = false;
  for (const auto &event : fkcpp::io::get_events(1.0)) {
    if (dynamic_cast<const fkcpp::io::write_completed_event *>(event.get())) {
      completed = true;
    }
  }
  check(completed, "queued writes flush via get_events");

  // A second pass with nothing queued must not hang or fail.
  auto idle = fkcpp::io::get_events(0.1);
  (void)idle;
}

// ---------------------------------------------------------------------------
// Raw mode on a real terminal: enter, verify the device state through the
// posix accessors, exit, and confirm the original state is restored.
void test_raw_mode_round_trip() {
  if (!fkcpp::term::is_tty()) {
    std::cout << "skip raw-mode round trip (stdout is not a TTY)\n";
    return;
  }

  // Baseline: a normal terminal has canonical mode and echo on.
  auto baseline =
    fkcpp::posix::terminal_attributes::get(fkcpp::posix::stdin_fd);
  const bool was_canonical = baseline.use_canonical_mode();
  const bool was_echo = baseline.echo_characters();

  // Create terminal explicitly for this test
  fkcpp::term::Terminal screen;
  check(screen.enter_raw_mode(), "enter_raw_mode succeeds on TTY");

  auto raw =
    fkcpp::posix::terminal_attributes::get(fkcpp::posix::stdin_fd);
  check(!raw.use_canonical_mode(), "raw mode: ICANON cleared on device");
  check(!raw.echo_characters(), "raw mode: ECHO cleared on device");
  check(raw.minimum_characters_for_canonical_read() == 1,
        "raw mode: VMIN is 1 on device");

  screen.exit_raw_mode();

  auto restored =
    fkcpp::posix::terminal_attributes::get(fkcpp::posix::stdin_fd);
  check(restored.use_canonical_mode() == was_canonical,
        "exit_raw_mode restores canonical flag");
  check(restored.echo_characters() == was_echo,
        "exit_raw_mode restores echo flag");
}

} // namespace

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
