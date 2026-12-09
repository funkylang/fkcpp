#include <fkcpp/io_object.hpp>

#include <cerrno>
#include <cstddef>
#include <cstdlib>      // getenv, atoi
#include <cstring>
#include <sys/ioctl.h>  // ioctl, TIOCGWINSZ, winsize
#include <sys/select.h>
#include <unistd.h>

namespace fkcpp::io {

// ============================================================================
// IoObject implementation (internal, not exposed)
// ============================================================================

IoObject::IoObject()
    : input_fd_(STDIN_FILENO), output_fd_(STDOUT_FILENO) {
  std::memset(&original_termios_, 0, sizeof(original_termios_));
}

IoObject::~IoObject() {
  exit_raw_mode();   // RAII: always restore terminal state on destruction
}

void IoObject::queue_write(int fd, const std::string& data) {
  write_queue_.emplace_back(fd, data);
}

void IoObject::start_reading(int fd) {
  for (int existing_fd : read_fds_) {
    if (existing_fd == fd) {
      return;   // Already monitoring this fd
    }
  }
  read_fds_.push_back(fd);
}

void IoObject::stop_reading(int fd) {
  for (auto it = read_fds_.begin(); it != read_fds_.end(); ++it) {
    if (*it == fd) {
      read_fds_.erase(it);
      return;
    }
  }
}

std::vector<Event> IoObject::get_events(double timeout) {
  std::vector<Event> events;
  
  // Process pending writes
  for (auto& [fd, data] : write_queue_) {
    // Check if fd is writable
    fd_set write_fds;
    FD_ZERO(&write_fds);
    FD_SET(fd, &write_fds);
    
    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 0;
    
    int result = ::select(fd + 1, nullptr, &write_fds, nullptr, &tv);
    if (result > 0) {
      // Write the data
      std::size_t written = 0;
      while (written < data.size()) {
        ssize_t res = ::write(fd, data.data() + written, data.size() - written);
        if (res < 0 && errno == EINTR) {
          continue;
        }
        if (res < 0) {
          events.push_back({EventType::WRITE_FAILED, fd, strerror(errno)});
          break;
        }
        written += static_cast<std::size_t>(res);
      }
      
      if (written == data.size()) {
        events.push_back({EventType::WRITE_COMPLETED, fd, ""});
      }
    }
  }
  write_queue_.clear();
  
  // Check for readable file descriptors
  if (!read_fds_.empty()) {
    fd_set read_fds;
    FD_ZERO(&read_fds);
    
    int max_fd = -1;
    for (int fd : read_fds_) {
      FD_SET(fd, &read_fds);
      if (fd > max_fd) {
        max_fd = fd;
      }
    }
    
    timeval tv{};
    if (timeout >= 0) {
      tv.tv_sec = static_cast<time_t>(timeout);
      tv.tv_usec = static_cast<suseconds_t>((timeout - tv.tv_sec) * 1000000);
    }
    
    int result = ::select(max_fd + 1, &read_fds, nullptr, nullptr, 
                          timeout >= 0 ? &tv : nullptr);
    
    if (result > 0) {
      for (int fd : read_fds_) {
        if (FD_ISSET(fd, &read_fds)) {
          // Read available data
          std::vector<char> buffer(4096);
          ssize_t bytes_read = ::read(fd, buffer.data(), buffer.size());
          
          if (bytes_read > 0) {
            events.push_back({EventType::READ, fd, 
                              std::string(buffer.data(), bytes_read)});
          } else if (bytes_read == 0) {
            // Connection closed
            stop_reading(fd);
          }
        }
      }
    }
  }
  
  return events;
}

bool IoObject::enter_raw_mode() {
  if (!is_tty()) {
    return false;
  }
  
  struct termios current {};
  if (::tcgetattr(input_fd_, &current) != 0) {
    return false;
  }
  
  // Save the original so we can restore it on exit
  if (!owns_device_state_) {
    original_termios_ = current;
    owns_device_state_ = true;
  }
  
  // Raw mode: no CR->LF translation, no echo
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
  
  // Restore the full original termios state
  ::tcsetattr(input_fd_, TCSADRAIN, &original_termios_);
  raw_mode_active_ = false;
}

void IoObject::query_size(int& width_out, int& height_out) const {
  winsize window {};
  if (::ioctl(output_fd_, TIOCGWINSZ, &window) == 0 &&
      window.ws_col > 0 && window.ws_row > 0) {
    width_out = static_cast<int>(window.ws_col);
    height_out = static_cast<int>(window.ws_row);
    return;
  }
  
  // Environment fallback (COLUMNS/LINES), then 80x24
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

bool IoObject::is_tty() const {
  return ::isatty(output_fd_) == 1;
}

void IoObject::log(const std::string& message) {
  // Log to stderr with newline if not present
  const char* newline = message.empty() || message.back() != '\n' ? "\n" : "";
  (void)::fwrite((message + newline).c_str(), 1, 
                 message.size() + (newline[0] != '\0' ? 1 : 0), stderr);
}

// ============================================================================
// Global singleton instance
// ============================================================================

IoObject io_instance;

// ============================================================================
// Public API functions
// ============================================================================

void write(const std::string& data) {
  io_instance.queue_write(STDOUT_FILENO, data);
}

void write(int fd, const std::string& data) {
  io_instance.queue_write(fd, data);
}

std::vector<Event> get_events(double timeout) {
  return io_instance.get_events(timeout);
}

void start_reading(int fd) {
  io_instance.start_reading(fd);
}

void stop_reading(int fd) {
  io_instance.stop_reading(fd);
}

bool enter_raw_mode() {
  return io_instance.enter_raw_mode();
}

void exit_raw_mode() {
  io_instance.exit_raw_mode();
}

bool is_tty() {
  return io_instance.is_tty();
}

void get_terminal_size(int& width_out, int& height_out) {
  io_instance.query_size(width_out, height_out);
}

void log(const std::string& message) {
  io_instance.log(message);
}

}  // namespace fkcpp::io
