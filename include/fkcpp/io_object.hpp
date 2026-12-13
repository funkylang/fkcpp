#pragma once

//
//  fkcpp::io — event-driven I/O on top of fkcpp::posix.
//
//  The io singleton is private to io_object.cpp; the free functions below
//  are its sole interface (never method calls from application code).
//
//  Design reference: concepts/fkcpp-terminal-design.md, sections 10-11.
//  Events follow Funky's io_events.fky (class hierarchy, event-specific
//  data); jobs follow the TEDI pattern (real objects that are the event
//  ids, opaque to the IO system).
//

#include <any>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <typeindex>
#include <typeinfo>
#include <vector>

#include <fkcpp/posix.hpp> // file_descriptor for the typed API

namespace fkcpp::io {

using fkcpp::posix::file_descriptor; // typed descriptor throughout the API

// ============================================================================
// Job — a unit of asynchronous work (e.g. a file load).
//
// Jobs are real objects and ARE the event id. Applications define their
// own job types as subclasses of io::job and hold their job instances
// themselves (stack-allocated, member variables, containers...). The IO
// system treats jobs as OPAQUE: identity and routing only — it never
// inspects or populates a job. A job may carry its own metadata
// (filename, target window id, ...).
//
// Identity survives copying of the base subobject: each instance is
// stamped with a unique id at construction, operator==/!= compare ids, and
// std::hash hashes the id — so jobs can key hash tables directly.
// ============================================================================

class job {
  public:
    job() : id_(next_id()) {}
    virtual ~job() = default;

    bool operator==(const job &other) const { return id_ == other.id_; }
    bool operator!=(const job &other) const { return id_ != other.id_; }

    // The instance's unique identity (e.g. for logging).
    uint64_t job_id() const { return id_; }

  private:
    static uint64_t next_id() {
      static std::atomic<uint64_t> counter(0);
      return ++counter;
    }

    uint64_t id_;
};

// Implementation bridge — NOT application API. The attach/data/detach
// templates below need singleton access that stays private to
// io_object.cpp; these are the non-template seam they call through.
void attach_impl(int raw_fd, const std::type_info &type, std::any value);
std::any *lookup_impl(int raw_fd, const std::type_info &type);
void detach_impl(int raw_fd, const std::type_info &type);

// ============================================================================
// Events — class hierarchy; each concrete event carries its own data.
//
// get_events() returns them as unique_ptr<event>; the application loop
// dynamic_casts to the types it cares about (TEDI main-loop pattern).
//
// Job-carrying events store a `job_ptr` (not `job`) so the member does not
// shadow the io::job type and trip -Wchanges-meaning under -Werror.
// ============================================================================

class event {
  public:
    virtual ~event() = default;
};

// Data is available on a descriptor (not part of a job).
struct read_event : event {
  file_descriptor fd;
  std::string data;
};

// A queued write completed.
struct write_completed_event : event {
  file_descriptor fd;
};

// A queued write failed; `error` carries the posix_error text.
struct write_failed_event : event {
  file_descriptor fd;
  std::string error;
};

// A job's work completed; for a load_file the accumulated text is in
// `data`. The io system never writes into the job itself — the payload
// travels with the event.
struct job_completed_event : event {
  job *job_ptr; // the job whose work completed (dispatch target)
  std::string data;
};

// A job's work failed (e.g. the file could not be opened); `error`
// carries the reason.
struct job_failed_event : event {
  job *job_ptr; // the job that failed (dispatch target)
  std::string error;
};

} // namespace fkcpp::io

// Identity hashing for io::job (see class doc).
template <>
struct std::hash<fkcpp::io::job> {
  std::size_t operator()(const fkcpp::io::job &j) const {
    return std::hash<uint64_t>()(j.job_id());
  }
};

namespace fkcpp::io {

// ============================================================================
// Public API — the io singleton is private to io_object.cpp; these free
// functions are the only way application code reaches it.
//
// Text parameters take std::string_view: it also accepts const char* and
// std::string. (libstdc++ marks std::string's string_view constructor
// explicit, so passing a string_view to a const std::string& parameter
// would not compile — an explicit string_view overload sidesteps that.)
// ============================================================================

// Queue a write to standard output (flushed on the next get_events() call).
void write(const std::string_view data);

// Queue a write to a specific descriptor.
void write(const file_descriptor &fd, const std::string_view data);

// Flush queued writes, then wait for reads and return the resulting events.
// timeout: seconds; negative blocks until activity.
std::vector<std::unique_ptr<event> > get_events(double timeout = -1.0);

// Register interest in reading from a descriptor (emits read_events).
void start_reading(const file_descriptor &fd);

// Stop monitoring a descriptor for reads.
void stop_reading(const file_descriptor &fd);

// Start reading `path` for `job`: the io system opens the file, monitors
// it, and accumulates the bytes itself (Funky load_buffer pattern). It
// emits job_completed_event{job_ptr, full text} when the read is done (EOF
// or max_length), or job_failed_event{job_ptr, reason} on open/read error.
// `max_length` limits the payload; 0 = no limit. The returned descriptor is
// owned by the io system for the lifetime of the job.
file_descriptor load_file(job *job, const std::string &path,
                          std::size_t max_length = 0);

// Attach application data to a descriptor. Any module may do this; the IO
// system never interprets attached values (jobs stay opaque). Re-attaching
// a type for an fd replaces its previous value in place. The returned
// pointer from data<T>() stays valid until that fd/type is detached or the
// fd stops being monitored.
template <class T>
void attach(const file_descriptor &fd, T value) {
  attach_impl(fd.raw(), typeid(T), std::any(std::move(value)));
}

// The mutable data attached to an fd of type T, or nullptr if none.
template <class T>
T *data(const file_descriptor &fd) {
  return std::any_cast<T>(lookup_impl(fd.raw(), typeid(T)));
}

// Remove the data of type T attached to an fd (if any).
template <class T>
void detach(const file_descriptor &fd) {
  detach_impl(fd.raw(), typeid(T));
}

// Terminal controls (operating on the singleton's own device state).
bool enter_raw_mode();
void exit_raw_mode();
bool is_tty();
void get_terminal_size(int &width_out, int &height_out);

// Logging (goes to stderr).
void log(const std::string &message);

}  // namespace fkcpp::io
