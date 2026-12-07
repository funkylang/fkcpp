#pragma once

#include <cstddef>
#include <cstdint>

#include <termios.h>   // termios type (device raw-mode state we own)

namespace fkcpp {

// The I/O object: owns a device's input and output streams and is the sole
// gateway for byte-level terminal I/O. It is passed explicitly (and moved)
// between components rather than accessed as a hidden global, keeping the
// data flow visible and single-threaded by design.
//
// Move-only: a file descriptor is an exclusive resource and must not be
// duplicated by copying. Transfer ownership with move semantics.

class IoObject {
 public:
  // Construct for the default terminal (stdin/stdout).
  IoObject();

  // Construct from explicit file descriptors (used in tests/offline mode).
  IoObject(int input_fd, int output_fd);

  // Destructor runs exit_raw_mode() via RAII so the terminal is always
  // restored, even on abnormal program-exit paths.
  ~IoObject();

  // Transfer ownership of the device to a new object.
  IoObject(IoObject&& other) noexcept;
  IoObject& operator=(IoObject&& other) noexcept;

  // An fd cannot be safely shared by copy.
  IoObject(const IoObject&) = delete;
  IoObject& operator=(const IoObject&) = delete;

  // Write raw bytes to the device output stream.
  void write_bytes(const uint8_t* data, std::size_t length) const;

  // Convenience overload for contiguous text buffers.
  void write_bytes(const char* text, std::size_t length) const {
    write_bytes(reinterpret_cast<const uint8_t*>(text), length);
  }

  // Write a NUL-terminated string to the device output stream.
  void write_text(const char* text) const;

  // Read input bytes from the device with a poll-based timeout.
  // Returns number of bytes read, or 0 on timeout.
  std::size_t read_bytes(
      uint8_t* buffer, std::size_t capacity, double timeout_seconds) const;

  // Query terminal geometry; falls back to COLUMNS/LINES then 80x24.
  void query_size(int& width_out, int& height_out) const;

  // Enter raw keyboard mode (saves current termios state). Returns true when
  // successful, false if the stream is not a TTY. Idempotent.
  bool enter_raw_mode();

  // Exit raw mode and restore saved terminal state. Idempotent; safe to call
  // multiple times (it mutates the active-flag, so it is non-const).
  void exit_raw_mode();

  // Whether the output stream is an interactive terminal.
  bool is_tty() const;

 private:
  int input_fd_;   // keyboard input (stdin)
  int output_fd_;  // screen output (stdout)

  struct termios original_termios_;
  bool owns_device_state_ = false;  // we set raw mode and must restore it
  bool raw_mode_active_ = false;
};

}  // namespace fkcpp
