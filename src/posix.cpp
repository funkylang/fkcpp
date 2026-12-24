//
//  fkcpp::posix — implementation. Raw POSIX calls live here only.
//

#include <fkcpp/posix.hpp>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/stat.h>  // mode_t (open modes, umask)
#include <termios.h>
#include <unistd.h>

namespace fkcpp {

namespace posix {

namespace {

// Throw a posix_error carrying errno and a human-readable message.
[[noreturn]] void throw_errno(const char *what) {
  int err = errno;
  throw posix_error(what, err);
}

}  // namespace

// =============================================================================
// posix_error
// =============================================================================

posix_error::posix_error(const std::string &message, int errnum)
    : std::runtime_error(message + ": " + std::strerror(errnum)),
      errnum(errnum) {}

int posix_error::error_code() const { return errnum; }

// =============================================================================
// terminal_attributes
// =============================================================================

terminal_attributes terminal_attributes::get(const file_descriptor &fd_in) {
  terminal_attributes result{};
  if (::tcgetattr(fd_in.raw(), &result.terms) != 0) {
    throw_errno("tcgetattr");
  }
  return result;
}

void terminal_attributes::set(const file_descriptor &fd_in) const {
  if (::tcsetattr(fd_in.raw(), TCSANOW, &terms) != 0) {
    throw_errno("tcsetattr");
  }
}

bool terminal_attributes::use_canonical_mode() const {
  return (terms.c_lflag & ICANON) != 0;
}

void terminal_attributes::use_canonical_mode(bool enabled) {
  if (enabled) {
    terms.c_lflag |= ICANON;
  } else {
    terms.c_lflag &= ~static_cast<tcflag_t>(ICANON);
  }
}

bool terminal_attributes::echo_characters() const {
  return (terms.c_lflag & ECHO) != 0;
}

void terminal_attributes::echo_characters(bool enabled) {
  if (enabled) {
    terms.c_lflag |= ECHO;
  } else {
    terms.c_lflag &= ~static_cast<tcflag_t>(ECHO);
  }
}

bool terminal_attributes::map_cr_to_lf_on_input() const {
  return (terms.c_iflag & ICRNL) != 0;
}

void terminal_attributes::map_cr_to_lf_on_input(bool enabled) {
  if (enabled) {
    terms.c_iflag |= ICRNL;
  } else {
    terms.c_iflag &= ~static_cast<tcflag_t>(ICRNL);
  }
}

bool terminal_attributes::enable_xon_xoff_for_output() const {
  return (terms.c_iflag & IXON) != 0;
}

void terminal_attributes::enable_xon_xoff_for_output(bool enabled) {
  if (enabled) {
    terms.c_iflag |= IXON;
  } else {
    terms.c_iflag &= ~static_cast<tcflag_t>(IXON);
  }
}

int terminal_attributes::minimum_characters_for_canonical_read() const {
  return static_cast<int>(terms.c_cc[VMIN]);
}

void terminal_attributes::minimum_characters_for_canonical_read(int count) {
  terms.c_cc[VMIN] = static_cast<cc_t>(count);
}

double terminal_attributes::timeout_for_reads() const {
  return static_cast<double>(terms.c_cc[VTIME]) / 10.0;
}

void terminal_attributes::timeout_for_reads(double seconds) {
  terms.c_cc[VTIME] = static_cast<cc_t>(seconds * 10.0 + 0.5);
}

// =============================================================================
// I/O functions
// =============================================================================

std::size_t read(const file_descriptor &fd_in, char *buf, std::size_t length) {
  for (;;) {
    ssize_t result = ::read(fd_in.raw(), buf, length);
    if (result >= 0) {
      return static_cast<std::size_t>(result);
    }
    if (errno != EINTR) {
      throw_errno("read");
    }
    // EINTR: a signal interrupted the read; retry.
  }
}

std::size_t write(const file_descriptor &fd_in, const char *data,
                  std::size_t length) {
  std::size_t total = 0;
  while (total < length) {
    ssize_t result = ::write(fd_in.raw(), data + total, length - total);
    if (result < 0) {
      if (errno == EINTR) {
        continue;  // interrupted; retry remaining bytes
      }
      throw_errno("write");
    }
    total += static_cast<std::size_t>(result);
  }
  return total;
}

std::size_t write(const file_descriptor &fd_in, const std::string &data) {
  if (data.empty()) {
    return 0;
  }
  return write(fd_in, data.data(), data.size());
}

void close(const file_descriptor &fd_in) {
  if (::close(fd_in.raw()) != 0) {
    throw_errno("close");
  }
}

file_descriptor open(const std::string &path, open_option options, int mode) {
  const int bits = static_cast<int>(options);
  int translated = 0;
  if ((bits & static_cast<int>(open_option::WRITE_ONLY)) != 0) {
    translated |= O_WRONLY;
  } else {
    // read_only, or no access bit: default to O_RDONLY (POSIX convention).
    translated |= O_RDONLY;
  }
  if ((bits & static_cast<int>(open_option::CREATE)) != 0) {
    translated |= O_CREAT;
  }
  if ((bits & static_cast<int>(open_option::TRUNCATE)) != 0) {
    translated |= O_TRUNC;
  }

  const int fd = ::open(path.c_str(), translated, static_cast<mode_t>(mode));
  if (fd < 0) {
    throw_errno("open");
  }
  return file_descriptor(fd);
}

file_descriptor dup2(file_descriptor old_fd, file_descriptor new_fd) {
  int result = ::dup2(old_fd.raw(), new_fd.raw());
  if (result < 0) {
    throw_errno("dup2");
  }
  return file_descriptor(result);
}

std::int64_t lseek(const file_descriptor &fd_in, std::int64_t offset,
                   seek_origin origin) {
  int whence = SEEK_SET;  // all enumerators are covered below; the initial
                          // value keeps -Wmaybe-uninitialized quiet
  switch (origin) {
    case seek_origin::SET:
      whence = SEEK_SET;
      break;
    case seek_origin::CURRENT:
      whence = SEEK_CUR;
      break;
    case seek_origin::END:
      whence = SEEK_END;
      break;
  }
  const off_t result = ::lseek(fd_in.raw(), static_cast<off_t>(offset), whence);
  if (result == static_cast<off_t>(-1)) {
    throw_errno("lseek");
  }
  return static_cast<std::int64_t>(result);
}

void fsync(const file_descriptor &fd_in) {
  if (::fsync(fd_in.raw()) != 0) {
    throw_errno("fsync");
  }
}

unsigned int umask(unsigned int new_mask) {
  // POSIX: umask always SETS the mask and returns the old one — there is
  // no query-only form; the header documents this for callers.
  return static_cast<unsigned int>(::umask(static_cast<mode_t>(new_mask)));
}

// =============================================================================
// Waiting
// =============================================================================

// pselect() wrapper. Returns readiness sets, or reports an interrupt via
// result.signaled (non-zero) when a caught signal fires during the wait. The
// caller is responsible for installing any signal handlers (e.g. for SIGWINCH);
// this function only faithfully surfaces EINTR without losing data.
pselect_result pselect(const std::vector<file_descriptor> &read_fds,
                       const std::vector<file_descriptor> &write_fds,
                       double timeout) {
  fd_set read_set;
  fd_set write_set;
  FD_ZERO(&read_set);
  FD_ZERO(&write_set);

  int max_fd = -1;
  for (const auto &fd : read_fds) {
    FD_SET(fd.raw(), &read_set);
    if (fd.raw() > max_fd) {
      max_fd = fd.raw();
    }
  }
  for (const auto &fd : write_fds) {
    FD_SET(fd.raw(), &write_set);
    if (fd.raw() > max_fd) {
      max_fd = fd.raw();
    }
  }

  struct timespec timeout_spec;
  bool have_timeout = (timeout >= 0.0);
  if (have_timeout) {
    timeout_spec.tv_sec = static_cast<long>(timeout);
    double remainder = timeout - static_cast<double>(timeout_spec.tv_sec);
    timeout_spec.tv_nsec = static_cast<long>(remainder * 1e9);
  }

  int rc;
  for (;;) {
    const timespec *ts_ptr = have_timeout ? &timeout_spec : nullptr;
    rc = ::pselect(max_fd + 1, &read_set, &write_set, nullptr, ts_ptr, nullptr);
    if (rc >= 0) {
      break;  // success or timeout — done
    }
    if (errno == EINTR) {
      break;  // interrupted by a caught signal — report it below
    }
    throw_errno("pselect");
  }

  pselect_result result;
  // Non-zero sentinel: the caller installed handlers and one fired (EINTR).
  // We do not claim a specific signal number, to avoid misattribution.
  int sig = (rc < 0) ? 1 : 0;

  for (const auto &fd : read_fds) {
    if (FD_ISSET(fd.raw(), &read_set)) {
      result.readable.push_back(fd);
    }
  }
  for (const auto &fd : write_fds) {
    if (FD_ISSET(fd.raw(), &write_set)) {
      result.writable.push_back(fd);
    }
  }
  result.signaled = sig;

  return result;
}

// =============================================================================
// Terminal control
// =============================================================================

void get_terminal_size(const file_descriptor &fd_in, int *width, int *height) {
  struct winsize ws;
  if (::ioctl(fd_in.raw(), TIOCGWINSZ, &ws) != 0) {
    throw_errno("ioctl (TIOCGWINSZ)");
  }
  *width = static_cast<int>(ws.ws_col);
  *height = static_cast<int>(ws.ws_row);
}

bool is_terminal(const file_descriptor &fd_in) {
  return ::isatty(fd_in.raw()) == 1;
}

}  // namespace posix

}  // namespace fkcpp
