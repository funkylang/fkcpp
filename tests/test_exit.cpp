//
//  Tests for the io exit protocol (design doc section 13, step 1.3):
//  attempt_exit inside get_events(). The child modes TERMINATE THE PROCESS
//  from inside get_events() (::exit via attempt_exit), so every scenario is
//  subprocess-isolated: this binary re-executes itself (via /proc/self/exe)
//  with a mode argument; the parent verifies exit codes and output ordering.
//
//  Modes (children — none of them return):
//    ordering  queued content + direct-write resource finalize → content must
//              land BEFORE teardown, exit code 3
//    idle      exit requested with empty queues → terminates inside the first
//              get_events(), exit code 0, no output
//    throwing  one resource's finalize throws → later resources still
//              finalize, termination still happens, exit code 7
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
// the shape of Terminal's teardown escapes (design doc section 13.2).
class direct_write_resource : public fkcpp::io::resource {
  public:
    std::string marker;

    explicit direct_write_resource(std::string marker_in)
      : marker(std::move(marker_in)) {}

    void finalize() override {
      try {
        fkcpp::posix::write(fkcpp::posix::stdout_fd, marker + "\n");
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

  for (;;) {  // the event loop is never left (section 13)
    auto events = io.get_events();   // terminates the process from inside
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

// ---------------------------------------------------------------------------
// Parent harness
// ---------------------------------------------------------------------------

struct child_result {
  int exit_status = -1;
  std::string output;
};

// Re-execute this binary with the mode argument; capture its stdout and wait.
child_result run_child_capture(const char *mode) {
  char exe_path[4096];
  ssize_t path_length = ::readlink("/proc/self/exe", exe_path,
                                   sizeof(exe_path) - 1);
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
    // Child: stdout → pipe, then exec this binary in the selected mode.
    ::dup2(out_pipe[1], STDOUT_FILENO);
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
  child_result idle = run_child_capture("idle");
  check(idle.exit_status == 0, "idle exit terminates with code 0");
  check(idle.output.empty(), "idle exit produces no output");

  // Throwing resource: reported, does not block later resources or termination.
  child_result thrown = run_child_capture("throwing");
  check(thrown.exit_status == 7,
        "throwing resource: termination still happens with the code (7)");
  check(thrown.output.find("SECOND-RESOURCE") != std::string::npos,
        "a throwing resource does not block later resources' finalization");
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