#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <termios.h>   // termios type (device raw-mode state we own)

namespace fkcpp::io {

// Event types returned by get_events()
enum class EventType {
  READ,           // Data available for reading
  WRITE_COMPLETED, // Write operation finished
  WRITE_FAILED,    // Write error occurred
  SIGNAL,          // System signal received
  WINDOW_RESIZED   // Terminal window size changed
};

// An I/O event
struct Event {
  EventType type;
  int fd;                 // File descriptor (for read/write events)
  std::string data;       // Read data or error info
};

// Internal I/O object - NOT exposed to application code
class IoObject {
 public:
  IoObject();
  ~IoObject();
  
  // Non-copyable
  IoObject(const IoObject&) = delete;
  IoObject& operator=(const IoObject&) = delete;
  
  // Write operations (queue data)
  void queue_write(int fd, const std::string& data);
  
  // Read registration
  void start_reading(int fd);
  void stop_reading(int fd);
  
  // Execute I/O and return events
  std::vector<Event> get_events(double timeout = -1.0);
  
  // Terminal controls
  bool enter_raw_mode();
  void exit_raw_mode();
  void query_size(int& width_out, int& height_out) const;
  
  // Utilities
  bool is_tty() const;
  void log(const std::string& message);

 private:
  int input_fd_;
  int output_fd_;
  
  struct termios original_termios_;
  bool owns_device_state_ = false;
  bool raw_mode_active_ = false;
  
  // Pending write operations per file descriptor
  std::vector<std::pair<int, std::string>> write_queue_;
  
  // File descriptors we're reading from
  std::vector<int> read_fds_;
};

// Global singleton instance (private to this namespace)
extern IoObject io_instance;

// ============================================================================
// Public API functions
// ============================================================================

// Write to standard output (STDOUT_FILENO)
void write(const std::string& data);

// Write to specific file descriptor
void write(int fd, const std::string& data);

// Get pending I/O events (executes queued operations)
std::vector<Event> get_events(double timeout = -1.0);

// Register interest in reading from a file descriptor
void start_reading(int fd);

// Stop monitoring a file descriptor for reads
void stop_reading(int fd);

// Terminal controls
bool enter_raw_mode();
void exit_raw_mode();
bool is_tty();
void get_terminal_size(int& width_out, int& height_out);

// Logging (goes to stderr)
void log(const std::string& message);

}  // namespace fkcpp::io
