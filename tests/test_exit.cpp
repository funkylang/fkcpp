//
//  Tests for the io exit protocol:
//  attempt_exit inside get_events(). The child modes TERMINATE THE PROCESS
//  from inside get_events() (::exit via attempt_exit), so every scenario is
//  subprocess-isolated: this binary re-executes itself (via /proc/self/exe)
//  with a mode argument; the parent verifies exit codes and output ordering.
//
// Modes (children — none of them return):
//    ordering  queued content + direct-write resource finalize → content must
//              land BEFORE teardown, exit code 3
//    idle      exit requested with empty queues and NO logging enabled → the
//              silent default: nothing posts, exit code 0, empty stream
//    throwing  one resource's finalize throws (logging enabled) → later
//              resources still finalize, the ERROR report posts, termination
//              still happens, exit code 7
//    logorder  queued write + posted log + teardown + announcement share ONE
//              stream (stdout and stderr dup'd onto the same pipe — the
//              typical single-tty case): wire order must be content, log,
//              teardown, the prefixed announcement — a direct-write log would
//              jump the queue ahead of the content
//    earlyreturn  a posted log followed by plain return (the initialize-
//              failure shape in apps): ~IoObject's flush must deliver it
//
// Log levels gate every posted message (settled 2026-12-25: application-
// specific meanings; the threshold starts at 0 = silent). The modes that
// expect log bytes enable a level first — the app-opt-in shape — and the
// announcements carry Funky's "[N] " prefix like every logged message.
//

#include <fkcpp/io_object.hpp>
#include <fkcpp/posix.hpp>

#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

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
// Child modes
// ---------------------------------------------------------------------------

// A resource whose finalize() writes a marker DIRECTLY to stdout via posix —
// the shape of Terminal's teardown escapes.
class direct_write_resource : public fkcpp::io::resource {
 public:
  std::string marker;

  explicit direct_write_resource(std::string marker_in)
      : marker(std::move(marker_in)) {}

  void finalize() override {
    try {
      fkcpp::posix::write(fkcpp::posix::STDOUT_FD, marker + "\n");
    } catch (const fkcpp::posix::posix_error &) {
      // Best effort inside finalization.
    }
  }
};

// A resource whose finalize() throws — attempt_exit must report it and keep
// going (best effort per resource).
class throwing_resource : public fkcpp::io::resource {
 public:
  void finalize() override { throw std::runtime_error("finalize exploded"); }
};

int child_ordering() {
  fkcpp::io::IoObject io;
  direct_write_resource resource("TEARDOWN");
  io.register_resource(&resource);

  io.write("CONTENT\n");  // queued content — must be delivered first
  io.exit(3);             // request — returns immediately

  for (;;) {                        // the event loop is never left (section 13)
    auto events = io.get_events();  // terminates the process from inside
    (void)events;
  }
  return 1;  // unreachable when the protocol works
}

int child_idle() {
  fkcpp::io::IoObject io;
  io.exit(0);
  auto events = io.get_events();  // attempt_exit at the top: fires at once
  (void)events;
  return 1;  // unreachable when the protocol works
}

int child_throwing() {
  fkcpp::io::IoObject io;
  io.enable_logging(1);  // the ERROR report posts (app opt-in shape)
  throwing_resource first;
  direct_write_resource second("SECOND-RESOURCE");
  io.register_resource(&first);
  io.register_resource(&second);

  io.exit(7);
  for (;;) {
    auto events = io.get_events();
    (void)events;
  }
  return 1;  // unreachable when the protocol works
}

// Wire order on ONE shared stream: a queued write, a posted log message,
// direct-io teardown, and the exit announcement must arrive in that order.
// A direct-write log() would deliver its text at post time — ahead of the
// queued content (the screen-scrambling case when stdout and stderr are the
// same tty). The parent dup's both descriptors onto one pipe.
int child_log_ordering() {
  fkcpp::io::IoObject io;
  io.enable_logging(1);  // the level opt-in: logs post at threshold 1
  direct_write_resource resource("TEARDOWN");
  io.register_resource(&resource);

  io.write("CONTENT\n");  // queued — first on the wire
  io.log("LOGGED-LINE");  // posted — second, in post order
  io.exit(0);
  for (;;) {
    auto events = io.get_events();
    (void)events;
  }
  return 1;  // unreachable when the protocol works
}

// The app's initialize-failure shape: post a log, return from main without
// ever pumping. ~IoObject's flush is then the ONLY delivery — attempt_exit
// never runs on this path (no exit was requested, no get_events call).
int child_early_return() {
  fkcpp::io::IoObject io;
  io.enable_logging(1);
  io.log("EARLY-RETURN-LINE");
  return 0;
}

// ---------------------------------------------------------------------------
// Parent harness
// ---------------------------------------------------------------------------

struct child_result {
  int exit_status = -1;
  std::string output;
};

// Re-execute this binary with the mode argument; capture its output and
// wait. stdout AND stderr are dup'd onto ONE pipe — the typical single-tty
// case, where wire order between queued writes and log messages is exactly
// what a real terminal shows.
child_result run_child_capture(const char *mode) {
  char exe_path[4096];
  ssize_t path_length =
      ::readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
  if (path_length <= 0) {
    std::cerr << "readlink(/proc/self/exe) failed\n";
    std::exit(2);
  }
  exe_path[path_length] = '\0';

  int out_pipe[2];
  if (::pipe(out_pipe) != 0) {
    std::cerr << "pipe setup failed\n";
    std::exit(2);
  }

  pid_t pid = ::fork();
  if (pid < 0) {
    std::cerr << "fork failed\n";
    std::exit(2);
  }
  if (pid == 0) {
    // Child: stdout and stderr → one pipe, then exec this binary.
    ::dup2(out_pipe[1], STDOUT_FILENO);
    ::dup2(out_pipe[1], STDERR_FILENO);
    ::close(out_pipe[0]);
    ::close(out_pipe[1]);
    char *child_argv[] = {exe_path, const_cast<char *>(mode), nullptr};
    ::execv(exe_path, child_argv);
    std::exit(127);  // reached only when exec failed
  }

  ::close(out_pipe[1]);
  child_result result;
  char buffer[256];
  ssize_t bytes_read = 0;
  while ((bytes_read = ::read(out_pipe[0], buffer, sizeof(buffer))) > 0) {
    result.output.append(buffer, static_cast<size_t>(bytes_read));
  }
  ::close(out_pipe[0]);

  int status = 0;
  ::waitpid(pid, &status, 0);
  if (WIFEXITED(status)) {
    result.exit_status = WEXITSTATUS(status);
  }
  return result;
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

void test_exit_protocol() {
  // Ordering: queued content delivered BEFORE direct-io teardown.
  child_result ordering = run_child_capture("ordering");
  check(ordering.exit_status == 3,
        "child terminates with the requested exit code (3)");
  size_t content_position = ordering.output.find("CONTENT");
  size_t teardown_position = ordering.output.find("TEARDOWN");
  check(content_position != std::string::npos,
        "queued content delivered before termination");
  check(teardown_position != std::string::npos,
        "resource finalization ran (direct-write marker present)");
  check(content_position < teardown_position,
        "queued content lands BEFORE direct-io teardown");

  // Idle: exit with empty queues terminates inside the first get_events().
  // NO logging enabled here — the silent default (threshold 0, Funky's
  // proto state): nothing posts, so the shared stream carries nothing.
  child_result idle = run_child_capture("idle");
  check(idle.exit_status == 0, "idle exit terminates with code 0");
  check(idle.output.empty(),
        "idle exit posts nothing while logging is unenabled (silent "
        "default — the app opts in via enable_logging)");

  // Throwing resource: reported, does not block later resources or termination.
  child_result thrown = run_child_capture("throwing");
  check(thrown.exit_status == 7,
        "throwing resource: termination still happens with the code (7)");
  check(thrown.output.find("SECOND-RESOURCE") != std::string::npos,
        "a throwing resource does not block later resources' finalization");
  check(thrown.output.find("ERROR: resource finalize failed") !=
                std::string::npos &&
            thrown.output.find("finalize exploded") != std::string::npos,
        "the failing finalize is REPORTED (logging enabled — the house rule "
        "never swallows silently)");

  // Log ordering on ONE shared stream: queued content first, the posted log
  // in post order, direct-io teardown after the queues drained, and the
  // prefixed announcement last. A direct-write log would land ahead of
  // CONTENT. Announcements carry Funky's "[1] " level prefix like every
  // logged message (io_events.fky:555-557 announce through log io).
  child_result logged = run_child_capture("logorder");
  size_t content_at = logged.output.find("CONTENT");
  size_t log_at = logged.output.find("[1] LOGGED-LINE");
  size_t teardown_at = logged.output.find("TEARDOWN");
  size_t announcement_at = logged.output.find("[1] exiting");
  check(content_at != std::string::npos, "logorder: queued content present");
  check(log_at != std::string::npos,
        "logorder: posted log delivered with its level prefix");
  check(teardown_at != std::string::npos,
        "logorder: teardown ran (direct-write marker present)");
  check(announcement_at != std::string::npos,
        "logorder: prefixed announcement delivered despite ::exit not "
        "unwinding");
  check(content_at < log_at && log_at < teardown_at &&
            teardown_at < announcement_at,
        "logorder: wire order is content, log, teardown, announcement");

  // Early return: a posted log with no pump — ~IoObject must deliver it.
  child_result early = run_child_capture("earlyreturn");
  check(early.exit_status == 0, "earlyreturn exits with code 0");
  check(early.output.find("[1] EARLY-RETURN-LINE") != std::string::npos,
        "earlyreturn: the destructor's flush delivers the posted log");
}

}  // namespace

int main(int argc, char **argv) {
  if (argc > 1) {
    const std::string mode = argv[1];
    if (mode == "ordering") {
      return child_ordering();
    }
    if (mode == "idle") {
      return child_idle();
    }
    if (mode == "throwing") {
      return child_throwing();
    }
    if (mode == "logorder") {
      return child_log_ordering();
    }
    if (mode == "earlyreturn") {
      return child_early_return();
    }
    std::cerr << "unknown mode: " << mode << "\n";
    return 2;
  }

  std::cout << "fkcpp::io exit-protocol tests\n";
  test_exit_protocol();

  if (failures == 0) {
    std::cout << "\nall exit-protocol tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}