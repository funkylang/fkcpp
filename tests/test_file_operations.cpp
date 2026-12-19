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
