#pragma once

#include <fkcpp/io_object.hpp>  // For io::enter_raw_mode, etc.

namespace fkcpp::term {

/**
 * @brief RAII wrapper for terminal state management
 * 
 * Guarantees that the terminal is restored to its original state when
 * an object of this class is destroyed, even if exceptions occur.
 * 
 * Usage:
 *   {
 *     fkcpp::term::TerminalState terminal_state;  // Enter raw mode
 *     // ... do work with terminal ...
 *   }  // Automatically restores terminal on scope exit
 */
class TerminalState {
 public:
  /**
   * @brief Constructor - saves original terminal state and enters raw mode
   */
  TerminalState();
  
  /**
   * @brief Destructor - restores original terminal state (RAII)
   */
  ~TerminalState();
  
  // Non-copyable to prevent double-restore
  TerminalState(const TerminalState&) = delete;
  TerminalState& operator=(const TerminalState&) = delete;
  
  // Movable to allow transferring ownership
  TerminalState(TerminalState&& other) noexcept;
  TerminalState& operator=(TerminalState&& other) noexcept;
  
 private:
  bool raw_mode_active_ = false;  // Whether we successfully entered raw mode
};

}  // namespace fkcpp::term</parameter>
