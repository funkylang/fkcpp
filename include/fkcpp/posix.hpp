#pragma once

//
//  fkcpp::posix — semantic wrapper over raw POSIX.
//
//  The base layer for all fkcpp I/O. Application and io-object code never
//  touches raw POSIX integers or structs directly — only through this
//  namespace. Raw C types are confined to posix.cpp.
//

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include <termios.h>  // termios: device raw-mode state terminal_attributes owns
#include <unistd.h>   // STDIN_FILENO & friends for the named constants below

namespace fkcpp {

namespace posix {

// =============================================================================
// Error handling
// =============================================================================

// Thrown on real POSIX errors (permissions, ENOENT, etc.) with the errno.
class posix_error : public std::runtime_error {
 public:
  posix_error(const std::string &message, int errnum);

  int error_code() const;

 private:
  int errnum;
};

// =============================================================================
// Semantic types
// =============================================================================

// Wraps a POSIX file descriptor so the API is self-documenting and type-safe.
class file_descriptor {
 public:
  // Default: an invalid descriptor (-1). Lets descriptors appear in
  // structures (e.g. events) that are default-constructed.
  constexpr file_descriptor() : fd(-1) {}
  constexpr explicit file_descriptor(int fd_in) : fd(fd_in) {}

  bool valid() const { return fd >= 0; }
  bool operator==(const file_descriptor &other) const { return fd == other.fd; }
  bool operator!=(const file_descriptor &other) const { return fd != other.fd; }

  // Raw fd — for use inside this layer / C interop. Not for app code.
  int raw() const { return fd; }

 private:
  int fd;
};

// Named constants (typed, not naked ints).
inline constexpr file_descriptor STDIN_FD(STDIN_FILENO);
inline constexpr file_descriptor STDOUT_FD(STDOUT_FILENO);
inline constexpr file_descriptor STDERR_FD(STDERR_FILENO);
inline constexpr file_descriptor INVALID_FD(-1);

// =============================================================================
// Hash support (for use as unordered_map/set keys)
// =============================================================================

// NOTE: hash specialization is defined below after namespace closes

// Wraps a POSIX termios struct for terminal attribute handling (RAII).
class terminal_attributes {
 public:
  // Query current attributes from fd. Throws posix_error on failure.
  static terminal_attributes get(const file_descriptor &fd);

  // Apply these attributes to fd. Throws posix_error on failure.
  void set(const file_descriptor &fd) const;

  // Flag accessors, modeled on Funky's termio.template (getters query the
  // state, setters modify this object). The raw termios stays hidden;
  // callers express intent in terminal concepts instead of bit masks.

  // ICANON in c_lflag: line-buffered (canonical) input mode.
  bool use_canonical_mode() const;
  void use_canonical_mode(bool enabled);

  // ECHO in c_lflag: echo typed characters back to the reader.
  bool echo_characters() const;
  void echo_characters(bool enabled);

  // ICRNL in c_iflag: translate CR to LF on input.
  bool map_cr_to_lf_on_input() const;
  void map_cr_to_lf_on_input(bool enabled);

  // IXON in c_iflag: XON/XOFF output flow control.
  bool enable_xon_xoff_for_output() const;
  void enable_xon_xoff_for_output(bool enabled);

  // VMIN in c_cc: minimum characters for a canonical read to return.
  int minimum_characters_for_canonical_read() const;
  void minimum_characters_for_canonical_read(int count);

  // VTIME in c_cc as decimal seconds (stored as tenths of a second).
  double timeout_for_reads() const;
  void timeout_for_reads(double seconds);

 private:
  struct termios terms;
};

// =============================================================================
// I/O functions
// =============================================================================

// Read up to length bytes from fd into buf. Returns bytes read, or throws on
// real error. Returns 0 on EOF. EINTR is retried internally (handled smartly).
std::size_t read(const file_descriptor &fd, char *buf, std::size_t length);

// Write data to fd. Returns bytes written. Throws on real error. Partial
// writes and EINTR are handled internally.
std::size_t write(const file_descriptor &fd, const char *data,
                  std::size_t length);

// Convenience overload writing a string (no NUL).
std::size_t write(const file_descriptor &fd, const std::string &data);

// Close fd. Throws on real error.
void close(const file_descriptor &fd);

// Open options for open(). Combine with |.
enum class open_option : int {
  READ_ONLY = 1 << 0,   // read access (also the default)
  WRITE_ONLY = 1 << 1,  // write access
  CREATE = 1 << 2,      // create if missing (with write access)
  TRUNCATE = 1 << 3,    // truncate to zero length on open
};

inline constexpr open_option operator|(open_option a, open_option b) {
  return static_cast<open_option>(static_cast<int>(a) | static_cast<int>(b));
}
inline constexpr open_option operator&(open_option a, open_option b) {
  return static_cast<open_option>(static_cast<int>(a) & static_cast<int>(b));
}

// Open a file. Throws posix_error on failure (e.g. file not found).
file_descriptor open(const std::string &path, open_option options,
                     int mode = 0644);

// Duplicate old_fd to new_fd. Throws on real error.
file_descriptor dup2(file_descriptor old_fd, file_descriptor new_fd);

// Seek origins for lseek (the semantic forms of SEEK_SET/SEEK_CUR/SEEK_END).
enum class seek_origin { SET, CURRENT, END };

// Move the file offset of fd and return the NEW offset from the start of
// the file. Throws posix_error on failure (Funky's std::lseek).
std::int64_t lseek(const file_descriptor &fd, std::int64_t offset,
                   seek_origin origin);

// Flush a file's in-core state to stable storage (Funky's std::fsync).
// Throws posix_error on failure. save_file_atomic already relies on this
// internally; it is exposed here for apps managing their own descriptors.
void fsync(const file_descriptor &fd);

// Set the process's file-mode creation mask and return the PREVIOUS mask.
// Process-global state: POSIX umask has no query-only form (setting IS the
// call), so use it once at startup, before creating files. Funky's
// std::umask counterpart.
unsigned int umask(unsigned int new_mask);

// =============================================================================
// Waiting (portable: pselect-based, no epoll/kqueue)
// =============================================================================

struct pselect_result {
  std::vector<file_descriptor> readable;
  std::vector<file_descriptor> writable;
  // 0 if no signal interrupted the wait; a non-zero sentinel (not a real
  // signal number) when a caught signal fired during the wait — pselect's
  // EINTR does not identify which signal it was. Test with != 0 only.
  int signaled;
};

// Wait for I/O readiness on read_fds/write_fds, or timeout (seconds; <0 =
// block). If a signal interrupts, signaled is set and no throw occurs; the
// caller decides how to react. Throws only on real errors.
pselect_result pselect(const std::vector<file_descriptor> &read_fds,
                       const std::vector<file_descriptor> &write_fds,
                       double timeout);

// =============================================================================
// Terminal control
// =============================================================================

// Query terminal size in characters (TIOCGWINSZ). Throws on failure.
void get_terminal_size(const file_descriptor &fd, int *width, int *height);

// Is fd connected to a terminal?
bool is_terminal(const file_descriptor &fd);

}  // namespace posix
}  // namespace fkcpp

// =============================================================================
// Hash support (for use as unordered_map/set keys)
// =============================================================================

namespace std {
template <>
struct hash<fkcpp::posix::file_descriptor> {
  size_t operator()(const fkcpp::posix::file_descriptor &fd) const {
    return std::hash<int>()(fd.raw());
  }
};
}  // namespace std
