#pragma once

//
//  fkcpp::io — event-driven I/O on top of fkcpp::posix.
//
//  IoObject is a regular object created by the application (convention: one
//  per program, named `io`). All I/O operations are methods on this object.
//  The destructor handles cleanup automatically via RAII.
//
//  Events follow Funky's io_events.fky (class hierarchy, event-specific
//  data); jobs follow the TEDI pattern (real objects that are the event
//  ids, opaque to the IO system).
//

#include <any>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <string_view>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

#include <fkcpp/posix.hpp>            // file_descriptor for the typed API
#include <fkcpp/file_operations.hpp>  // directory_entry for load_directory

// Generated type ID headers (cryptographic hashes, computed at build time)
#include <fkcpp/io/directory_loaded_event.h>
#include <fkcpp/io/read_event.h>
#include <fkcpp/io/write_completed_event.h>
#include <fkcpp/io/write_failed_event.h>
#include <fkcpp/io/job_completed_event.h>
#include <fkcpp/io/job_failed_event.h>
#include <fkcpp/io/key_event.h>
#include <fkcpp/io/mouse_event.h>

namespace fkcpp::term {
struct KeyEvent;  // Forward declaration - defined in keys.hpp
}

namespace fkcpp::io {

using fkcpp::posix::file_descriptor;  // typed descriptor throughout the API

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
  job() : identity(next_id()) {}
  virtual ~job() = default;

  bool operator==(const job &other) const { return identity == other.identity; }
  bool operator!=(const job &other) const { return identity != other.identity; }

  // The instance's unique identity (e.g. for logging).
  uint64_t job_identity() const { return identity; }

 private:
  static uint64_t next_id() {
    static std::atomic<uint64_t> counter(0);
    return ++counter;
  }

  uint64_t identity;
};

// ============================================================================
// Resource — state managed through the IO system's lifetime.
//
// A resource is opaque to the IO system: it is registered for the duration
// of the program (or until released). At shutdown the io object calls
// finalize() on every still-registered resource — in ~IoObject as the safety
// net for early-return/unwinding paths, and in
// attempt_exit inside get_events, where queued writes are drained BEFORE
// finalization and the process terminates only once every resource has been
// finalized.
//
// finalize() must be idempotent: it can run via attempt_exit and later again
// via ~IoObject or the resource's own destructor. It must NOT unregister
// itself — io owns registry removal.
//
// This is the C++ replacement for Funky's register_resource / finalize!
// protocol in io_events.fky: the io object knows nothing about WHAT a
// resource is; a terminal is just "any" resource.
// ============================================================================

class resource {
 public:
  virtual ~resource() = default;

  // Called by the IO system at shutdown — see the block comment above.
  // Must be idempotent and must not unregister itself.
  virtual void finalize() {}
};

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
  // Type identifier for this event (set by concrete event constructors).
  // Applications use this in switch statements for dispatch.
  unsigned __int128 type;

  event() : type(0) {}

  // Protected constructor for derived classes to initialize with their specific
  // type
  explicit event(unsigned __int128 id) : type(id) {}

  virtual ~event() = default;
};

// Data is available on a descriptor (not part of a job).
struct read_event : event {
  // Constructor that calls base class with this event's type
  read_event() : event(read_event_type) {}

  file_descriptor fd;
  std::string data;
};

// A queued write completed.
struct write_completed_event : event {
  // Constructor that calls base class with this event's type
  write_completed_event() : event(write_completed_event_type) {}

  file_descriptor fd;
};

// A queued write failed; `error` carries the posix_error text.
struct write_failed_event : event {
  // Constructor that calls base class with this event's type
  write_failed_event() : event(write_failed_event_type) {}

  file_descriptor fd;
  std::string error;
};

// A job's work completed; for a load_file the accumulated text is in
// `data`. The io system never writes into the job itself — the payload
// travels with the event.
struct job_completed_event : event {
  job *job_ptr;  // the job whose work completed (dispatch target)

  // Constructor that calls base class with this event's type
  job_completed_event() : event(job_completed_event_type), job_ptr(nullptr) {}

  std::string data;
};

// A job's work failed (e.g. the file could not be opened); `error`
// carries the reason.
struct job_failed_event : event {
  job *job_ptr;  // the job that failed (dispatch target)

  // Constructor that calls base class with this event's type
  job_failed_event() : event(job_failed_event_type), job_ptr(nullptr) {}

  std::string error;
};

// A directory load completed; the collected entries travel with the event
// (Funky parity: io/directory's JOB_COMPLETED carries the entry list —
// io.fky's $load_directory). Directory reading CANNOT be event-driven:
// POSIX gives DIR* no readiness semantics (read(2) on a directory fd
// fails), so the io system collects the listing in one synchronous burst
// and queues this event for delivery through the ordinary job protocol —
// applications see the same request/complete shape as load_file and never
// have to know that (Funky hides the same fact behind its job events).
struct directory_loaded_event : event {
  job *job_ptr;  // the job whose directory was loaded (dispatch target)

  // Constructor that calls base class with this event's type
  directory_loaded_event()
      : event(directory_loaded_event_type), job_ptr(nullptr) {}

  std::vector<posix::directory_entry> entries;
};

// A handler callback that receives events and may emit new events.
// Following the Funky pattern: handlers can return a list of events that
// get immediately re-dispatched (e.g., raw READ -> protocol-level events).
using EventHandler =
    std::function<std::vector<std::unique_ptr<event>>(const event &)>;

// ============================================================================
// IoObject — the main I/O object.
//
// Applications create one IoObject per program (by convention, named `io`)
// and use its methods for all I/O operations. The destructor handles cleanup
// automatically via RAII — no explicit exit() call needed.
//
// Usage pattern:
//   using namespace fkcpp;
//
//   int main() {
//     io::IoObject io;
//
//     io.write("Hello");
//     auto events = io.get_events();
//     // ... process events ...
//
//     return 0;  // destructor runs automatically
//   }
// ============================================================================

class IoObject {
 public:
  IoObject();
  ~IoObject();

  // Non-copyable, non-movable (owns internal state)
  IoObject(const IoObject &) = delete;
  IoObject &operator=(const IoObject &) = delete;

  // ------------------------------------------------------------------------
  // Write operations
  // ------------------------------------------------------------------------

  // Queue a write to standard output (flushed on the next get_events() call).
  void write(std::string_view data);

  // Queue a write to a specific descriptor.
  void write(const file_descriptor &fd, std::string_view data);

  // ------------------------------------------------------------------------
  // Event loop
  // ------------------------------------------------------------------------

  // Flush queued writes, then wait for reads and return the resulting events.
  // Uses the timeout configured via set_timeout(); blocks indefinitely if no
  // timeout is set.
  std::vector<std::unique_ptr<event>> get_events();

  // ------------------------------------------------------------------------
  // Timeout configuration
  // ------------------------------------------------------------------------

  // Set an absolute deadline: get_events() will not block beyond this time.
  void set_timeout(std::chrono::system_clock::time_point deadline);

  // Set a relative duration from now: get_events() will not block longer
  // than the specified duration.
  template <typename Rep, typename Period>
  void set_timeout(std::chrono::duration<Rep, Period> duration) {
    set_timeout(std::chrono::system_clock::now() + duration);
  }

  // ------------------------------------------------------------------------
  // Exit handling
  // ------------------------------------------------------------------------

  // Request termination — POST ONLY (settled 2026-12-19: "io.exit
  // should only post an exit request", like io.write posts a write request).
  // Recorded here, acted on by attempt_exit inside get_events(): it delivers
  // all queued writes, finalizes the registered resources once drained, logs
  // the announcement ("exiting" / "ERROR: <error> - exiting") at FIRE time,
  // and only then terminates with the given status. The application's event
  // loop is never left from application code — it keeps pumping.
  // Two immediate acts belong to the request itself: clearing read interest
  // ("stop accepting new work" — a deferred-effect state post, same class as
  // start_reading; without it, input during the drain window could keep
  // feeding queued content and starve the drain gate), and NOTHING ELSE —
  // no I/O happens at post time. Write queues are deliberately retained so
  // attempt_exit delivers them before termination. Funky parity:
  // $std_types::io/exit (io_events.fky:544) — sets the code, empties
  // read_jobs_of, keeps the write queues ("they must be delivered"); the
  // announcement moves from post time to fire time per the ruling above.
  void exit(int status, std::string_view error = {});

  // ------------------------------------------------------------------------
  // Read registration
  // ------------------------------------------------------------------------

  // Register interest in reading from a descriptor (emits read_events).
  void start_reading(const file_descriptor &fd);

  // Stop monitoring a descriptor for reads.
  void stop_reading(const file_descriptor &fd);

  // ------------------------------------------------------------------------
  // File loads
  // ------------------------------------------------------------------------

  // Start reading `path` for `job`: the io system opens the file, monitors
  // it, and accumulates the bytes itself (Funky load_buffer pattern). It
  // emits job_completed_event{job_ptr, full text} when the read is done (EOF
  // or max_length), or job_failed_event{job_ptr, reason} on open/read error.
  // `max_length` limits the payload; 0 = no limit. The returned descriptor is
  // owned by the io system for the lifetime of the job.
  file_descriptor load_file(job *job, const std::string &path,
                            std::size_t max_length = 0);

  // Load a directory listing for `job` (Funky's io/directory parity). The
  // entries are collected SYNCHRONOUSLY — POSIX offers no non-blocking
  // directory read — and a directory_loaded_event carrying them is queued
  // for delivery through the ordinary job protocol; an open/read failure
  // queues a job_failed_event instead (never throws, like load_file).
  // `sorted` mirrors list_directory: deterministic name order by default.
  void load_directory(job *job, const std::string &path, bool sorted = true);

  // ------------------------------------------------------------------------
  // Per-fd data map (renamed for clarity)
  // ------------------------------------------------------------------------

  // Attach application data to a descriptor. Any module may do this; the IO
  // system never interprets attached values (jobs stay opaque). Re-attaching
  // a type for an fd replaces its previous value in place. The returned
  // pointer from retrieve_data<T>() stays valid until that fd/type is detached
  // or the fd stops being monitored.
  template <class T>
  void attach_data(const file_descriptor &fd, T value);

  // Retrieve the data attached to an fd of type T, or nullptr if none.
  template <class T>
  T *retrieve_data(const file_descriptor &fd);

  // Remove the data of type T attached to an fd (if any).
  template <class T>
  void detach_data(const file_descriptor &fd);

  // ------------------------------------------------------------------------
  // Resource management
  // ------------------------------------------------------------------------

  // Register a resource with the IO system: it is tracked for cleanup, but
  // applications manage its lifetime. Unregister explicitly or rely on the
  // destructor calling unregister_resource(). See `io::resource` docs.
  void register_resource(resource *resource);

  // Unregister (remove tracking) this resource now; it must have been
  // registered.
  void unregister_resource(resource *resource);

  // ------------------------------------------------------------------------
  // Utilities
  // ------------------------------------------------------------------------

  // Logging — POST ONLY, like write() and exit(): the formatted message joins
  // the stderr write queue and is delivered in wire order by get_events(),
  // ~IoObject or attempt_exit — never at call time. Funky parity:
  // $std_types::io/log (io_events.fky:434-454) ends with
  // `write self STDERR_FILENO buf`, and io/write queues into write_jobs_of.
  //
  // LEVELS ARE APPLICATION-SPECIFIC (settled 2026-12-25: "log level meaning
  // is app-specific"): the library gates numerically and prints Funky's
  // "[N] " prefix; what the numbers MEAN is the application's to define. A
  // message posts only when `level <= log_level` (lower = more important,
  // Funky's gate). The threshold starts at 0 = SILENT — Funky's proto
  // default: nothing logs until the app enables a level — so existing
  // callers must opt in via enable_logging() to keep their messages.
  //
  // The single-argument form is level 1 (Funky's signature default).
  // Formatting is Funky's verbatim: "[N] " on the first line, continuation
  // lines aligned under it, a trailing newline ensured.
  void log(std::string_view message);

  // The leveled form — see above for the gate and the app-owned meanings.
  void log(int level, std::string_view message);

  // Set the logging threshold: messages with level <= this post (Funky's
  // enable_logging, io_events.fky:421-426, its default level 1).
  void enable_logging(int level = 1);

  // Silence logging — back to the silent default (Funky's disable_logging,
  // io_events.fky:428-431: threshold 0).
  void disable_logging();

  // ------------------------------------------------------------------------
  // Event handlers (TEDI pattern)
  // ------------------------------------------------------------------------

  // Register a handler for events on a specific file descriptor.
  // The handler is called whenever events arrive for that fd.
  void register_handler(const file_descriptor &fd, EventHandler handler);

  // Register a handler filtered to ONE event type (Funky's
  // `register_handlers &io id TYPE = handler`): the handler only sees events
  // whose type matches. This lets library-level transforms (e.g. the
  // terminal's read->key scanner) and application handlers coexist on the
  // same fd — each registered for the type it consumes.
  void register_handler(const file_descriptor &fd, unsigned __int128 type,
                        EventHandler handler);

  // Remove ALL handlers registered for a file descriptor.
  void unregister_handler(const file_descriptor &fd);

  // Funky filter semantics: transform events in place, removing consumed events
  // and keeping survivors. When a handler produces new events, those are
  // recursively re-dispatched through this same function, allowing multi-stage
  // transforms (READ → KEY_PRESS → further processing). Events with no matching
  // handler remain unchanged. If no handlers apply, the vector is left
  // untouched.
  //
  // MUST NOT THROW (house rule, settled 2026-12-19): a handler that throws
  // is caught here, logged to stderr ("ERROR: event handler failed: ..."),
  // and its event consumed — dispatch continues with the next event. The
  // library absorbs its own failures; the application's per-pass try/catch
  // exists for ITS code, not for io internals. (Future option floated: a
  // specific handler_failed_event instead of log-and-consume.)
  void handle_events(std::vector<std::unique_ptr<event>> &events);

 private:
  // ------------------------------------------------------------------------
  // Internal implementation methods
  // ------------------------------------------------------------------------

  void queue_write(const file_descriptor &fd, const std::string &data);
  void queue_job_failed(job *job, const std::string &error);
  void flush_queue();

  // Exit handling: called at BOTH ends of every
  // get_events() pass (Funky's two call sites in io/get_events). Active only
  // when exit was requested; gates finalization on the queued channel being
  // drained, then finalizes all registered resources, delivers whatever they
  // queued, and terminates the process with the requested status.
  void attempt_exit();

  bool is_load_fd(const file_descriptor &fd) const;
  void service_load_read(const file_descriptor &fd);
  void finish_load(const file_descriptor &fd, job *job, std::string payload,
                   bool completed, std::string error = {});

  void attach(int raw_fd, const std::type_index &type, std::any value);
  std::any *lookup(int raw_fd, const std::type_index &type);
  void detach(int raw_fd, const std::type_index &type);
  void clear_fd_data(int raw_fd);

  // ------------------------------------------------------------------------
  // Internal state
  // ------------------------------------------------------------------------

  // Resources registered with io (no ownership; applications manage lifetime).
  std::vector<resource *> resources;

  // Pending writes, flushed in order on each get_events() pass.
  std::vector<std::pair<file_descriptor, std::string>> write_queue;

  // Descriptors we're reading from (emit read_event on data).
  std::vector<file_descriptor> read_fds;

  // In-flight file loads: fd is io-owned; bytes accumulate in `buffer`
  // until EOF or max_length, then a job event goes out.
  struct LoadContext {
    job *job_ptr;  // the job this load is working for
    file_descriptor fd;
    std::string buffer;
    std::size_t max_length;  // 0 = no limit
  };
  std::vector<LoadContext> loads;

  // Job events completed out of band (load_file open errors, and load
  // completions finishing during the read phase); drained at the end of
  // get_events() so same-pass load results are not delayed.
  std::vector<std::unique_ptr<event>> queued_events;

  // Per-fd typed data, keyed by raw fd number then type (the C++
  // replacement for Funky's per-fd maps + open classes). Values live in
  // a list so pointers handed out by lookup() stay stable across other
  // attaches; only detach/stop_reading/finish_load invalidate them.
  std::list<std::any> fd_data_values;
  std::unordered_map<
      int, std::unordered_map<std::type_index, std::list<std::any>::iterator>>
      fd_data_index;

  // Per-fd event handlers (TEDI pattern) — a list per fd because
  // multiple type-filtered handlers can coexist.
  struct HandlerEntry {
    unsigned __int128 type;  // 0 = match any type
    EventHandler handler;
  };
  std::unordered_map<file_descriptor, std::vector<HandlerEntry>> handlers;

  // Timeout configuration: absolute deadline for get_events().
  // Default: system_clock::time_point() (epoch) means "no timeout" (block
  // indefinitely).
  std::chrono::system_clock::time_point timeout;

  // Exit state: set by exit() (POST ONLY), consumed
  // by attempt_exit inside get_events(). exit_error carries the error text
  // until the announcement is logged at fire time.
  bool exit_requested = false;
  int exit_code = 0;
  std::string exit_error;

  // Logging threshold (Funky's log_level_of): a message posts when its
  // level <= this. 0 = silent — Funky's proto default until the app calls
  // enable_logging. The level meanings are the application's (settled
  // 2026-12-25); the library only gates and prefixes.
  int log_level = 0;
};

// ============================================================================
// Template method implementations (must be inline in header)
// ============================================================================

template <class T>
void IoObject::attach_data(const file_descriptor &fd, T value) {
  attach(fd.raw(), typeid(T), std::any(std::move(value)));
}

template <class T>
T *IoObject::retrieve_data(const file_descriptor &fd) {
  return std::any_cast<T>(lookup(fd.raw(), typeid(T)));
}

template <class T>
void IoObject::detach_data(const file_descriptor &fd) {
  detach(fd.raw(), typeid(T));
}

}  // namespace fkcpp::io

// Identity hashing for io::job (see class doc).
template <>
struct std::hash<fkcpp::io::job> {
  std::size_t operator()(const fkcpp::io::job &j) const {
    return std::hash<uint64_t>()(j.job_identity());
  }
};