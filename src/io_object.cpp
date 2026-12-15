//
//  fkcpp::io — implementation. The singleton is declared here only; the
//  public free functions in fkcpp/io_object.hpp are its sole interface.
//  All raw POSIX goes through fkcpp::posix (the base layer).
//

#include <fkcpp/io_object.hpp>

#include <cstdlib> // getenv, atoi, exit
#include <list>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fkcpp::io {

// The io layer builds on posix: its types are used unqualified below.
using fkcpp::posix::file_descriptor;
using fkcpp::posix::invalid_fd;
using fkcpp::posix::open_option;
using fkcpp::posix::pselect_result;
using fkcpp::posix::posix_error;
using fkcpp::posix::stderr_fd;
using fkcpp::posix::stdin_fd;
using fkcpp::posix::stdout_fd;
using fkcpp::posix::terminal_attributes;

// ============================================================================
// IoObject (internal, not exposed in the header)
// ============================================================================

class IoObject {
  public:
    IoObject();
    ~IoObject();

    IoObject(const IoObject &) = delete;
    IoObject &operator=(const IoObject &) = delete;

    // Write operations (queue data, flushed by get_events()).
    void queue_write(const file_descriptor &fd, const std::string &data);

    // Read registration.
    void start_reading(const file_descriptor &fd);
    void stop_reading(const file_descriptor &fd);

    // File loads (Funky load_buffer pattern): io owns the fd, accumulates
    // the bytes, and emits job events when done.
    file_descriptor load_file(job *job, const std::string &path,
                              std::size_t max_length);
    void queue_job_failed(job *job, const std::string &error);

    // Execute I/O and return events (ownership transferred).
    std::vector<std::unique_ptr<event> > get_events(double timeout);

    // Per-fd typed data map (the attach<T>/data<T>/detach<T> seam).
    void attach(int raw_fd, const std::type_index &type, std::any value);
    // Non-const: hands out mutable access into internal storage.
    std::any *lookup(int raw_fd, const std::type_index &type);
    void detach(int raw_fd, const std::type_index &type);
    // Drop all attached data for an fd (used when monitoring stops).
    void clear_fd_data(int raw_fd);

    // Terminal controls - no ownership, applications manage lifetime.
    void register_resource(resource *resource);
    void unregister_resource(resource *resource);
    // Deliver the queued writes now (synchronous; best effort).
    void flush_queue();

    // Initiate delayed finalization - called by io::exit().
    void initiate_exit();

    // Event handlers (TEDI pattern). Multiple handlers may coexist on one
    // fd, each optionally filtered to ONE event type (Funky's
    // register_handlers &io id TYPE = handler): library transforms and
    // application handlers live side by side.
    struct HandlerEntry {
      unsigned __int128 type_id; // 0 = match any type
      EventHandler handler;
    };
    void register_handler(const file_descriptor &fd, EventHandler handler);
    void register_handler(const file_descriptor &fd,
                          unsigned __int128 type_id, EventHandler handler);
    void unregister_handler(const file_descriptor &fd);
    
    // Funky filter semantics: transform events in place, removing consumed
    // events and keeping survivors. When a handler produces new events, those
    // are recursively re-dispatched through this same function. Events with no
    // matching handler remain in the vector unchanged.
    void handle_events(std::vector<std::unique_ptr<event>>& events);

    // Utilities.
    void log(const std::string &message);

    // Resources registered with io (no ownership; applications manage lifetime).
    std::vector<resource*> resources_;

    // Pending writes, flushed in order on each get_events() pass.
    std::vector<std::pair<file_descriptor, std::string> > write_queue;

    // Descriptors we're reading from (emit read_event on data).
    std::vector<file_descriptor> read_fds;

    // In-flight file loads: fd is io-owned; bytes accumulate in `buffer`
    // until EOF or max_length, then a job event goes out.
    struct LoadContext {
      job *job_ptr; // the job this load is working for
      file_descriptor fd;
      std::string buffer;
      std::size_t max_length; // 0 = no limit
    };
    std::vector<LoadContext> loads_;

    // Job events completed out of band (load_file open errors, and load
    // completions finishing during the read phase); drained at the end of
    // get_events() so same-pass load results are not delayed.
    std::vector<std::unique_ptr<event> > queued_events;

    // Per-fd typed data, keyed by raw fd number then type (the C++
    // replacement for Funky's per-fd maps + open classes). Values live in
    // a list so pointers handed out by lookup() stay stable across other
    // attaches; only detach/stop_reading/finish_load invalidate them.
    std::list<std::any> fd_data_values_;
    std::unordered_map<
      int, std::unordered_map<std::type_index,
                              std::list<std::any>::iterator> >
    fd_data_index_;

    // Per-fd event handlers (TEDI pattern) — a list per fd because
    // multiple type-filtered handlers can coexist (see HandlerEntry).
    std::unordered_map<file_descriptor, std::vector<HandlerEntry> > handlers_;

    bool is_load_fd(const file_descriptor &fd) const;
    void service_load_read(const file_descriptor &fd);
    void finish_load(const file_descriptor &fd, job *job, std::string payload,
                     bool completed, std::string error = {});
};

namespace {

// The singleton: lives in io.cpp only.
IoObject io_instance;

} // namespace

IoObject::IoObject() {}

IoObject::~IoObject() {
  // Shutdown order (agreed protocol, design doc section 11):
  // 1) deliver all pending writes (while device state still applies),
  // 2) finalize the registered resources — their destructors may queue
  //    more output (e.g. terminal restore sequences) while the io object
  //    is still usable,
  // 3) deliver that finalization output.
  // Best effort: the process is usually exiting at this point, and
  // throwing would terminate it.
  flush_queue();
  resources_.clear();
  flush_queue();
  for (auto &load : loads_) {
    try {
      posix::close(load.fd);
    } catch (const posix_error &) {
    }
  }
  loads_.clear();
}

void IoObject::register_resource(resource *resource) {
  resources_.push_back(resource);
}

void IoObject::unregister_resource(resource *resource) {
  for (auto it = resources_.begin(); it != resources_.end(); ++it) {
    if (*it == resource) {
      resources_.erase(it);
      return;
    }
  }
}

void IoObject::register_handler(const file_descriptor &fd, EventHandler handler) {
  handlers_[fd].push_back(HandlerEntry{0, std::move(handler)});
}

void IoObject::register_handler(const file_descriptor &fd,
                                unsigned __int128 type_id, EventHandler handler) {
  handlers_[fd].push_back(HandlerEntry{type_id, std::move(handler)});
}

void IoObject::unregister_handler(const file_descriptor &fd) {
  handlers_.erase(fd);
}

// Extract the routing fd from an event via type_id dispatch (key_event
// carries its source fd; job events carry none).
namespace {

file_descriptor event_fd(const event &ev) {
  switch (ev.type_id) {
    case read_event_type_id:
      return static_cast<const read_event *>(&ev)->fd;
    case write_completed_event_type_id:
      return static_cast<const write_completed_event *>(&ev)->fd;
    case write_failed_event_type_id:
      return static_cast<const write_failed_event *>(&ev)->fd;
    case key_event_type_id:
      return static_cast<const key_event *>(&ev)->fd;
    default:
      return posix::invalid_fd;
  }
}

} // namespace

// Funky filter semantics: transform events in place, removing consumed
// events and keeping survivors. When a handler produces new events, those
// are recursively re-dispatched through this same function — allowing
// multi-stage transforms (READ → KEY_PRESS → further processing). Events
// with no matching handler remain unchanged. If no handlers apply, the
// vector is left untouched.
void IoObject::handle_events(std::vector<std::unique_ptr<event>>& events) {
  if (events.empty()) return;

  std::vector<std::unique_ptr<event>> survivors;
  survivors.reserve(events.size());

  for (auto& ev_ptr : events) {
    const event& ev = *ev_ptr;
    file_descriptor fd = event_fd(ev);
    
    // No fd or no handlers registered → keep unchanged.
    if (!fd.valid()) {
      survivors.push_back(std::move(ev_ptr));
      continue;
    }

    auto it = handlers_.find(fd);
    if (it == handlers_.end()) {
      survivors.push_back(std::move(ev_ptr));
      continue;
    }

    // Look for a handler matching this event's type.
    bool consumed = false;
    std::vector<std::unique_ptr<event>> produced;
    
    for (const auto& entry : it->second) {
      if (entry.type_id != 0 && entry.type_id != ev.type_id) continue;
      
      // Handler found — call it and collect any produced events.
      auto fresh_events = entry.handler(ev);
      for (auto& fresh : fresh_events) {
        produced.push_back(std::move(fresh));
      }
      consumed = true;  // handler exists for this type → event is consumed
      break;  // Funky uses one handler per (id, type); stop at first match
    }

    if (!consumed) {
      // No handler matched → keep unchanged.
      survivors.push_back(std::move(ev_ptr));
    } else if (!produced.empty()) {
      // Handler produced events → recursively re-dispatch them and append
      // the results to survivors (they may themselves be consumed or pass
      // through further transforms).
      handle_events(produced);
      for (auto& ev : produced) {
        survivors.push_back(std::move(ev));
      }
    }
    // If consumed but produced nothing → event is eaten, not kept.
  }

  events = std::move(survivors);
}

void IoObject::flush_queue() {
  for (auto &[fd, data] : write_queue) {
    try {
      posix::write(fd, data);
    } catch (const posix_error &) {
      // Undeliverable output on the way out: nothing left to tell anyone.
    }
  }
  write_queue.clear();
}

void IoObject::initiate_exit() {
  // Finalization order:
  // 1) Deliver all pending writes
  // 2) Finalize resources (their destructors may queue more output)
  // 3) Deliver that finalization output
  flush_queue();
  resources_.clear();
  flush_queue();

  // Close any in-flight loads
  for (auto &load : loads_) {
    try {
      posix::close(load.fd);
    } catch (const posix_error &) {
      // Best effort cleanup
    }
  }
  loads_.clear();
}

// ============================================================================
// Write operations
// ============================================================================

void IoObject::queue_write(const file_descriptor &fd, const std::string &data) {
  write_queue.emplace_back(fd, data);
}

// ============================================================================
// Read registration
// ============================================================================

namespace {

bool fd_list_contains(const std::vector<file_descriptor> &list,
                      const file_descriptor &fd) {
  for (const auto &existing : list) {
    if (existing == fd) {
      return true;
    }
  }
  return false;
}

} // namespace

void IoObject::start_reading(const file_descriptor &fd) {
  if (!fd_list_contains(read_fds, fd)) {
    read_fds.push_back(fd);
  }
}

// Remove an fd from monitoring. Also drops its per-fd attached data: fd
// numbers get reused by the OS, so stale attachments would leak into a new
// descriptor's meaning (Funky deregisters its per-fd state the same way).
void IoObject::stop_reading(const file_descriptor &fd) {
  for (auto it = read_fds.begin(); it != read_fds.end(); ++it) {
    if (*it == fd) {
      read_fds.erase(it);
      break;
    }
  }
  clear_fd_data(fd.raw());
}

// ============================================================================
// File loads
// ============================================================================

file_descriptor IoObject::load_file(job *job, const std::string &path,
                                    std::size_t max_length) {
  const file_descriptor fd = posix::open(path, open_option::read_only);
  loads_.push_back(LoadContext{job, fd, "", max_length});
  return fd;
}

void IoObject::queue_job_failed(job *job, const std::string &error) {
  auto ev = std::make_unique<job_failed_event>();
  ev->job_ptr = job;
  ev->error = error;
  queued_events.push_back(std::move(ev));
}

bool IoObject::is_load_fd(const file_descriptor &fd) const {
  for (const auto &load : loads_) {
    if (load.fd == fd) {
      return true;
    }
  }
  return false;
}

// Read a chunk off a load fd, accumulate it, and finish the job on EOF /
// max_length / read error. Completion events go to queued_events, which is
// drained at the end of the current get_events() pass.
void IoObject::service_load_read(const file_descriptor &fd) {
  LoadContext *load = nullptr;
  for (auto &ctx : loads_) {
    if (ctx.fd == fd) {
      load = &ctx;
      break;
    }
  }
  if (load == nullptr) {
    return; // finished between the select and now
  }

  std::vector<char> buffer(4096);
  std::size_t bytes_read;
  bool failed = false;
  std::string error_text;
  try {
    bytes_read = posix::read(fd, buffer.data(), buffer.size());
  } catch (const posix_error &e) {
    bytes_read = 0;
    failed = true;
    error_text = e.what();
  }

  if (failed || bytes_read == 0) {
    // EOF or read error: the accumulated text is the payload. Matches
    // Funky, where read_failed and file_closed_after_reading both end the
    // job with whatever the buffer holds.
    finish_load(fd, load->job_ptr, std::move(load->buffer), !failed,
                std::move(error_text));
    return;
  }

  load->buffer.append(buffer.data(), bytes_read);

  const bool limit_reached =
    load->max_length > 0 && load->buffer.size() >= load->max_length;
  if (limit_reached) {
    // Truncate to the requested length: extra bytes are discarded, like
    // Funky's max_length completion.
    load->buffer.resize(load->max_length);
    finish_load(fd, load->job_ptr, std::move(load->buffer), true);
  }
}

// Close the fd (io-owned), drop the context and the fd's attachments, then
// emit the job event.
void IoObject::finish_load(const file_descriptor &fd, job *job,
                           std::string payload, bool completed,
                           std::string error) {
  for (auto it = loads_.begin(); it != loads_.end(); ++it) {
    if (it->fd == fd) {
      try {
        posix::close(fd);
      } catch (const posix_error &) {
        // Closing on the way out: surface nothing, the job is done either
        // way.
      }
      loads_.erase(it);
      break;
    }
  }
  clear_fd_data(fd.raw());

  if (completed) {
    auto ev = std::make_unique<job_completed_event>();
    ev->job_ptr = job;
    ev->data = std::move(payload);
    queued_events.push_back(std::move(ev));
  } else {
    queue_job_failed(job, error);
  }
}

// ============================================================================
// get_events: flush writes, service reads/loads, drain queued job events.
// ============================================================================

std::vector<std::unique_ptr<event> > IoObject::get_events(double timeout) {
  std::vector<std::unique_ptr<event> > events;

  // 1) Flush pending writes (non-blocking: only write when writable).
  for (auto &[fd, data] : write_queue) {
    bool writable;
    try {
      pselect_result ready = posix::pselect({}, {fd}, 0.0);
      if (ready.signaled != 0) {
        // Interrupted by a caught signal: writability is unknown. Write
        // anyway rather than dropping output (e.g. SIGWINCH mid-render).
        writable = true;
      } else {
        writable = false;
        for (const auto &r : ready.writable) {
          if (r == fd) {
            writable = true;
            break;
          }
        }
      }
    } catch (const posix_error &) {
      continue; // cannot even test this fd; skip it
    }
    if (!writable) {
      continue;
    }
    try {
      posix::write(fd, data);
    } catch (const posix_error &e) {
      auto ev = std::make_unique<write_failed_event>();
      ev->fd = fd;
      ev->error = e.what();
      events.push_back(std::move(ev));
      continue;
    }
    auto ok = std::make_unique<write_completed_event>();
    ok->fd = fd;
    events.push_back(std::move(ok));
  }
  write_queue.clear();

  // 2) Reads: regular read_fds emit read_event; load fds accumulate
  //    internally and only surface a job event when done (queued).
  if (!read_fds.empty() || !loads_.empty()) {
    std::vector<file_descriptor> watch;
    watch.reserve(read_fds.size() + loads_.size());
    for (const auto &fd : read_fds) {
      watch.push_back(fd);
    }
    for (const auto &load : loads_) {
      watch.push_back(load.fd);
    }

    pselect_result ready = posix::pselect(watch, {}, timeout);

    for (const auto &fd : ready.readable) {
      if (is_load_fd(fd)) {
        service_load_read(fd);
        continue;
      }
      std::vector<char> buffer(4096);
      std::size_t bytes_read = 0;
      try {
        bytes_read = posix::read(fd, buffer.data(), buffer.size());
      } catch (const posix_error &) {
        bytes_read = 0; // treat error as end of stream
      }
      if (bytes_read > 0) {
        auto ev = std::make_unique<read_event>();
        ev->fd = fd;
        ev->data.assign(buffer.data(), bytes_read);
        events.push_back(std::move(ev));
      } else if (bytes_read == 0) {
        // Connection closed.
        stop_reading(fd);
      }
    }
  }

  // 3) Drain job events that completed this pass (open failures, load
  //    completions). Same-pass delivery keeps results in step with reads.
  for (auto &ev : queued_events) {
    events.push_back(std::move(ev));
  }
  queued_events.clear();

  return events;
}

// ============================================================================
// Per-fd typed data map (attach<T>/data<T>/detach<T> backing)
//
// Values live in fd_data_values_ (a list), so the pointers returned by
// lookup() remain valid across unrelated attaches; they are only
// invalidated by detach/clear_fd_data on the same fd or type.
// ============================================================================

void IoObject::attach(int raw_fd, const std::type_index &type,
                      std::any value) {
  auto &inner = fd_data_index_[raw_fd];
  auto it = inner.find(type);
  if (it != inner.end()) {
    // Replace in place: an existing lookup() pointer stays valid.
    *it->second = std::move(value);
    return;
  }
  fd_data_values_.push_back(std::move(value));
  inner[type] = std::prev(fd_data_values_.end());
}

std::any *IoObject::lookup(int raw_fd, const std::type_index &type) {
  auto outer_it = fd_data_index_.find(raw_fd);
  if (outer_it == fd_data_index_.end()) {
    return nullptr;
  }
  auto it = outer_it->second.find(type);
  if (it == outer_it->second.end()) {
    return nullptr;
  }
  return &(*it->second);
}

void IoObject::detach(int raw_fd, const std::type_index &type) {
  auto outer_it = fd_data_index_.find(raw_fd);
  if (outer_it == fd_data_index_.end()) {
    return;
  }
  auto it = outer_it->second.find(type);
  if (it != outer_it->second.end()) {
    fd_data_values_.erase(it->second);
    outer_it->second.erase(it);
  }
  if (outer_it->second.empty()) {
    fd_data_index_.erase(outer_it);
  }
}

void IoObject::clear_fd_data(int raw_fd) {
  auto it = fd_data_index_.find(raw_fd);
  if (it == fd_data_index_.end()) {
    return;
  }
  for (const auto &entry : it->second) {
    fd_data_values_.erase(entry.second);
  }
  fd_data_index_.erase(it);
}

void IoObject::log(const std::string &message) {
  const char *newline = message.empty() || message.back() != '\n' ? "\n" : "";
  (void)posix::write(stderr_fd, message + newline);
}

// ============================================================================
// Public API functions (sole interface to io_instance)
// ============================================================================

void write(const std::string_view data) {
  io_instance.queue_write(stdout_fd, std::string(data));
}

void write(const file_descriptor &fd, const std::string_view data) {
  io_instance.queue_write(fd, std::string(data));
}

std::vector<std::unique_ptr<event> > get_events(double timeout) {
  return io_instance.get_events(timeout);
}

void start_reading(const file_descriptor &fd) {
  io_instance.start_reading(fd);
}

void stop_reading(const file_descriptor &fd) {
  io_instance.stop_reading(fd);
}

file_descriptor load_file(job *job, const std::string &path,
                          std::size_t max_length) {
  try {
    return io_instance.load_file(job, path, max_length);
  } catch (const posix_error &e) {
    // Open failed before any event pass could run: the job gets a
    // JOB_FAILED carrying the reason (Funky's load does exactly this).
    io_instance.queue_job_failed(job, e.what());
    return invalid_fd;
  }
}

void attach_impl(int raw_fd, const std::type_info &type, std::any value) {
  io_instance.attach(raw_fd, std::type_index(type), std::move(value));
}

std::any *lookup_impl(int raw_fd, const std::type_info &type) {
  return io_instance.lookup(raw_fd, std::type_index(type));
}

void detach_impl(int raw_fd, const std::type_info &type) {
  io_instance.detach(raw_fd, std::type_index(type));
}

void register_resource(resource *resource) {
  io_instance.register_resource(resource);
}

void unregister_resource(resource *resource) {
  io_instance.unregister_resource(resource);
}

// Logging (goes to stderr via posix layer)
void log(const std::string &message) { io_instance.log(message); }

// Exit function - initiates delayed finalization of the io-object and exits
void exit(int status) {
  io_instance.initiate_exit();
  ::exit(status);
}

// Event handlers (TEDI pattern)
void register_handler(const file_descriptor& fd, EventHandler handler) {
  io_instance.register_handler(fd, std::move(handler));
}

void register_handler(const file_descriptor& fd,
                      unsigned __int128 type_id, EventHandler handler) {
  io_instance.register_handler(fd, type_id, std::move(handler));
}

void unregister_handler(const file_descriptor& fd) {
  io_instance.unregister_handler(fd);
}

void handle_events(std::vector<std::unique_ptr<event>>& events) {
  io_instance.handle_events(events);
}

} // namespace fkcpp::io
