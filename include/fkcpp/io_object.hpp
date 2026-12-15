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
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <vector>

#include <fkcpp/posix.hpp> // file_descriptor for the typed API

// Generated type ID headers (cryptographic hashes, computed at build time)
#include <fkcpp/io/read_event.h>
#include <fkcpp/io/write_completed_event.h>
#include <fkcpp/io/write_failed_event.h>
#include <fkcpp/io/job_completed_event.h>
#include <fkcpp/io/job_failed_event.h>
#include <fkcpp/io/key_event.h>
#include <fkcpp/keys.hpp>

namespace fkcpp::io {

using fkcpp::posix::file_descriptor; // typed descriptor throughout the API
using term::KeyEvent;                // key event data (from terminal layer)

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

// ============================================================================
// Resource — state managed through the IO system's lifetime.
//
// A resource is opaque to the IO system: it is registered for the duration
// of the program (or until released) and FINALIZED when the io object goes.
// Finalization = destruction, so the resource performs its cleanup (device
// restore, queued output, ...) in its own destructor. The io object
// finalizes all still-registered resources BEFORE it itself goes away —
// while it is still usable for queued writes.
//
// This is the C++ replacement for Funky's register_resource / finalize!
// protocol in io_events.fky: the io object knows nothing about WHAT a
// resource is; a terminal is just "any" resource (design doc section 11).
// ============================================================================

class resource {
  public:
    virtual ~resource() = default;
};

// Implementation bridge — NOT application API. The attach/data/detach
// templates below need singleton access that stays private to
// io_object.cpp; these are the non-template seam they call through.
void attach_impl(int raw_fd, const std::type_info &type, std::any value);
std::any *lookup_impl(int raw_fd, const std::type_info &type);
void detach_impl(int raw_fd, const std::type_info &type);

// Implementation bridge — NOT application API. Resource ownership stays
// with the io singleton (private to io_object.cpp); layer code uses these.
void register_resource_impl(std::unique_ptr<resource> resource);
void release_resource_impl(resource *resource);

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
    unsigned __int128 type_id;

    event() : type_id(0) {}
    
    // Protected constructor for derived classes to initialize with their specific type_id
    explicit event(unsigned __int128 id) : type_id(id) {}

    virtual ~event() = default;
};

// Data is available on a descriptor (not part of a job).
struct read_event : event {
  // Constructor that calls base class with this event's type_id
  read_event() : event(read_event_type_id) {}
  
  file_descriptor fd;
  std::string data;
};

// A queued write completed.
struct write_completed_event : event {
  // Constructor that calls base class with this event's type_id
  write_completed_event() : event(write_completed_event_type_id) {}
  
  file_descriptor fd;
};

// A queued write failed; `error` carries the posix_error text.
struct write_failed_event : event {
  // Constructor that calls base class with this event's type_id
  write_failed_event() : event(write_failed_event_type_id) {}
  
  file_descriptor fd;
  std::string error;
};

// A job's work completed; for a load_file the accumulated text is in
// `data`. The io system never writes into the job itself — the payload
// travels with the event.
struct job_completed_event : event {
  job *job_ptr; // the job whose work completed (dispatch target)

  // Constructor that calls base class with this event's type_id
  job_completed_event() : event(job_completed_event_type_id), job_ptr(nullptr) {}
  
  std::string data;
};

// A job's work failed (e.g. the file could not be opened); `error`
// carries the reason.
struct job_failed_event : event {
  job *job_ptr; // the job that failed (dispatch target)

  // Constructor that calls base class with this event's type_id
  job_failed_event() : event(job_failed_event_type_id), job_ptr(nullptr) {}
  
  std::string error;
};

// A key was pressed (emitted by a library-level READ transform, e.g. the
// terminal's key scanner). This is a higher-level event that abstracts away
// raw byte scanning; the fd records where the key came from so dispatch can
// route it like any other event.
struct key_event : event {
  file_descriptor fd; // the descriptor the key bytes arrived on
  term::KeyEvent key; // the parsed key

  // Constructor that calls base class with this event's type_id
  key_event() : event(key_event_type_id), fd(posix::invalid_fd) {}

  key_event(const file_descriptor& source, const term::KeyEvent& k)
    : event(key_event_type_id), fd(source), key(k) {}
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

// Register a resource with the IO system: it is tracked for cleanup, but
// applications manage its lifetime. Unregister explicitly or rely on the
// destructor calling unregister_resource(). See `io::resource` docs.
void register_resource(resource *resource);

// Unregister (remove tracking) this resource now; it must have been registered.
void unregister_resource(resource *resource);

// Logging (goes to stderr).
void log(const std::string &message);

// Exit the program with the given status code. Initiates delayed finalization
// of the io-object, which delivers all pending output and releases resources
// before calling ::exit(). Use this instead of returning from main or calling
// exit() directly to ensure proper cleanup.
[[noreturn]] void exit(int status);

// ============================================================================
// Event Handlers (TEDI pattern) — dispatch events to application callbacks.
//
// Applications register handlers for specific file descriptors; handle_events()
// processes I/O and dispatches events to the appropriate handlers. This keeps
// main loops simple: register handlers once, then just call handle_events().
// ============================================================================

// A handler callback that receives events and may emit new events.
// Following the Funky pattern: handlers can return a list of events that
// get immediately re-dispatched (e.g., raw READ -> protocol-level events).
using EventHandler = std::function<std::vector<std::unique_ptr<event>>(const event&)>;

// Register a handler for events on a specific file descriptor.
// The handler is called whenever events arrive for that fd.
void register_handler(const file_descriptor& fd, EventHandler handler);

// Register a handler filtered to ONE event type (Funky's
// `register_handlers &io id TYPE = handler`): the handler only sees events
// whose type_id matches. This lets library-level transforms (e.g. the
// terminal's read->key scanner) and application handlers coexist on the
// same fd — each registered for the type it consumes.
void register_handler(const file_descriptor& fd,
                      unsigned __int128 type_id,
                      EventHandler handler);

// Remove ALL handlers registered for a file descriptor.
void unregister_handler(const file_descriptor& fd);

// Funky filter semantics: take a vector of events, run registered transforms
// (handlers), and return the SURVIVORS — events not consumed by any handler.
// When a handler produces new events, those are recursively re-dispatched
// through this same function, allowing multi-stage transforms (READ →
// KEY_PRESS → further processing). Events with no matching handler pass
// through to the returned list. Applications iterate over the survivors and
// handle high-level events directly (no register_handler for those).
std::vector<std::unique_ptr<event>> handle_events(
    std::vector<std::unique_ptr<event>> events);

}  // namespace fkcpp::io
