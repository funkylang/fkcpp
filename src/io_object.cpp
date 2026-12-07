#include <fkcpp/io_object.hpp>

#include <cerrno>
#include <cstddef>
#include <cstdlib>      // getenv, atoi
#include <cstring>
#include <sys/ioctl.h>  // ioctl, TIOCGWINSZ, winsize
#include <sys/select.h>
#include <unistd.h>

namespace fkcpp {

IoObject::~IoObject() {
  exit_raw_mode();   // RAII: always restore terminal state on destruction
}

IoObject::IoObject() : IoObject(STDIN_FILENO, STDOUT_FILENO) {}

IoObject::IoObject(int input_fd, int output_fd)
    : input_fd_(input_fd), output_fd_(output_fd) {
  std::memset(&original_termios_, 0, sizeof(original_termios_));
}

IoObject::IoObject(IoObject&& other) noexcept
    : input_fd_(other.input_fd_),
      output_fd_(other.output_fd_),
      original_termios_(other.original_termios_),
      owns_device_state_(other.owns_device_state_),
      raw_mode_active_(other.raw_mode_active_) {
  other.input_fd_ = -1;
  other.output_fd_ = -1;
  other.owns_device_state_ = false;
  other.raw_mode_active_ = false;
}

IoObject& IoObject::operator=(IoObject&& other) noexcept {
  if (this != &other) {
    exit_raw_mode();   // restore our old state before abandoning it
    input_fd_ = other.input_fd_;
    output_fd_ = other.output_fd_;
    original_termios_ = other.original_termios_;
    owns_device_state_ = other.owns_device_state_;
    raw_mode_active_ = other.raw_mode_active_;

    other.input_fd_ = -1;
    other.output_fd_ = -1;
    other.owns_device_state_ = false;
    other.raw_mode_active_ = false;
  }
  return *this;
}

void IoObject::write_bytes(const uint8_t* data, std::size_t length) const {
  // Loop for partial writes and EINTR (a signal interrupted the syscall).
  std::size_t written = 0;
  while (written < length) {
    ssize_t result =
        ::write(output_fd_, data + written, length - written);
    if (result < 0 && errno == EINTR) {
      continue;
    }
    if (result < 0) {
      // Write failure on the device stream is fatal for a TUI; report and stop.
      return;
    }
    written += static_cast<std::size_t>(result);
  }
}

void IoObject::write_text(const char* text) const {
  write_bytes(text, std::strlen(text));
}

std::size_t IoObject::read_bytes(
    uint8_t* buffer, std::size_t capacity, double timeout_seconds) const {
  fd_set read_fds;
  FD_ZERO(&read_fds);
  FD_SET(input_fd_, &read_fds);

  timeval timeout;
  timeout.tv_sec = static_cast<time_t>(timeout_seconds);
  timeout.tv_usec =
      static_cast<suseconds_t>((timeout_seconds - timeout.tv_sec) * 1000000);

  int poll_result = ::select(input_fd_ + 1, &read_fds, nullptr, nullptr,
                             &timeout);
  if (poll_result <= 0) {
    return 0;   // timeout or error: no data available
  }

  ssize_t bytes_read = ::read(input_fd_, buffer, capacity);
  return bytes_read > 0 ? static_cast<std::size_t>(bytes_read) : 0;
}

void IoObject::query_size(int& width_out, int& height_out) const {
  winsize window {};
  if (::ioctl(output_fd_, TIOCGWINSZ, &window) == 0 &&
      window.ws_col > 0 && window.ws_row > 0) {
    width_out = static_cast<int>(window.ws_col);
    height_out = static_cast<int>(window.ws_row);
    return;
  }

  // Environment fallback (COLUMNS/LINES), then 80x24.
  const char* env_columns = ::getenv("COLUMNS");
  const char* env_lines = ::getenv("LINES");
  width_out = 80;
  height_out = 24;
  if (env_columns && env_lines) {
    int parsed_width = std::atoi(env_columns);
    int parsed_height = std::atoi(env_lines);
    if (parsed_width > 0 && parsed_height > 0) {
      width_out = parsed_width;
      height_out = parsed_height;
    }
  }
}

bool IoObject::enter_raw_mode() {
  if (!is_tty()) {
    return false;
  }

  struct termios current {};
  if (::tcgetattr(input_fd_, &current) != 0) {
    return false;
  }

  // Save the original so we can restore it on exit.
  if (!owns_device_state_) {
    original_termios_ = current;
    owns_device_state_ = true;
  }

  // Raw mode: no CR->LF translation, no echo, read with VMIN=1 byte and no
  // timeout (VTIME=0). ISIG left as-is so Ctrl-C still signals unless the app
  // wants it as data.
  struct termios raw = current;
  raw.c_iflag &= ~static_cast<tcflag_t>(ICRNL);
  raw.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO);
  raw.c_cc[VMIN] = 1;
  raw.c_cc[VTIME] = 0;

  if (::tcsetattr(input_fd_, TCSADRAIN, &raw) != 0) {
    return false;
  }

  raw_mode_active_ = true;
  return true;
}

void IoObject::exit_raw_mode() {
  if (!owns_device_state_) {
    return;
  }

  // Restore the full original termios state so the shell resumes cleanly.
  ::tcsetattr(input_fd_, TCSADRAIN, &original_termios_);
  raw_mode_active_ = false;
}

bool IoObject::is_tty() const {
  return ::isatty(output_fd_) == 1;
}

}  // namespace fkcpp
