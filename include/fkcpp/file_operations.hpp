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

#include <chrono>
#include <cstddef>
#include <cstdint>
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
// File metadata (stat)
// =============================================================================

// The file type of a stat result — Funky's std::file_type objects, mapped
// from the S_IF* bits of st_mode (Funky: st_mode >> 12 → DT_*).
enum class file_type {
  regular_file,
  directory,
  character_device,
  block_device,
  named_pipe,
  symbolic_link,
  socket,
  unknown,
};

// The semantic stat result (Funky's std::stat attribute set: device_of,
// inode_number_of, type_of, mode_of, link_count_of, user_id_of, group_id_of,
// root_device_of, size_of, block_size_of, block_count_of and the three
// timestamps). stat() FOLLOWS symbolic links (like Funky's std::stat);
// lstat is not ported yet — add on demand.
struct file_info {
  uint64_t device_id;     // st_dev
  uint64_t inode_number;  // st_ino
  file_type type;         // from st_mode
  unsigned int
      mode;  // permission bits: st_mode & 07777 (incl. setuid/setgid/sticky)
  uint64_t link_count;     // st_nlink
  uint32_t owner_user_id;  // st_uid
  uint32_t group_id;       // st_gid
  uint64_t root_device;  // st_rdev — device number of character/block devices
  int64_t size_in_bytes;  // st_size
  int64_t block_size;     // st_blksize — preferred I/O block size
  int64_t block_count;    // st_blocks — 512-byte units actually allocated
  std::chrono::system_clock::time_point access_time;
  std::chrono::system_clock::time_point modification_time;
  std::chrono::system_clock::time_point status_change_time;
};

// Stat a path (follows symbolic links) or an open descriptor. Throws
// posix_error if the stat call fails.
file_info stat(const std::string &path);
file_info fstat(const file_descriptor &fd);

// =============================================================================
// Access checks
// =============================================================================

// The POSIX access modes as semantic flags (values are the standard F_OK/
// R_OK/W_OK/X_OK numbers; combine with | like open_option). Funky's std::
// access takes an 'r'/'w'/'x' string — this is the C++ mapping of it.
enum class access_mode : int {
  existence = 0,  // F_OK: the path exists (any mode granted)
  read = 4,       // R_OK: readable
  write = 2,      // W_OK: writable
  execute = 1,    // X_OK: executable / directory searchable
};

inline constexpr access_mode operator|(access_mode a, access_mode b) {
  return static_cast<access_mode>(static_cast<int>(a) | static_cast<int>(b));
}

// True if ALL requested modes are granted for path; false otherwise —
// including the negative answers (missing path, denied permission), per the
// file_exists precedent: the question IS the answer, no exception. Checks
// against the REAL uid/gid (POSIX access() semantics, Funky parity).
bool accessible(const std::string &path, access_mode modes);

// =============================================================================
// Current directory and path resolution
// =============================================================================

// The process working directory as an absolute path. Throws posix_error on
// failure.
std::string getcwd();

// Change the process working directory. Throws posix_error on failure
// (e.g. ENOENT, EACCES).
void chdir(const std::string &path);

// Resolve a path to its canonical absolute form (symbolic links and ".."
// resolved). Throws posix_error if it cannot be resolved (ENOENT,
// ENAMETOOLONG, ...). Uses the allocating realpath form (GNU/BSD/macOS/
// Cygwin — the same one Funky's std::realpath relies on).
std::string realpath(const std::string &path);

// =============================================================================
// Filesystem operations
// =============================================================================

// Create a directory with the given mode bits (umask applies as usual).
// Throws posix_error on failure (EEXIST when it already exists).
void mkdir(const std::string &path, unsigned int mode = 0777);

// Remove an EMPTY directory. An addition beyond Funky (its template has no
// rmdir; authorized by Michael's ruling "feel free to add missing
// functionality"). Throws posix_error on failure (ENOENT, ENOTEMPTY, ...).
void rmdir(const std::string &path);

// Rename/move a path; replaces new_path when it exists (as a file). Within
// one filesystem; cross-device renames fail with EXDEV. Throws posix_error.
void rename(const std::string &old_path, const std::string &new_path);

// Remove a file's directory entry. Open descriptors stay valid until closed
// (POSIX semantics). Throws posix_error on failure (ENOENT, ...).
void unlink(const std::string &path);

// Create the hard link new_path pointing at old_path's inode (same
// filesystem required). Throws posix_error (EEXIST, EXDEV, ...).
void link(const std::string &old_path, const std::string &new_path);

// Create a named pipe (FIFO) with the given mode bits (umask applies).
// Throws posix_error on failure (EEXIST, ...).
void mkfifo(const std::string &path, unsigned int mode = 0644);

// Change permission bits (setuid/setgid/sticky included in the argument).
// Throws posix_error on failure (ENOENT, EPERM, ...).
void chmod(const std::string &path, unsigned int mode);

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
