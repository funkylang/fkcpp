//
//  Tests for fkcpp::io events and jobs (the 2026-12-13 agreed design,
//  migrated to the regular-object IoObject API of 2026-12-15).
//
//  Covers: the event class hierarchy + dynamic_cast dispatch, load_file
//  with io-side accumulation (Funky load_buffer pattern), max_length,
//  job_failed on open error, load_directory with synchronous collection
//  delivered through the job protocol (Funky io/directory parity), job
//  hashability, and the per-fd attach_data / retrieve_data / detach_data
//  map including pointer stability.
//

#include <fkcpp/io_object.hpp>
#include <fkcpp/posix.hpp>

#include <sys/stat.h>  // ::mkdir for the directory fixtures

#include <algorithm>
#include <chrono>
#include <cstdio>  // std::remove for fixture cleanup
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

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

// A test job: carries metadata, receives no events directly — dispatch is
// the application's job (TEDI pattern).
class test_job : public fkcpp::io::job {
 public:
  std::string metadata;

  test_job() = default;
  explicit test_job(std::string meta_in) : metadata(std::move(meta_in)) {}
};

// A recording resource: counts finalize() calls (the shutdown hook of
// design doc section 13).
class recording_resource : public fkcpp::io::resource {
 public:
  int finalize_calls = 0;

  void finalize() override { ++finalize_calls; }
};

// Collect job events until one of interest arrives (or timeout).
struct job_outcome {
  bool completed = false;
  bool failed = false;
  std::string data;
  std::string error;
  std::vector<fkcpp::posix::directory_entry> entries;  // directory payload
  bool event_seen = false;
};

job_outcome run_until_job_event(fkcpp::io::IoObject &io, fkcpp::io::job *job,
                                double timeout = 5.0) {
  job_outcome out;
  double elapsed = 0.0;
  while (elapsed < timeout) {
    // Per-call wait bound: set_timeout is an absolute deadline, so it is
    // refreshed each pass to keep the ~100 ms pacing of get_events(0.1).
    io.set_timeout(std::chrono::milliseconds(100));
    auto events = io.get_events();
    elapsed += 0.1;
    for (const auto &current_event : events) {
      if (auto *completed_job = dynamic_cast<fkcpp::io::job_completed_event *>(
              current_event.get())) {
        if (completed_job->job_ptr == job) {
          out.completed = true;
          out.data = completed_job->data;
          out.event_seen = true;
        }
      } else if (auto *failed_job = dynamic_cast<fkcpp::io::job_failed_event *>(
                     current_event.get())) {
        if (failed_job->job_ptr == job) {
          out.failed = true;
          out.error = failed_job->error;
          out.event_seen = true;
        }
      } else if (auto *loaded_directory =
                     dynamic_cast<fkcpp::io::directory_loaded_event *>(
                         current_event.get())) {
        if (loaded_directory->job_ptr == job) {
          out.completed = true;
          out.entries = loaded_directory->entries;
          out.event_seen = true;
        }
      }
    }
    if (out.event_seen) {
      break;
    }
  }
  return out;
}

// Write a temporary file, return its path.
std::string make_temp_file(const std::string &name, const std::string &text) {
  std::ofstream f(name, std::ios::binary | std::ios::trunc);
  f << text;
  f.close();
  return name;
}

// ---------------------------------------------------------------------------
// load_file: io opens the file, accumulates the bytes itself, and emits a
// job_completed_event carrying the full text. The app never sees read
// events for the load fd.
void test_load_file_completes() {
  const std::string path = make_temp_file("/tmp/fkcpp_test_io_load.txt",
                                          "the quick brown fox\njumps.\n");
  test_job job("window-3");
  fkcpp::io::IoObject io;

  auto fd = io.load_file(&job, path);
  check(fd.valid(), "load_file opens and returns a valid descriptor");

  job_outcome out = run_until_job_event(io, &job);
  check(out.completed, "load emits job_completed_event for its job");
  check(out.data == "the quick brown fox\njumps.\n",
        "job completion carries the full accumulated text");
}

// max_length: the payload is truncated to the requested size (Funky
// behavior), not buffered past it.
void test_load_file_max_length() {
  const std::string path =
      make_temp_file("/tmp/fkcpp_test_io_load_ml.txt", "0123456789ABCDEF");
  test_job job;
  fkcpp::io::IoObject io;

  io.load_file(&job, path, 6);

  job_outcome out = run_until_job_event(io, &job);
  check(out.completed, "max_length load completes");
  check(out.data == "012345", "payload truncated to max_length");
}

// A file that does not exist: load_file must not throw; the job receives a
// job_failed_event with the reason.
void test_load_file_missing_fails() {
  test_job job;
  fkcpp::io::IoObject io;

  auto fd = io.load_file(&job, "/tmp/fkcpp_does_not_exist_42.txt");
  check(!fd.valid(), "open failure returns an invalid descriptor");

  job_outcome out = run_until_job_event(io, &job);
  check(out.failed, "missing file emits job_failed_event for its job");
}

// load_directory: the io system collects the listing in one synchronous
// burst (POSIX has no non-blocking directory read) and delivers it through
// the ordinary job protocol — a directory_loaded_event carrying the entries
// for the requesting job (Funky's io/directory JOB_COMPLETED parity).
void test_load_directory_completes() {
  const std::string directory = "/tmp/fkcpp_test_io_dir_load";
  ::mkdir(directory.c_str(), 0755);
  make_temp_file(directory + "/alpha.txt", "a");
  make_temp_file(directory + "/beta.txt", "b");
  const std::string subdir = directory + "/subdir";
  ::mkdir(subdir.c_str(), 0755);

  test_job job("viewer-1");
  fkcpp::io::IoObject io;
  io.load_directory(&job, directory);

  job_outcome out = run_until_job_event(io, &job);
  check(out.completed, "load_directory delivers its event for the job");

  std::vector<std::string> names;
  bool subdir_flagged = false;
  bool dots_excluded = true;
  for (const auto &entry : out.entries) {
    names.push_back(entry.name);
    if (entry.name == "subdir") {
      subdir_flagged = entry.is_directory;
    }
    if (entry.name == "." || entry.name == "..") {
      dots_excluded = false;
    }
  }
  check(names.size() == 3, "the event carries exactly the directory contents");
  check(std::is_sorted(names.begin(), names.end()),
        "entries arrive sorted by name (deterministic default)");
  check(subdir_flagged, "the subdirectory entry is flagged as a directory");
  check(dots_excluded, ". and .. are excluded");

  std::remove((directory + "/alpha.txt").c_str());
  std::remove((directory + "/beta.txt").c_str());
  ::rmdir(subdir.c_str());
  ::rmdir(directory.c_str());
}

// A directory that does not exist: load_directory must not throw; the job
// receives a job_failed_event with the reason — the same failure shape as
// load_file.
void test_load_directory_missing_fails() {
  test_job job;
  fkcpp::io::IoObject io;
  io.load_directory(&job, "/tmp/fkcpp_does_not_exist_43");

  job_outcome out = run_until_job_event(io, &job);
  check(out.failed, "missing directory emits job_failed_event for its job");
}

// Job identity: operator==/!= and std::hash so jobs can key tables, with
// identity surviving a base-class copy (slicing).
void test_job_identity() {
  test_job a, b;
  check(a == a && a != b, "job identity operators");
  check(std::hash<fkcpp::io::job>()(a) != std::hash<fkcpp::io::job>()(b),
        "std::hash distinguishes distinct jobs");

  // A hash table keyed by job works: table[a] finds its own entry even
  // though the stored key is a base-class copy (a different object) —
  // identity comes from the id, not the address. With size() == 1 we know
  // the lookup hit the inserted entry instead of creating a second one.
  std::unordered_map<fkcpp::io::job, int> table;
  table[a] = 1;
  table[b] = 2;
  check(table.size() == 2 && table[a] == 1 && table[b] == 2,
        "jobs key a hash table by identity (slice-safe)");
}

// The per-fd attach_data<T>/retrieve_data<T>/detach_data<T> map:
// independent types per fd, replacement in place, and stable pointers
// across other attaches.
void test_fd_data_map() {
  fkcpp::io::IoObject io;
  const auto fd = fkcpp::posix::STDIN_FD;  // any fd works; we never read it

  check(io.retrieve_data<int>(fd) == nullptr,
        "no data attached yet -> nullptr");

  io.attach_data<int>(fd, 42);
  io.attach_data<std::string>(fd, "hello");
  check(io.retrieve_data<int>(fd) && *io.retrieve_data<int>(fd) == 42,
        "attached int retrievable");
  check(io.retrieve_data<std::string>(fd) &&
            *io.retrieve_data<std::string>(fd) == "hello",
        "a second type on the same fd is independent");

  // Replacement keeps any existing pointer valid (in-place).
  auto *stable = io.retrieve_data<int>(fd);
  io.attach_data<int>(fd, 43);
  check(stable && *stable == 43, "re-attach replaces in place; pointer valid");
  check(*io.retrieve_data<int>(fd) == 43,
        "replacement visible via a fresh lookup");

  // Unrelated attaches elsewhere do not disturb it.
  io.attach_data<double>(fkcpp::posix::STDOUT_FD, 1.5);
  check(stable && *stable == 43,
        "unrelated attach does not invalidate an existing pointer");

  io.detach_data<int>(fd);
  check(io.retrieve_data<int>(fd) == nullptr, "detach removes that type only");
  check(io.retrieve_data<std::string>(fd) != nullptr,
        "other types survive the detach");

  // Clean up so nothing leaks into later tests.
  io.detach_data<std::string>(fd);
  io.detach_data<double>(fkcpp::posix::STDOUT_FD);
}

// The shutdown hook: ~IoObject finalizes every registered resource exactly
// once; unregistered resources are not finalized at all.
void test_resource_finalize_hook() {
  recording_resource first;
  recording_resource second;

  // Scope exit runs ~IoObject — with both resources still registered.
  {
    fkcpp::io::IoObject io;
    io.register_resource(&first);
    io.register_resource(&second);
    check(first.finalize_calls == 0 && second.finalize_calls == 0,
          "resources not finalized while the io object is alive");
  }
  check(first.finalize_calls == 1,
        "~IoObject finalizes the first resource once");
  check(second.finalize_calls == 1,
        "~IoObject finalizes the second resource once");

  // Unregister removes tracking before shutdown.
  recording_resource untracked;
  {
    fkcpp::io::IoObject io;
    io.register_resource(&untracked);
    io.unregister_resource(&untracked);
  }
  check(untracked.finalize_calls == 0,
        "unregistered resource is not finalized at shutdown");
}

}  // namespace

int main() {
  std::cout << "fkcpp::io events & jobs tests\n";
  test_load_file_completes();
  test_load_file_max_length();
  test_load_file_missing_fails();
  test_load_directory_completes();
  test_load_directory_missing_fails();
  test_job_identity();
  test_fd_data_map();
  test_resource_finalize_hook();

  if (failures == 0) {
    std::cout << "\nall events/jobs tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}