//
//  Tests for fkcpp::posix file operations — the synchronous load/save/
//  directory/locking layer (Funky basic/io/io.fky counterpart).
//
//  Standalone runnable; works in any environment (no TTY needed). All test
//  files live in one mkdtemp workspace that is removed at the end.
//

#include <fkcpp/file_operations.hpp>

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using fkcpp::posix::file_descriptor;
using fkcpp::posix::lock_mode;
using fkcpp::posix::posix_error;

namespace {

int failures = 0;

void check(bool condition, const char *what) {
  if (condition) {
    std::cout << "ok   " << what << "\n";
  } else {
    std::cout << "FAIL " << what << "\n";
    ++failures;
  }
}

// ---------------------------------------------------------------------------
// Workspace: one temporary directory for all tests, cleaned up at the end.
// ---------------------------------------------------------------------------

std::string workspace_directory;
std::vector<std::string> created_paths;

std::string make_workspace() {
  char pattern[] = "/tmp/fkcpp_fileops_XXXXXX";
  const char *result = ::mkdtemp(pattern);
  if (result == nullptr) {
    std::cout << "FAIL mkdtemp (test setup)\n";
    ++failures;
    return "";
  }
  return std::string(result);
}

// Path inside the workspace, registered for cleanup.
std::string workspace_path(const std::string &name) {
  const std::string path = workspace_directory + "/" + name;
  created_paths.push_back(path);
  return path;
}

void cleanup_workspace() {
  for (const auto &path : created_paths) {
    ::remove(path.c_str());
  }
  // Subdirectories created by tests (names are known): remove then rmdir.
  const std::string subdirectory = workspace_directory + "/subdir";
  ::remove((subdirectory + "/inner.txt").c_str());
  ::rmdir(subdirectory.c_str());
  ::rmdir(workspace_directory.c_str());
}

// ---------------------------------------------------------------------------
void test_save_load_roundtrip() {
  const std::string path = workspace_path("roundtrip.txt");
  fkcpp::posix::save_file(path, "hello fkcpp");
  check(fkcpp::posix::load_file(path) == "hello fkcpp",
        "save_file + load_file round-trip");

  fkcpp::posix::save_file(path, "");
  check(fkcpp::posix::load_file(path).empty(), "empty data round-trips");

  const std::string large(300000, 'x');  // spans multiple read chunks
  fkcpp::posix::save_file(path, large);
  check(fkcpp::posix::load_file(path) == large, "large content round-trips");

  // save_file truncates: shorter content must not leave the old tail.
  fkcpp::posix::save_file(path, "short");
  check(fkcpp::posix::load_file(path) == "short",
        "save_file truncates previous longer content");
}

// ---------------------------------------------------------------------------
void test_load_with_max_length() {
  const std::string path = workspace_path("sector.dat");
  fkcpp::posix::save_file(path, "0123456789");

  check(fkcpp::posix::load_file(path, 4) == "0123",
        "max_length reads a prefix");
  check(fkcpp::posix::load_file(path, 10) == "0123456789",
        "max_length equal to size reads whole file");
  check(fkcpp::posix::load_file(path, 100) == "0123456789",
        "max_length beyond EOF stops at EOF");
  check(fkcpp::posix::load_file(path, 0).empty(),
        "max_length zero returns empty without reading");

  bool threw = false;
  try {
    fkcpp::posix::load_file(workspace_path("missing.dat"), 4);
  } catch (const posix_error &e) {
    threw = (e.error_code() == ENOENT);
  }
  check(threw, "load_file on missing file throws posix_error ENOENT");
}

// ---------------------------------------------------------------------------
void test_save_file_atomic() {
  const std::string path = workspace_path("atomic.txt");
  fkcpp::posix::save_file(path, "original content that is longer");
  ::chmod(path.c_str(), 0640);

  fkcpp::posix::save_file_atomic(path, "new");
  check(fkcpp::posix::load_file(path) == "new",
        "atomic save replaces content completely");

  struct stat info {};
  ::stat(path.c_str(), &info);
  check((info.st_mode & 07777) == 0640,
        "atomic save preserves the existing file mode");

  // No temporary files may survive in the workspace.
  const auto entries = fkcpp::posix::list_directory(workspace_directory);
  bool temp_survived = false;
  for (const auto &entry : entries) {
    if (entry.name.find(".tmp.") != std::string::npos) {
      temp_survived = true;
    }
  }
  check(!temp_survived, "no temp file survives a successful atomic save");

  // Atomic save creates a missing target.
  const std::string fresh = workspace_path("atomic_fresh.txt");
  fkcpp::posix::save_file_atomic(fresh, "created atomically");
  check(fkcpp::posix::load_file(fresh) == "created atomically",
        "atomic save creates a new file");

  // Failure path: target directory does not exist -> throws, nothing crashes.
  bool threw = false;
  try {
    fkcpp::posix::save_file_atomic(workspace_directory + "/no_such_dir/x.txt",
                                   "data");
  } catch (const posix_error &) {
    threw = true;
  }
  check(threw, "atomic save into missing directory throws");
}

// ---------------------------------------------------------------------------
void test_append() {
  const std::string plain_path = workspace_path("plain.log");
  fkcpp::posix::append_file(plain_path, "line1\n");
  fkcpp::posix::append_file(plain_path, "line2\n");
  check(fkcpp::posix::load_file(plain_path) == "line1\nline2\n",
        "append_file creates and appends");

  const std::string locked_path = workspace_path("locked.log");
  fkcpp::posix::append_file_locked(locked_path, "event a\n");
  fkcpp::posix::append_file_locked(locked_path, "event b\n");
  check(fkcpp::posix::load_file(locked_path) == "event a\nevent b\n",
        "append_file_locked accumulates lines");

  bool threw = false;
  try {
    fkcpp::posix::append_file(workspace_directory + "/no_such_dir/x.log",
                              "data");
  } catch (const posix_error &) {
    threw = true;
  }
  check(threw, "append into missing directory throws");
}

// ---------------------------------------------------------------------------
void test_existence_and_directories() {
  const std::string file_path = workspace_path("exists.txt");
  fkcpp::posix::save_file(file_path, "x");

  check(fkcpp::posix::file_exists(file_path), "file_exists: true for a file");
  check(!fkcpp::posix::is_directory(file_path),
        "is_directory: false for a file");
  check(fkcpp::posix::file_exists(workspace_directory),
        "file_exists: true for the workspace directory");
  check(fkcpp::posix::is_directory(workspace_directory),
        "is_directory: true for a directory");
  check(!fkcpp::posix::file_exists(workspace_path("never.txt")),
        "file_exists: false for a missing path");
  check(!fkcpp::posix::is_directory(workspace_path("never_dir")),
        "is_directory: false for a missing path");

  // Nested layout for list_directory.
  const std::string subdir = workspace_directory + "/subdir";
  ::mkdir(subdir.c_str(), 0755);
  fkcpp::posix::save_file(subdir + "/inner.txt", "x");
  fkcpp::posix::save_file(workspace_path("alpha.txt"), "x");
  fkcpp::posix::save_file(workspace_path("beta.txt"), "x");

  const auto entries = fkcpp::posix::list_directory(workspace_directory);
  bool has_alpha = false;
  bool has_beta = false;
  bool has_subdir_flagged = false;
  bool dots_excluded = true;
  std::vector<std::string> names;
  for (const auto &entry : entries) {
    names.push_back(entry.name);
    if (entry.name == "alpha.txt") {
      has_alpha = !entry.is_directory;
    }
    if (entry.name == "beta.txt") {
      has_beta = true;
    }
    if (entry.name == "subdir") {
      has_subdir_flagged = entry.is_directory;
    }
    if (entry.name == "." || entry.name == "..") {
      dots_excluded = false;
    }
  }
  check(has_alpha && has_beta, "list_directory reports regular files");
  check(has_subdir_flagged, "list_directory flags the subdirectory");
  check(dots_excluded, "list_directory excludes . and ..");
  check(std::is_sorted(names.begin(), names.end()),
        "list_directory sorts by name by default (deterministic)");

  const auto unsorted =
      fkcpp::posix::list_directory(workspace_directory, false);
  check(unsorted.size() == entries.size(),
        "unsorted listing has the same entries");

  bool threw = false;
  try {
    fkcpp::posix::list_directory(workspace_path("never_dir"));
  } catch (const posix_error &) {
    threw = true;
  }
  check(threw, "list_directory on missing directory throws");
}

// ---------------------------------------------------------------------------
void test_file_metadata() {
  const std::string path = workspace_path("metadata.txt");
  fkcpp::posix::save_file(path, "0123456789");

  const auto info = fkcpp::posix::stat(path);
  check(info.type == fkcpp::posix::file_type::regular_file,
        "stat reports a regular file");
  check(info.size_in_bytes == 10, "size_in_bytes matches the content length");
  check((info.mode & 0400) != 0, "owner read bit present in mode");
  check(info.link_count >= 1, "link_count at least 1");
  const auto seconds_since_modification =
      std::chrono::duration_cast<std::chrono::seconds>(
          std::chrono::system_clock::now() - info.modification_time)
          .count();
  check(seconds_since_modification > -60 && seconds_since_modification < 60,
        "modification_time is recent (within a minute)");

  const auto dir_info = fkcpp::posix::stat(workspace_directory);
  check(dir_info.type == fkcpp::posix::file_type::directory,
        "stat reports the workspace as a directory");

  // fstat agrees with stat on the same inode.
  const auto fd =
      fkcpp::posix::open(path, fkcpp::posix::open_option::read_only);
  const auto fd_info = fkcpp::posix::fstat(fd);
  check(fd_info.inode_number == info.inode_number &&
            fd_info.size_in_bytes == info.size_in_bytes,
        "fstat matches stat for the same file");
  fkcpp::posix::close(fd);

  // stat FOLLOWS symbolic links (Funky std::stat parity).
  const std::string link_path = workspace_path("metadata_link");
  if (::symlink(path.c_str(), link_path.c_str()) == 0) {
    const auto link_info = fkcpp::posix::stat(link_path);
    check(link_info.type == fkcpp::posix::file_type::regular_file &&
              link_info.inode_number == info.inode_number,
          "stat follows the symbolic link to its target");
  }

  // Missing path: posix_error with ENOENT preserved.
  bool threw = false;
  int error_code = 0;
  try {
    fkcpp::posix::stat(workspace_directory + "/does_not_exist.txt");
  } catch (const posix_error &e) {
    threw = true;
    error_code = e.error_code();
  }
  check(threw && error_code == ENOENT,
        "missing path throws posix_error with ENOENT");
}

// ---------------------------------------------------------------------------
void test_access_checks() {
  using fkcpp::posix::access_mode;

  const std::string rw_path = workspace_path("access_rw.txt");
  fkcpp::posix::save_file(rw_path, "content");

  check(fkcpp::posix::accessible(rw_path, access_mode::existence),
        "existing file: existence granted");
  check(fkcpp::posix::accessible(rw_path, access_mode::read),
        "existing file: read granted");
  check(
      fkcpp::posix::accessible(rw_path, access_mode::read | access_mode::write),
      "combined modes: all granted -> true");

  // Read-only file: write denied, read still granted.
  ::chmod(rw_path.c_str(), 0444);
  check(!fkcpp::posix::accessible(rw_path, access_mode::write),
        "read-only file: write denied");
  check(fkcpp::posix::accessible(rw_path, access_mode::read),
        "read-only file: read still granted");

  // Execute bit semantics (file without +x).
  check(!fkcpp::posix::accessible(rw_path, access_mode::execute),
        "non-executable file: execute denied");
  ::chmod(rw_path.c_str(), 0755);
  check(fkcpp::posix::accessible(rw_path, access_mode::execute),
        "+x file: execute granted");

  // Directory search permission.
  check(fkcpp::posix::accessible(workspace_directory, access_mode::execute),
        "searchable directory: execute granted");

  // Missing path: the negative answer, no throw (file_exists precedent).
  check(!fkcpp::posix::accessible(workspace_directory + "/no_such_file",
                                  access_mode::existence),
        "missing path: existence denied without throwing");
}

// ---------------------------------------------------------------------------
void test_current_directory_and_paths() {
  const std::string original_directory = fkcpp::posix::getcwd();
  check(!original_directory.empty() && original_directory[0] == '/',
        "getcwd returns an absolute path");

  fkcpp::posix::chdir(workspace_directory);
  check(fkcpp::posix::getcwd() == fkcpp::posix::realpath(workspace_directory),
        "chdir moves the working directory");

  // realpath resolves a symbolic link to its canonical target.
  const std::string target = workspace_path("realpath_target.txt");
  fkcpp::posix::save_file(target, "x");
  const std::string link = workspace_path("realpath_link");
  check(::symlink(target.c_str(), link.c_str()) == 0,
        "symlink fixture created");
  check(fkcpp::posix::realpath(link) == fkcpp::posix::realpath(target),
        "realpath resolves a symlink to its target");

  // Relative names resolve against the (now changed) working directory.
  check(fkcpp::posix::realpath("realpath_target.txt") ==
            fkcpp::posix::realpath(target),
        "realpath resolves relative names against the working directory");

  bool threw = false;
  int error_code = 0;
  try {
    fkcpp::posix::chdir(workspace_directory + "/no_such_dir");
  } catch (const posix_error &e) {
    threw = true;
    error_code = e.error_code();
  }
  check(threw && error_code == ENOENT, "chdir to missing path throws ENOENT");

  threw = false;
  error_code = 0;
  try {
    fkcpp::posix::realpath(workspace_directory + "/no_such_file");
  } catch (const posix_error &e) {
    threw = true;
    error_code = e.error_code();
  }
  check(threw && error_code == ENOENT,
        "realpath of missing path throws ENOENT");

  fkcpp::posix::chdir(original_directory);  // restore the process CWD
}

// ---------------------------------------------------------------------------
void test_filesystem_operations() {
  // mkdir + type check; rmdir removes it again (the test cleans up after
  // itself so the workspace stays tidy).
  const std::string new_dir = workspace_directory + "/fs_ops_dir";
  fkcpp::posix::mkdir(new_dir, 0755);
  check(fkcpp::posix::stat(new_dir).type == fkcpp::posix::file_type::directory,
        "mkdir creates a directory");

  bool threw = false;
  try {
    fkcpp::posix::mkdir(new_dir);  // already exists
  } catch (const posix_error &e) {
    threw = e.error_code() == EEXIST;
  }
  check(threw, "mkdir on an existing path throws EEXIST");

  // rename moves the file.
  const std::string source = workspace_path("rename_source.txt");
  fkcpp::posix::save_file(source, "movable");
  const std::string destination = workspace_path("rename_destination.txt");
  fkcpp::posix::rename(source, destination);
  check(!fkcpp::posix::file_exists(source) &&
            fkcpp::posix::load_file(destination) == "movable",
        "rename moves the file content");

  // unlink removes; a second unlink reports ENOENT.
  fkcpp::posix::unlink(destination);
  check(!fkcpp::posix::file_exists(destination), "unlink removes the file");
  threw = false;
  try {
    fkcpp::posix::unlink(destination);
  } catch (const posix_error &e) {
    threw = e.error_code() == ENOENT;
  }
  check(threw, "unlink on a missing path throws ENOENT");

  // A hard link shares the inode; removing one name leaves the other.
  const std::string original = workspace_path("hardlink_original.txt");
  fkcpp::posix::save_file(original, "shared");
  const std::string duplicate = workspace_path("hardlink_duplicate.txt");
  fkcpp::posix::link(original, duplicate);
  check(fkcpp::posix::stat(original).inode_number ==
                fkcpp::posix::stat(duplicate).inode_number &&
            fkcpp::posix::stat(original).link_count == 2,
        "hard link shares the inode (link_count 2)");
  fkcpp::posix::unlink(duplicate);
  check(fkcpp::posix::file_exists(original),
        "the original survives removal of its link");

  // mkfifo creates a named pipe.
  const std::string fifo = workspace_path("test_fifo");
  fkcpp::posix::mkfifo(fifo, 0644);
  check(fkcpp::posix::stat(fifo).type == fkcpp::posix::file_type::named_pipe,
        "mkfifo creates a named pipe");

  // chmod changes the permission bits.
  const std::string mode_target = workspace_path("chmod_target.txt");
  fkcpp::posix::save_file(mode_target, "x");
  fkcpp::posix::chmod(mode_target, 0600);
  check((fkcpp::posix::stat(mode_target).mode & 0777) == 0600,
        "chmod sets the permission bits");

  // rmdir removes an EMPTY directory only.
  fkcpp::posix::rmdir(new_dir);
  check(!fkcpp::posix::file_exists(new_dir),
        "rmdir removes an empty directory");

  fkcpp::posix::mkdir(new_dir, 0755);
  const std::string inner_file = new_dir + "/inner.txt";
  fkcpp::posix::save_file(inner_file, "x");
  threw = false;
  try {
    fkcpp::posix::rmdir(new_dir);  // not empty
  } catch (const posix_error &e) {
    threw = e.error_code() == ENOTEMPTY;
  }
  check(threw, "rmdir on a non-empty directory throws ENOTEMPTY");
  fkcpp::posix::unlink(inner_file);
  fkcpp::posix::rmdir(new_dir);  // clean up after ourselves
}

// ---------------------------------------------------------------------------
void test_locking() {
  const std::string path = workspace_path("locktarget.txt");
  fkcpp::posix::save_file(path, "locked content");

  const file_descriptor first =
      fkcpp::posix::open(path, fkcpp::posix::open_option::read_only);
  const file_descriptor second =
      fkcpp::posix::open(path, fkcpp::posix::open_option::read_only);

  fkcpp::posix::lock(first, lock_mode::exclusive);
  check(!fkcpp::posix::try_lock(second, lock_mode::exclusive),
        "try_lock exclusive fails while another fd holds it");
  check(!fkcpp::posix::try_lock(second, lock_mode::shared),
        "try_lock shared fails while an exclusive lock is held");

  fkcpp::posix::unlock(first);
  check(fkcpp::posix::try_lock(second, lock_mode::exclusive),
        "try_lock succeeds after the holder unlocked");
  fkcpp::posix::unlock(second);

  // Shared locks coexist across descriptors.
  const file_descriptor third =
      fkcpp::posix::open(path, fkcpp::posix::open_option::read_only);
  fkcpp::posix::lock(second, lock_mode::shared);
  fkcpp::posix::lock(third, lock_mode::shared);
  check(true, "two shared locks on different fds coexist");
  fkcpp::posix::unlock(second);
  fkcpp::posix::unlock(third);

  fkcpp::posix::close(first);
  fkcpp::posix::close(second);
  fkcpp::posix::close(third);
}

// ---------------------------------------------------------------------------
void test_sleep() {
  const auto start = std::chrono::steady_clock::now();
  fkcpp::posix::sleep_seconds(0.05);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  const double elapsed_seconds = std::chrono::duration<double>(elapsed).count();
  check(elapsed_seconds >= 0.04, "sleep_seconds waits approximately the time");

  // Negative sleeps zero and must not throw.
  bool threw = false;
  try {
    fkcpp::posix::sleep_seconds(-1.0);
  } catch (const posix_error &) {
    threw = true;
  }
  check(!threw, "negative sleep is a no-op");
}

// ---------------------------------------------------------------------------

}  // namespace

int main() {
  std::cout << "fkcpp::posix file operations tests\n";

  workspace_directory = make_workspace();
  if (workspace_directory.empty()) {
    return 1;  // setup failed; check() already counted the failure
  }

  test_save_load_roundtrip();
  test_load_with_max_length();
  test_save_file_atomic();
  test_append();
  test_existence_and_directories();
  test_file_metadata();
  test_access_checks();
  test_current_directory_and_paths();
  test_filesystem_operations();
  test_locking();
  test_sleep();

  cleanup_workspace();

  if (failures == 0) {
    std::cout << "\nall file operations tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}
