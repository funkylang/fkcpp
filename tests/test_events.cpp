//
//  Tests for fkcpp::io events and jobs (the 2026-12-13 agreed design).
//
//  Covers: the event class hierarchy + dynamic_cast dispatch, load_file
//  with io-side accumulation (Funky load_buffer pattern), max_length,
//  job_failed on open error, job hashability, and the per-fd attach /
//  data / detach map including pointer stability.
//

#include <fkcpp/io_object.hpp>
#include <fkcpp/posix.hpp>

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

// Collect job events until one of interest arrives (or timeout).
struct job_outcome {
  bool completed = false;
  bool failed = false;
  std::string data;
  std::string error;
  bool event_seen = false;
};

job_outcome run_until_job_event(fkcpp::io::job *job, double timeout = 5.0) {
  job_outcome out;
  double elapsed = 0.0;
  while (elapsed < timeout) {
    auto events = fkcpp::io::get_events(0.1);
    elapsed += 0.1;
    for (const auto &ev : events) {
      if (auto *jc = dynamic_cast<fkcpp::io::job_completed_event *>(ev.get())) {
        if (jc->job_ptr == job) {
          out.completed = true;
          out.data = jc->data;
          out.event_seen = true;
        }
      } else if (auto *jf =
                   dynamic_cast<fkcpp::io::job_failed_event *>(ev.get())) {
        if (jf->job_ptr == job) {
          out.failed = true;
          out.error = jf->error;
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

  auto fd = fkcpp::io::load_file(&job, path);
  check(fd.valid(), "load_file opens and returns a valid descriptor");

  job_outcome out = run_until_job_event(&job);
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

  fkcpp::io::load_file(&job, path, 6);

  job_outcome out = run_until_job_event(&job);
  check(out.completed, "max_length load completes");
  check(out.data == "012345", "payload truncated to max_length");
}

// A file that does not exist: load_file must not throw; the job receives a
// job_failed_event with the reason.
void test_load_file_missing_fails() {
  test_job job;

  auto fd = fkcpp::io::load_file(&job, "/tmp/fkcpp_does_not_exist_42.txt");
  check(!fd.valid(), "open failure returns an invalid descriptor");

  job_outcome out = run_until_job_event(&job);
  check(out.failed, "missing file emits job_failed_event for its job");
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

// The per-fd attach<T>/data<T>/detach<T> map: independent types per fd,
// replacement in place, and stable pointers across other attaches.
void test_fd_data_map() {
  using fkcpp::io::attach;
  using fkcpp::io::detach;
  using fkcpp::io::data;

  const auto fd = fkcpp::posix::stdin_fd; // any fd works; we never read it

  check(data<int>(fd) == nullptr, "no data attached yet -> nullptr");

  attach<int>(fd, 42);
  attach<std::string>(fd, "hello");
  check(data<int>(fd) && *data<int>(fd) == 42, "attached int retrievable");
  check(data<std::string>(fd) && *data<std::string>(fd) == "hello",
        "a second type on the same fd is independent");

  // Replacement keeps any existing pointer valid (in-place).
  auto *stable = data<int>(fd);
  attach<int>(fd, 43);
  check(stable && *stable == 43, "re-attach replaces in place; pointer valid");
  check(*data<int>(fd) == 43, "replacement visible via a fresh lookup");

  // Unrelated attaches elsewhere do not disturb it.
  attach<double>(fkcpp::posix::stdout_fd, 1.5);
  check(stable && *stable == 43,
        "unrelated attach does not invalidate an existing pointer");

  detach<int>(fd);
  check(data<int>(fd) == nullptr, "detach removes that type only");
  check(data<std::string>(fd) != nullptr, "other types survive the detach");

  // Clean up so nothing leaks into later tests.
  detach<std::string>(fd);
  detach<double>(fkcpp::posix::stdout_fd);
}

} // namespace

int main() {
  std::cout << "fkcpp::io events & jobs tests\n";
  test_load_file_completes();
  test_load_file_max_length();
  test_load_file_missing_fails();
  test_job_identity();
  test_fd_data_map();

  if (failures == 0) {
    std::cout << "\nall events/jobs tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}
