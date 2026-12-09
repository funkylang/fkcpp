#include <fkcpp/terminal_state.hpp>
#include <fkcpp/io_object.hpp>

namespace fkcpp::term {

TerminalState::TerminalState() {
  // Try to enter raw mode; if it fails (not a TTY), we still want cleanup logic
  // but we won't have changed anything
  raw_mode_active_ = io::enter_raw_mode();
}

TerminalState::~TerminalState() {
  if (raw_mode_active_) {
    io::exit_raw_mode();
  }
}

TerminalState::TerminalState(TerminalState&& other) noexcept
    : raw_mode_active_(other.raw_mode_active_) {
  other.raw_mode_active_ = false;  // Other object no longer responsible for cleanup
}

TerminalState& TerminalState::operator=(TerminalState&& other) noexcept {
  if (this != &other) {
    // Clean up current state if we have any
    if (raw_mode_active_) {
      io::exit_raw_mode();
    }
    
    // Take ownership of the moved-from object's responsibilities
    raw_mode_active_ = other.raw_mode_active_;
    other.raw_mode_active_ = false;  // Other object no longer responsible
  }
  
  return *this;
}

}  // namespace fkcpp::term</parameter>
