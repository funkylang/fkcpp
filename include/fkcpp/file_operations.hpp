#pragma once

//
//  fkcpp::posix — synchronous file operations.
//
//  The C++ counterpart of Funky's basic/io/io.fky file-operations surface
//  (load / save / directory listing / existence checks), PLUS the locking and
//  atomic-save primitives the family's shared-state discipline needs
//  (text files + file locking, atomic temp+rename writes, flock-guarded
//  appends).
//
//  Blocking and single-threaded by design: these are the primitives for
//  simple short-lived programs (hook scripts, tools) where the event-driven
//  io-object would be overkill. Raw C stays confined in this layer's .cpp.
//

#include <fkcpp/posix.hpp>  // file_descriptor, posix_error

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace fkcpp {

namespace posix {

// =============================================================================
// Loading and saving
// =============================================================================

// Load the whole file into a string (chunked reads until EOF).
// Throws posix_error if the file cannot be opened or read.
std::string load_file(const std::string &path);

// Load at most max_length bytes from the file (e.g. the first sector of a
// device). Returns fewer bytes only at end of file; throws posix_error on
// real errors.
std::string load_file(const std::string &path, std::size_t max_length);

// Write data to path, truncating existing content (creating the file if it
// does not exist). Throws posix_error on failure. NOT atomic — readers can
// observe partial content; use save_file_atomic for state files.
void save_file(const std::string &path, std::string_view data);

// Atomically replace path with data: write a temporary file in the SAME
// directory, fsync it, rename() it over path, fsync the directory. Readers
// see either the old or the new content, never a partial one; a crash mid-
// write leaves the old file intact. The temporary file is removed on any
// error. Throws posix_error on failure.
void save_file_atomic(const std::string &path, std::string_view data);

// Append data to path (creating the file if it does not exist). No locking
// inside — composition stays visible at the call site; use append_file_locked
// for cross-process appends or lock()/unlock() around this.
void append_file(const std::string &path, std::string_view data);

// Append data to path under an exclusive flock: open(O_APPEND|O_CREAT),
// lock, write, unlock, close. The per-writer append-only event-log primitive
// for shared-state directories — race-free across accounts on one kernel.
// Throws posix_error on failure.
void append_file_locked(const std::string &path, std::string_view data);

// =============================================================================
// Existence and directories
// =============================================================================

// True if path exists (stat succeeds). False on any stat error.
bool file_exists(const std::string &path);

// True if path is a directory (stat-based). False on any stat error.
bool is_directory(const std::string &path);

struct directory_entry {
  std::string name;
  bool is_directory = false;
};

// List the entries of a directory (opendir/readdir loop). Sorted by name by
// default so results are deterministic across runs; pass sorted = false for
// raw readdir order. "." and ".." are excluded. Throws posix_error if the
// directory cannot be opened or read.
std::vector<directory_entry> list_directory(const std::string &path,
                                            bool sorted = true);

// =============================================================================
// File locking (flock(2) — advisory, machine-local)
// =============================================================================

enum class lock_mode { shared, exclusive };

// Acquire an advisory lock on fd (blocking; EINTR is retried).
// Shared allows multiple readers; exclusive admits a single writer.
// Locks are per open-file-description: they die with the fd and coordinate
// processes on ONE kernel — the right tool for a shared state directory on
// one machine, NOT for network filesystems.
// Throws posix_error on failure.
void lock(const file_descriptor &fd, lock_mode mode);

// Non-blocking lock attempt: true if the lock was acquired now, false if the
// file is already locked by someone else. Throws posix_error on real errors.
bool try_lock(const file_descriptor &fd, lock_mode mode);

// Release the lock held on fd. Throws posix_error on failure.
void unlock(const file_descriptor &fd);

// =============================================================================
// Time
// =============================================================================

// Sleep for at least the given seconds (nanosleep; EINTR is retried).
// Negative durations sleep zero. The Funky $std::sleep counterpart.
void sleep_seconds(double seconds);

}  // namespace posix
}  // namespace fkcpp
