//
//  fkcpp::posix — synchronous file operations. Raw POSIX calls live here only.
//
//  The C++ counterpart of Funky's basic/io/io.fky file-operations surface
//  (load / save / directory listing / existence checks) plus the locking and
//  atomic-save primitives for the family's shared-state discipline: text
//  files + file locking, atomic temp+rename writes, flock-guarded appends.
//

#include <fkcpp/file_operations.hpp>

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>  // nanosleep (POSIX declares it here, not in unistd.h)
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>

namespace fkcpp {

namespace posix {

namespace {

// Throw a posix_error carrying errno and a human-readable message.
[[noreturn]] void throw_errno(const char *what) {
  int err = errno;
  throw posix_error(what, err);
}

// RAII close guard: closes the fd when it goes out of scope (also on the
// exception path). Rename-by-name works while the fd is open, and unlinking
// an open temp file is fine on POSIX — so no release() hook is needed.
class close_guard {
 public:
  explicit close_guard(file_descriptor fd_in) : fd(fd_in) {}
  ~close_guard() {
    if (fd.valid()) {
      ::close(fd.raw());  // best effort; a failing close on the way out of
                          // an error path must not mask the original error
    }
  }
  close_guard(const close_guard &) = delete;
  close_guard &operator=(const close_guard &) = delete;

 private:
  file_descriptor fd;
};

// The directory part of a path; "." for a bare filename. The temporary file
// of an atomic save MUST live in the same directory (rename() is only atomic
// within one filesystem).
std::string directory_of(const std::string &path) {
  const auto slash_position = path.find_last_of('/');
  if (slash_position == std::string::npos) {
    return ".";
  }
  if (slash_position == 0) {
    return "/";
  }
  return path.substr(0, slash_position);
}

// The file-name part of a path (after the last '/').
std::string base_name_of(const std::string &path) {
  const auto slash_position = path.find_last_of('/');
  if (slash_position == std::string::npos) {
    return path;
  }
  return path.substr(slash_position + 1);
}

// fsync a directory so a rename() inside it survives a crash. Best effort:
// some platforms/filesystems refuse or do not need it; the atomicity of the
// rename itself does not depend on this call.
void sync_directory(const std::string &directory_path) {
  const int directory_fd = ::open(directory_path.c_str(), O_RDONLY);
  if (directory_fd < 0) {
    return;
  }
  ::fsync(directory_fd);
  ::close(directory_fd);
}

// flock() with EINTR retried. Returns the flock result (0 = success).
int flock_retry(const file_descriptor &fd, int operation) {
  for (;;) {
    const int result = ::flock(fd.raw(), operation);
    if (result == 0 || errno != EINTR) {
      return result;
    }
    // EINTR: a signal interrupted the lock call; retry.
  }
}

}  // namespace

// =============================================================================
// Loading and saving
// =============================================================================

std::string load_file(const std::string &path) {
  const file_descriptor fd = open(path, open_option::read_only);
  close_guard guard(fd);

  std::string result;
  char chunk[65536];
  for (;;) {
    const std::size_t got = read(fd, chunk, sizeof(chunk));
    if (got == 0) {
      break;  // end of file
    }
    result.append(chunk, got);
  }
  return result;
}

std::string load_file(const std::string &path, std::size_t max_length) {
  const file_descriptor fd = open(path, open_option::read_only);
  close_guard guard(fd);

  std::string result;
  char chunk[65536];
  std::size_t remaining = max_length;
  while (remaining > 0) {
    const std::size_t want = std::min(remaining, sizeof(chunk));
    const std::size_t got = read(fd, chunk, want);
    if (got == 0) {
      break;  // end of file before max_length
    }
    result.append(chunk, got);
    remaining -= got;
  }
  return result;
}

void save_file(const std::string &path, std::string_view data) {
  const file_descriptor fd =
      open(path, open_option::write_only | open_option::create |
                     open_option::truncate);
  close_guard guard(fd);
  write(fd, data.data(), data.size());  // partial writes handled inside
}

void save_file_atomic(const std::string &path, std::string_view data) {
  const std::string directory_path = directory_of(path);
  const std::string base_name = base_name_of(path);

  // mkstemp template in the SAME directory: "<base>.tmp.XXXXXX".
  std::string template_path = directory_path + "/" + base_name + ".tmp.XXXXXX";
  std::vector<char> template_buffer(template_path.begin(), template_path.end());
  template_buffer.push_back('\0');

  const int temporary_fd = ::mkstemp(template_buffer.data());
  if (temporary_fd < 0) {
    throw_errno("mkstemp");
  }
  const std::string temporary_name = template_buffer.data();
  close_guard temporary_guard{file_descriptor(temporary_fd)};

  // Preserve the mode of an existing target so permissions do not change on
  // replace; mkstemp's 0600 would otherwise tighten every state file.
  struct stat target_info {};
  int target_mode = 0644;
  if (::stat(path.c_str(), &target_info) == 0) {
    target_mode = target_info.st_mode & 07777;
  }
  if (::fchmod(temporary_fd, static_cast<mode_t>(target_mode)) != 0) {
    throw_errno("fchmod");
  }

  write(file_descriptor(temporary_fd), data.data(), data.size());
  if (::fsync(temporary_fd) != 0) {
    throw_errno("fsync");
  }

  if (::rename(temporary_name.c_str(), path.c_str()) != 0) {
    ::remove(temporary_name.c_str());  // clean up; then report the real error
    throw_errno("rename");
  }
  sync_directory(directory_path);
}

void append_file(const std::string &path, std::string_view data) {
  const int flags = O_WRONLY | O_CREAT | O_APPEND;
  const int fd = ::open(path.c_str(), flags, static_cast<mode_t>(0644));
  if (fd < 0) {
    throw_errno("open (append)");
  }
  close_guard guard{file_descriptor(fd)};
  write(file_descriptor(fd), data.data(), data.size());
}

void append_file_locked(const std::string &path, std::string_view data) {
  const int flags = O_WRONLY | O_CREAT | O_APPEND;
  const int fd = ::open(path.c_str(), flags, static_cast<mode_t>(0644));
  if (fd < 0) {
    throw_errno("open (append locked)");
  }
  close_guard guard{file_descriptor(fd)};

  if (flock_retry(file_descriptor(fd), LOCK_EX) != 0) {
    throw_errno("flock (exclusive)");
  }
  try {
    write(file_descriptor(fd), data.data(), data.size());
  } catch (...) {
    flock_retry(file_descriptor(fd), LOCK_UN);  // release before propagating;
                                                // the guard closes the fd
    throw;
  }
  if (flock_retry(file_descriptor(fd), LOCK_UN) != 0) {
    throw_errno("flock (unlock)");
  }
}

// =============================================================================
// Existence and directories
// =============================================================================

bool file_exists(const std::string &path) {
  struct stat info {};
  return ::stat(path.c_str(), &info) == 0;
}

bool is_directory(const std::string &path) {
  struct stat info {};
  if (::stat(path.c_str(), &info) != 0) {
    return false;
  }
  return S_ISDIR(info.st_mode);
}

std::vector<directory_entry> list_directory(const std::string &path,
                                            bool sorted) {
  DIR *dir = ::opendir(path.c_str());
  if (dir == nullptr) {
    throw_errno("opendir");
  }

  std::vector<directory_entry> entries;
  struct dirent *raw_entry;
  errno = 0;
  while ((raw_entry = ::readdir(dir)) != nullptr) {
    const std::string name = raw_entry->d_name;
    if (name == "." || name == "..") {
      continue;
    }
    directory_entry entry;
    entry.name = name;
#ifdef DT_DIR
    if (raw_entry->d_type == DT_DIR) {
      entry.is_directory = true;
    } else if (raw_entry->d_type == DT_UNKNOWN) {
      // Filesystem does not report types via d_type; ask stat().
      const std::string full_path = path + "/" + name;
      entry.is_directory = is_directory(full_path);
    }
#else
    {
      const std::string full_path = path + "/" + name;
      entry.is_directory = is_directory(full_path);
    }
#endif
    entries.push_back(entry);
  }
  const bool readdir_failed = (errno != 0);
  ::closedir(dir);
  if (readdir_failed) {
    throw_errno("readdir");
  }

  if (sorted) {
    // Deterministic order: same directory contents -> same listing.
    std::sort(entries.begin(), entries.end(),
              [](const directory_entry &left, const directory_entry &right) {
                return left.name < right.name;
              });
  }
  return entries;
}

// =============================================================================
// File locking
// =============================================================================

void lock(const file_descriptor &fd, lock_mode mode) {
  const int operation = (mode == lock_mode::shared) ? LOCK_SH : LOCK_EX;
  if (flock_retry(fd, operation) != 0) {
    throw_errno("flock");
  }
}

bool try_lock(const file_descriptor &fd, lock_mode mode) {
  const int operation =
      ((mode == lock_mode::shared) ? LOCK_SH : LOCK_EX) | LOCK_NB;
  const int result = ::flock(fd.raw(), operation);
  if (result == 0) {
    return true;
  }
  if (errno == EWOULDBLOCK) {
    return false;  // someone else holds the lock — not an error
  }
  throw_errno("flock (try)");
}

void unlock(const file_descriptor &fd) {
  if (::flock(fd.raw(), LOCK_UN) != 0) {
    throw_errno("flock (unlock)");
  }
}

// =============================================================================
// Time
// =============================================================================

void sleep_seconds(double seconds) {
  if (seconds <= 0.0) {
    return;
  }
  struct timespec sleep_time {};
  sleep_time.tv_sec = static_cast<time_t>(seconds);
  sleep_time.tv_nsec = static_cast<long>(
      (seconds - static_cast<double>(sleep_time.tv_sec)) * 1e9);
  for (;;) {
    if (::nanosleep(&sleep_time, &sleep_time) == 0) {
      return;
    }
    if (errno != EINTR) {
      throw_errno("nanosleep");
    }
    // EINTR: nanosleep stores the REMAINING time in the second argument and
    // we retry with it — no time is lost across signal interruptions.
  }
}

}  // namespace posix

}  // namespace fkcpp
