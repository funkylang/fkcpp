//
//  Tests for fkcpp::posix — semantic POSIX wrapper.
//
//  Runnable standalone; uses pipes for I/O so it works in any environment.
//  Terminal-specific tests skip gracefully when not a TTY.
//

#include <fkcpp/posix.hpp>

#include <cmath>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

#include <iostream>

using fkcpp::posix::file_descriptor;
using fkcpp::posix::pselect_result;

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
void test_file_descriptor() {
  file_descriptor fd(3);
  check(fd.raw() == 3, "file_descriptor stores raw value");
  check(fd.valid(), "valid descriptor reports valid");

  file_descriptor other(3);
  file_descriptor different(4);
  check(fd == other, "equal fds compare equal");
  check(fd != different, "different fds compare unequal");

  check(!fkcpp::posix::INVALID_FD.valid(), "INVALID_FD is not valid");
  check(fkcpp::posix::STDIN_FD.raw() == 0, "STDIN_FD is fd 0");
  check(fkcpp::posix::STDOUT_FD.raw() == 1, "STDOUT_FD is fd 1");
  check(fkcpp::posix::STDERR_FD.raw() == 2, "STDERR_FD is fd 2");
}

// ---------------------------------------------------------------------------
void test_posix_error() {
  file_descriptor bad(-5);
  bool threw = false;
  int code = 0;
  try {
    fkcpp::posix::close(bad);
  } catch (const fkcpp::posix::posix_error &e) {
    threw = true;
    code = e.error_code();
  }
  check(threw, "close on bad fd throws posix_error");
  check(code == EBADF || code != 0, "thrown error carries a non-zero errno");
}

// ---------------------------------------------------------------------------
void test_write_read_pipe() {
  int pipe_fd[2];
  if (::pipe(pipe_fd) != 0) {
    check(false, "create pipe (test setup)");
    return;
  }

  file_descriptor read_end(pipe_fd[0]);
  file_descriptor write_end(pipe_fd[1]);

  const char *message = "hello fkcpp";
  std::size_t written =
      fkcpp::posix::write(write_end, message, std::strlen(message));
  check(written == std::strlen(message), "write returns byte count");

  char buf[32];
  std::size_t read_bytes = fkcpp::posix::read(read_end, buf, sizeof(buf));
  check(read_bytes == std::strlen(message), "read returns expected bytes");
  check(std::memcmp(buf, message, read_bytes) == 0,
        "data matches what was written");

  fkcpp::posix::close(read_end);
  fkcpp::posix::close(write_end);
}

// ---------------------------------------------------------------------------
void test_string_write_overload() {
  int pipe_fd[2];
  if (::pipe(pipe_fd) != 0) {
    check(false, "create pipe (test setup)");
    return;
  }
  file_descriptor read_end(pipe_fd[0]);
  file_descriptor write_end(pipe_fd[1]);

  std::string text = "via string overload";
  std::size_t written = fkcpp::posix::write(write_end, text);
  check(written == text.size(), "string overload writes full length");

  char buf[64];
  fkcpp::posix::read(read_end, buf, sizeof(buf));

  fkcpp::posix::close(read_end);
  fkcpp::posix::close(write_end);
}

// ---------------------------------------------------------------------------
void test_pselect_readiness() {
  int pipe_fd[2];
  if (::pipe(pipe_fd) != 0) {
    check(false, "create pipe (test setup)");
    return;
  }
  file_descriptor read_end(pipe_fd[0]);
  file_descriptor write_end(pipe_fd[1]);

  fkcpp::posix::write(write_end, "x", 1);  // ensure data available

  pselect_result result = fkcpp::posix::pselect({read_end}, {}, -1.0);

  bool found_readable = false;
  for (const auto &fd : result.readable) {
    if (fd == read_end) {
      found_readable = true;
    }
  }
  check(found_readable, "pselect reports readable descriptor");
  check(result.signaled == 0, "no spurious signal on ready read");

  char c;
  fkcpp::posix::read(read_end, &c, 1);
  fkcpp::posix::close(read_end);
  fkcpp::posix::close(write_end);
}

// ---------------------------------------------------------------------------
// Accessor logic on a local (device-free) attributes object: works in any
// environment since the accessors operate on in-memory state.
void test_terminal_attribute_accessors() {
  fkcpp::posix::terminal_attributes attrs{};

  check(!attrs.use_canonical_mode(), "fresh attributes: ICANON clear");
  check(!attrs.echo_characters(), "fresh attributes: ECHO clear");
  check(!attrs.map_cr_to_lf_on_input(), "fresh attributes: ICRNL clear");
  check(!attrs.enable_xon_xoff_for_output(), "fresh attributes: IXON clear");

  attrs.use_canonical_mode(true);
  check(attrs.use_canonical_mode(), "use_canonical_mode(true) sets ICANON");
  attrs.echo_characters(true);
  check(attrs.echo_characters(), "echo_characters(true) sets ECHO");
  attrs.map_cr_to_lf_on_input(true);
  check(attrs.map_cr_to_lf_on_input(),
        "map_cr_to_lf_on_input(true) sets ICRNL");
  attrs.enable_xon_xoff_for_output(true);
  check(attrs.enable_xon_xoff_for_output(),
        "enable_xon_xoff_for_output(true) sets IXON");

  // Flags are independent
  check(attrs.use_canonical_mode() && attrs.echo_characters(),
        "setting one flag leaves others intact");

  attrs.minimum_characters_for_canonical_read(2);
  check(attrs.minimum_characters_for_canonical_read() == 2,
        "VMIN set/get round-trips");
  attrs.timeout_for_reads(1.5);
  check(std::abs(attrs.timeout_for_reads() - 1.5) < 0.05,
        "VTIME set/get round-trips in seconds");

  // Independent of the canonical/echo flags: mutating VMIN does not touch lflag
  check(attrs.use_canonical_mode(), "VMIN change left ICANON intact");
}

// ---------------------------------------------------------------------------
void test_terminal_attributes() {
  // Only meaningful on a TTY; skip gracefully otherwise.
  if (::isatty(0) == 0) {
    std::cout << "skip terminal device round-trip (stdin is not a TTY)\n";
    return;
  }
  auto attrs = fkcpp::posix::terminal_attributes::get(fkcpp::posix::STDIN_FD);
  bool threw = false;
  try {
    attrs.set(fkcpp::posix::STDIN_FD);
  } catch (const fkcpp::posix::posix_error &) {
    threw = true;
  }
  check(!threw, "terminal_attributes get/set round-trips on tty");
}

// ---------------------------------------------------------------------------
void test_terminal_size() {
  if (::isatty(0) == 0) {
    std::cout << "skip terminal size (stdin is not a TTY)\n";
    return;
  }
  int w = 0;
  int h = 0;
  bool threw = false;
  try {
    fkcpp::posix::get_terminal_size(fkcpp::posix::STDIN_FD, &w, &h);
  } catch (const fkcpp::posix::posix_error &) {
    threw = true;
  }
  check(!threw && w > 0 && h > 0, "terminal size queries positive dimensions");
}

// ---------------------------------------------------------------------------
void test_seek_fsync_umask() {
  const std::string path = "/tmp/fkcpp_test_posix_seek.txt";
  const auto write_fd =
      fkcpp::posix::open(path, fkcpp::posix::open_option::WRITE_ONLY |
                                   fkcpp::posix::open_option::CREATE |
                                   fkcpp::posix::open_option::TRUNCATE);
  const std::size_t written = fkcpp::posix::write(write_fd, "0123456789", 10);
  check(written == 10, "fixture file written");

  bool fsync_ok = true;
  try {
    fkcpp::posix::fsync(write_fd);
  } catch (const fkcpp::posix::posix_error &) {
    fsync_ok = false;
  }
  check(fsync_ok, "fsync succeeds on a valid descriptor");
  fkcpp::posix::close(write_fd);

  const auto read_fd =
      fkcpp::posix::open(path, fkcpp::posix::open_option::READ_ONLY);
  check(fkcpp::posix::lseek(read_fd, 4, fkcpp::posix::seek_origin::SET) == 4,
        "lseek SEEK_SET returns the new offset");
  char character = '?';
  const std::size_t read_count = fkcpp::posix::read(read_fd, &character, 1);
  check(read_count == 1 && character == '4',
        "reads start at the sought offset");
  check(
      fkcpp::posix::lseek(read_fd, 2, fkcpp::posix::seek_origin::CURRENT) == 7,
      "lseek SEEK_CUR advances from the current offset");
  check(fkcpp::posix::lseek(read_fd, -1, fkcpp::posix::seek_origin::END) == 9,
        "lseek SEEK_END measures from the end");
  fkcpp::posix::close(read_fd);

  bool threw_with_bad_fd = false;
  try {
    fkcpp::posix::lseek(file_descriptor(-1), 0, fkcpp::posix::seek_origin::SET);
  } catch (const fkcpp::posix::posix_error &e) {
    threw_with_bad_fd = e.error_code() == EBADF;
  }
  check(threw_with_bad_fd, "lseek on an invalid descriptor throws EBADF");

  // umask: setting returns the previous mask; restore it right away —
  // process-global state must not leak into other tests.
  const unsigned int previous_mask = fkcpp::posix::umask(0022);
  const unsigned int restored_mask = fkcpp::posix::umask(previous_mask);
  check(restored_mask == 0022, "umask returns the previous mask");

  std::remove(path.c_str());
}

// ---------------------------------------------------------------------------

}  // namespace

int main() {
  std::cout << "fkcpp::posix tests\n";
  test_file_descriptor();
  test_posix_error();
  test_write_read_pipe();
  test_string_write_overload();
  test_pselect_readiness();
  test_terminal_attribute_accessors();
  test_terminal_attributes();
  test_terminal_size();
  test_seek_fsync_umask();

  if (failures == 0) {
    std::cout << "\nall posix tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}
