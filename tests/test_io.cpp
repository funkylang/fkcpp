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

#include <unistd.h>  // dup/dup2/pipe/read/close (the log observation)

#include <chrono>
#include <cstdlib>  // std::exit (the harness failure path)
#include <functional>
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

// Run `body` against a fresh IoObject with fd 2 swapped onto a pipe, pump
// one bounded pass (get_events flushes the queue before it waits), and hand
// back the captured stderr bytes. The observation mirrors what the exit
// tests pin through their dup'd shared stream — in-process and cheaper.
std::string captured_stderr_log(
    const std::function<void(fkcpp::io::IoObject &)> &body) {
  const int saved_stderr = ::dup(STDERR_FILENO);
  int pipe_fds[2];
  if (::pipe(pipe_fds) != 0) {
    std::cerr << "pipe setup failed\n";
    ::close(saved_stderr);
    std::exit(2);
  }
  ::dup2(pipe_fds[1], STDERR_FILENO);
  ::close(pipe_fds[1]);

  {
    fkcpp::io::IoObject io;
    body(io);
    // The flush happens at the pass start; the bounded timeout keeps the
    // read wait from blocking with nothing registered.
    io.set_timeout(std::chrono::milliseconds(50));
    auto events = io.get_events();
    (void)events;
  }

  ::dup2(saved_stderr, STDERR_FILENO);
  ::close(saved_stderr);
  char buffer[512];
  std::string captured;
  ssize_t bytes_read = 0;
  while ((bytes_read = ::read(pipe_fds[0], buffer, sizeof(buffer))) > 0) {
    captured.append(buffer, static_cast<std::size_t>(bytes_read));
  }
  ::close(pipe_fds[0]);
  return captured;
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
// original device state (public surface — enter/exit_raw_mode
// are private implementation details now).
void test_raw_mode_round_trip() {
  if (!fkcpp::term::is_tty()) {
    std::cout << "skip raw-mode round trip (stdin is not a TTY)\n";
    return;
  }

  // Baseline: a normal terminal has canonical mode and echo on.
  auto baseline =
      fkcpp::posix::terminal_attributes::get(fkcpp::posix::STDIN_FD);
  const bool was_canonical = baseline.use_canonical_mode();
  const bool was_echo = baseline.echo_characters();

  // initialize(io): size query + raw mode + setup escapes (direct io) +
  // resource registration. Throws on failure — the is_tty() gate above makes
  // that near-impossible, and a throw here should fail the test loudly.
  fkcpp::io::IoObject io;
  fkcpp::term::Terminal screen;  // declared after io: destroyed before it
  screen.initialize(io);

  auto raw = fkcpp::posix::terminal_attributes::get(fkcpp::posix::STDIN_FD);
  check(!raw.use_canonical_mode(), "raw mode: ICANON cleared on device");
  check(!raw.echo_characters(), "raw mode: ECHO cleared on device");
  check(raw.minimum_characters_for_canonical_read() == 1,
        "raw mode: VMIN is 1 on device");

  screen.finalize();

  auto restored =
      fkcpp::posix::terminal_attributes::get(fkcpp::posix::STDIN_FD);
  check(restored.use_canonical_mode() == was_canonical,
        "finalize restores canonical flag");
  check(restored.echo_characters() == was_echo, "finalize restores echo flag");
}

// ---------------------------------------------------------------------------
// Log levels (settled 2026-12-25: the level MEANINGS are application-
// specific — the library gates numerically and prints Funky's "[N] "
// prefix). Pins: the silent default, the gate, the single-arg level, the
// multi-line continuation alignment, and disable_logging.
void test_log_levels() {
  // Silent by default — Funky's proto threshold is 0 until the app enables
  // a level; without enable_logging nothing posts at all.
  check(captured_stderr_log([](fkcpp::io::IoObject &io) {
          io.log("SHOULD-NOT-APPEAR");
          io.log(5, "ALSO-NOTHING");
        }).empty(),
        "logging is silent until the app enables a level");

  // The gate (Funky: level <= log_level_of posts) + the prefix. Threshold 2:
  // levels 1 and 2 post, 3 stays silent; the single-argument form is level
  // 1 (Funky's signature default).
  const std::string gated = captured_stderr_log([](fkcpp::io::IoObject &io) {
    io.enable_logging(2);
    io.log(1, "ONE");
    io.log(2, "TWO");
    io.log(3, "THREE");
    io.log("DEFAULT-LEVEL-ONE");
  });
  check(gated.find("[1] ONE\n") != std::string::npos,
        "an enabled level posts with Funky's \"[N] \" prefix");
  check(gated.find("[2] TWO\n") != std::string::npos,
        "the threshold level itself posts (level <= log_level)");
  check(gated.find("THREE") == std::string::npos,
        "a level above the threshold posts nothing");
  check(gated.find("[1] DEFAULT-LEVEL-ONE\n") != std::string::npos,
        "the single-argument form is level 1 (Funky's default)");

  // Multi-line formatting: continuation lines align under the prefix —
  // "[12] " is five wide, so "b" carries five spaces (Funky's
  // spaces(length_of(prefix)) walk; split elements retain their newlines,
  // fkyrun-probed 2026-12-25).
  const std::string multiline =
      captured_stderr_log([](fkcpp::io::IoObject &io) {
        io.enable_logging(99);
        io.log(12, "a\nb");
      });
  check(multiline == "[12] a\n     b\n",
        "multi-line logs align continuation lines under the prefix");

  // A message that already ends with a newline keeps exactly one.
  const std::string single = captured_stderr_log([](fkcpp::io::IoObject &io) {
    io.enable_logging(1);
    io.log("done\n");
  });
  check(single == "[1] done\n", "a trailing newline is not doubled");

  // disable_logging returns to the silent default.
  check(captured_stderr_log([](fkcpp::io::IoObject &io) {
          io.enable_logging(3);
          io.disable_logging();
          io.log("AFTER-DISABLE");
        }).empty(),
        "disable_logging silences again");
}

}  // namespace

int main() {
  std::cout << "fkcpp::io tests\n";
  test_write_flush();
  test_log_levels();
  test_raw_mode_round_trip();

  if (failures == 0) {
    std::cout << "\nall io tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}