//
//  fkcpp::io — implementation of IoObject methods.
//
//  All raw POSIX goes through fkcpp::posix (the base layer).
//  The IoObject class is defined in the public header; this file implements
//  its methods and manages internal state.
//

#include <fkcpp/io_object.hpp>

#include <cstdlib>  // getenv, atoi
#include <list>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fkcpp::io {

// The io layer builds on posix: its types are used unqualified below.
using fkcpp::posix::file_descriptor;
using fkcpp::posix::INVALID_FD;
using fkcpp::posix::open_option;
using fkcpp::posix::posix_error;
using fkcpp::posix::pselect_result;
using fkcpp::posix::STDERR_FD;
using fkcpp::posix::STDIN_FD;
using fkcpp::posix::STDOUT_FD;

// ============================================================================
// IoObject construction and destruction
// ============================================================================

IoObject::IoObject() : timeout{} {}

IoObject::~IoObject() {
  // Shutdown order (agreed protocol):
  // 1) deliver all pending writes (while device state still applies),
  // 2) finalize the registered resources — their finalize() may do direct
  //    io (device restore) or queue more output while the io object is
  //    still usable,
  // 3) deliver that finalization output.
  // Best effort: the process is usually exiting at this point, and
  // throwing would terminate it.
  flush_queue();
  for (auto *tracked : resources) {
    try {
      tracked->finalize();
    } catch (...) {
      // Never throw from a destructor; finalization is best effort here.
      // The normal exit path finalizes via attempt_exit instead (section 13).
    }
  }
  resources.clear();
  flush_queue();
  for (auto &load : loads) {
    try {
      posix::close(load.fd);
    } catch (const posix_error &) {
    }
  }
  loads.clear();
}

// ============================================================================
// Write operations
// ============================================================================

void IoObject::write(std::string_view data) {
  queue_write(STDOUT_FD, std::string(data));
}

void IoObject::write(const file_descriptor &fd, std::string_view data) {
  queue_write(fd, std::string(data));
}

void IoObject::queue_write(const file_descriptor &fd, const std::string &data) {
  write_queue.emplace_back(fd, data);
}

// ============================================================================
// Event loop
// ============================================================================

std::vector<std::unique_ptr<event>> IoObject::get_events() {
  // Exit handling at the TOP of every pass (Funky io_events.fky:608): an
  // exit requested earlier, with everything already drained, fires without
  // extra work — possibly terminating the process from inside this call.
  attempt_exit();

  // Calculate timeout for pselect from the configured deadline
  double timeout_seconds = -1.0;  // default: block indefinitely

  if (timeout != std::chrono::system_clock::time_point{}) {
    auto now = std::chrono::system_clock::now();
    auto remaining = timeout - now;
    if (remaining <= std::chrono::seconds::zero()) {
      timeout_seconds = 0.0;  // timeout already passed, non-blocking
    } else {
      timeout_seconds = std::chrono::duration<double>(remaining).count();
    }
  }

  std::vector<std::unique_ptr<event>> events;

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
      continue;  // cannot even test this fd; skip it
    }
    if (!writable) {
      continue;
    }
    try {
      posix::write(fd, data);
    } catch (const posix_error &e) {
      auto failed_event = std::make_unique<write_failed_event>();
      failed_event->fd = fd;
      failed_event->error = e.what();
      events.push_back(std::move(failed_event));
      continue;
    }
    auto completed_event = std::make_unique<write_completed_event>();
    completed_event->fd = fd;
    events.push_back(std::move(completed_event));
  }
  write_queue.clear();

  // 2) Reads: regular read_fds emit read_event; load fds accumulate
  //    internally and only surface a job event when done (queued).
  if (!read_fds.empty() || !loads.empty()) {
    std::vector<file_descriptor> watch_fds;
    watch_fds.reserve(read_fds.size() + loads.size());
    for (const auto &fd : read_fds) {
      watch_fds.push_back(fd);
    }
    for (const auto &load : loads) {
      watch_fds.push_back(load.fd);
    }

    pselect_result ready = posix::pselect(watch_fds, {}, timeout_seconds);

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
        bytes_read = 0;  // treat error as end of stream
      }
      if (bytes_read > 0) {
        auto new_read_event = std::make_unique<read_event>();
        new_read_event->fd = fd;
        new_read_event->data.assign(buffer.data(), bytes_read);
        events.push_back(std::move(new_read_event));
      } else if (bytes_read == 0) {
        // Connection closed.
        stop_reading(fd);
      }
    }
  }

  // 3) Drain job events that completed this pass (open failures, load
  //    completions). Same-pass delivery keeps results in step with reads.
  for (auto &current_event : queued_events) {
    events.push_back(std::move(current_event));
  }
  queued_events.clear();

  // Exit handling at the END of every pass (Funky io_events.fky:860's
  // pass-ending branch): completion is detected in the SAME pass that
  // drained the last queue — no extra pump needed.
  attempt_exit();

  return events;
}

// ============================================================================
// Timeout configuration
// ============================================================================

void IoObject::set_timeout(std::chrono::system_clock::time_point deadline) {
  timeout = deadline;
}

// ============================================================================
// Exit handling
// ============================================================================

void IoObject::exit(int status, std::string_view error) {
  // POST ONLY (settled 2026-12-19): record the request — no I/O at
  // call time. attempt_exit logs the announcement at fire time and terminates.
  exit_requested = true;
  exit_code = status;
  exit_error = std::string(error);

  // Clearing read interest is part of the request's meaning ("stop accepting
  // new work") and is itself a deferred-effect state post, like start_reading:
  // it only materializes at the next pump. Without it, input arriving during
  // the drain window would keep feeding the app's handlers -> more queued
  // content -> the drain-first gate could starve. Funky parity
  // (io_events.fky:544-556): read_jobs_of is emptied inside the exit call;
  // write queues are deliberately kept so attempt_exit delivers them first.
  read_fds.clear();
}

void IoObject::attempt_exit() {
  if (!exit_requested) {
    return;
  }

  // Drain-first gate: resource finalization does
  // DIRECT io that bypasses every queue, so nothing may be finalized while
  // content is still queued — teardown would land before undelivered content.
  // Keep pumping instead; the next pass retries.
  if (!write_queue.empty() || !loads.empty()) {
    return;
  }

  // Finalize all registered resources one by one, emptying the registry
  // (Funky: attempt_exit via `finalize! resource &io`, then resources_of
  // emptied). Best effort per resource: a failing finalize is reported to
  // stderr but must not block the termination of the remaining resources.
  for (auto *tracked : resources) {
    try {
      tracked->finalize();
    } catch (const std::exception &e) {
      log(std::string("ERROR: resource finalize failed: ") + e.what());
    } catch (...) {
      log("ERROR: resource finalize failed (unknown exception)");
    }
  }
  resources.clear();

  // Deliver whatever finalization queued (contract: finalize may queue
  // output while the io object is still usable), announce, then terminate.
  flush_queue();

  // Announcement at FIRE time — exit() itself posts without I/O (post-only
  // ruling), so this lands after all delivered content and teardown, in wire
  // order. log() is post-only too (Funky parity: io/log rides the write
  // queue), and ::exit() does NOT unwind the stack — ~IoObject never runs
  // on this path — so the posted announcement needs one more flush here to
  // be delivered at all. Diagnostic channel: stderr via log().
  if (!exit_error.empty()) {
    log("ERROR: " + exit_error + " - exiting");
  } else {
    log("exiting");
  }
  flush_queue();
  ::exit(exit_code);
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

}  // namespace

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
  try {
    const file_descriptor fd = posix::open(path, open_option::READ_ONLY);
    loads.push_back(LoadContext{job, fd, "", max_length});
    return fd;
  } catch (const posix_error &e) {
    // Open failed before any event pass could run: the job gets a
    // JOB_FAILED carrying the reason (Funky's load does exactly this).
    queue_job_failed(job, e.what());
    return INVALID_FD;
  }
}

void IoObject::load_directory(job *job, const std::string &path, bool sorted) {
  try {
    // POSIX has no non-blocking directory read: the listing is collected
    // in one synchronous burst (Funky's $load_directory does the same)
    // and only its DELIVERY is event-driven — through the ordinary job
    // protocol, so applications never see the difference.
    auto loaded_event = std::make_unique<directory_loaded_event>();
    loaded_event->job_ptr = job;
    loaded_event->entries = posix::list_directory(path, sorted);
    queued_events.push_back(std::move(loaded_event));
  } catch (const posix_error &e) {
    // Same failure shape as load_file: the job gets a JOB_FAILED with
    // the reason; the event loop is never interrupted by a throw here.
    queue_job_failed(job, e.what());
  }
}

void IoObject::queue_job_failed(job *job, const std::string &error) {
  auto failed_job_event = std::make_unique<job_failed_event>();
  failed_job_event->job_ptr = job;
  failed_job_event->error = error;
  queued_events.push_back(std::move(failed_job_event));
}

bool IoObject::is_load_fd(const file_descriptor &fd) const {
  for (const auto &load : loads) {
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
  for (auto &ctx : loads) {
    if (ctx.fd == fd) {
      load = &ctx;
      break;
    }
  }
  if (load == nullptr) {
    return;  // finished between the select and now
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
  for (auto it = loads.begin(); it != loads.end(); ++it) {
    if (it->fd == fd) {
      try {
        posix::close(fd);
      } catch (const posix_error &) {
        // Closing on the way out: surface nothing, the job is done either
        // way.
      }
      loads.erase(it);
      break;
    }
  }
  clear_fd_data(fd.raw());

  if (completed) {
    auto completed_job_event = std::make_unique<job_completed_event>();
    completed_job_event->job_ptr = job;
    completed_job_event->data = std::move(payload);
    queued_events.push_back(std::move(completed_job_event));
  } else {
    queue_job_failed(job, error);
  }
}

// ============================================================================
// Per-fd typed data map (attach_data/retrieve_data/detach_data backing)
//
// Values live in fd_data_values (a list), so the pointers returned by
// lookup() remain valid across unrelated attaches; they are only
// invalidated by detach/clear_fd_data on the same fd or type.
// ============================================================================

void IoObject::attach(int raw_fd, const std::type_index &type, std::any value) {
  auto &inner = fd_data_index[raw_fd];
  auto it = inner.find(type);
  if (it != inner.end()) {
    // Replace in place: an existing lookup() pointer stays valid.
    *it->second = std::move(value);
    return;
  }
  fd_data_values.push_back(std::move(value));
  inner[type] = std::prev(fd_data_values.end());
}

std::any *IoObject::lookup(int raw_fd, const std::type_index &type) {
  auto outer_it = fd_data_index.find(raw_fd);
  if (outer_it == fd_data_index.end()) {
    return nullptr;
  }
  auto it = outer_it->second.find(type);
  if (it == outer_it->second.end()) {
    return nullptr;
  }
  return &(*it->second);
}

void IoObject::detach(int raw_fd, const std::type_index &type) {
  auto outer_it = fd_data_index.find(raw_fd);
  if (outer_it == fd_data_index.end()) {
    return;
  }
  auto it = outer_it->second.find(type);
  if (it != outer_it->second.end()) {
    fd_data_values.erase(it->second);
    outer_it->second.erase(it);
  }
  if (outer_it->second.empty()) {
    fd_data_index.erase(outer_it);
  }
}

void IoObject::clear_fd_data(int raw_fd) {
  auto it = fd_data_index.find(raw_fd);
  if (it == fd_data_index.end()) {
    return;
  }
  for (const auto &entry : it->second) {
    fd_data_values.erase(entry.second);
  }
  fd_data_index.erase(it);
}

// ============================================================================
// Resource management
// ============================================================================

void IoObject::register_resource(resource *resource) {
  resources.push_back(resource);
}

void IoObject::unregister_resource(resource *resource) {
  for (auto it = resources.begin(); it != resources.end(); ++it) {
    if (*it == resource) {
      resources.erase(it);
      return;
    }
  }
}

// ============================================================================
// Utilities
// ============================================================================

void IoObject::log(std::string_view message) { log(1, message); }

void IoObject::log(int level, std::string_view message) {
  // Funky's gate (io_events.fky:438): a message posts only when its level
  // is at or below the threshold — below it the call is a no-op, nothing
  // even formats. The threshold starts at 0 = silent until the app enables
  // a level; the level meanings are the application's (settled
  // 2026-12-25), the library only gates and prefixes.
  if (level > log_level) {
    return;
  }

  // POST ONLY — delivery happens in get_events(), ~IoObject or attempt_exit,
  // never at call time (§13.4): a direct write here would jump ahead of
  // queued terminal output on the shared tty and break attempt_exit's
  // drain-first gate. The formatted message rides the same stderr queue as
  // every other write and lands in wire order.
  //
  // Funky's formatting, verbatim (io_events.fky:440-452): ensure a trailing
  // newline, split into lines, "[N] " prefix on the first line, continuation
  // lines aligned under it. The split elements retain their terminators
  // (fkyrun-probed 2026-12-25: "a@nl;b@nl;c@nl;" yields length-2 elements),
  // so concatenating them reproduces the line structure without extra
  // separators — the trailing newline needs no re-adding either.
  std::string body(message);
  if (body.empty() || body.back() != '\n') {
    body += '\n';
  }
  const std::string prefix = "[" + std::to_string(level) + "] ";
  std::string formatted;
  std::size_t line_start = 0;
  // One iteration per line INCLUDING its terminator (Funky's split
  // elements retain the '@nl;' — probed); the bound stops at the body end,
  // so a trailing newline never produces an empty extra segment (that one
  // appended stray alignment spaces — caught by the exact-byte pins).
  while (line_start < body.size()) {
    const std::size_t feed = body.find('\n', line_start);
    if (line_start == 0) {
      formatted += prefix;
    } else {
      formatted.append(prefix.size(), ' ');
    }
    formatted.append(
        body, line_start,
        feed == std::string::npos ? std::string::npos : feed - line_start + 1);
    if (feed == std::string::npos) {
      break;
    }
    line_start = feed + 1;
  }
  queue_write(STDERR_FD, formatted);
}

void IoObject::enable_logging(int level) { log_level = level; }

void IoObject::disable_logging() { log_level = 0; }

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

// ============================================================================
// Event handlers (TEDI pattern)
// ============================================================================

void IoObject::register_handler(const file_descriptor &fd,
                                EventHandler handler) {
  handlers[fd].push_back(HandlerEntry{0, std::move(handler)});
}

void IoObject::register_handler(const file_descriptor &fd,
                                unsigned __int128 type, EventHandler handler) {
  handlers[fd].push_back(HandlerEntry{type, std::move(handler)});
}

void IoObject::unregister_handler(const file_descriptor &fd) {
  handlers.erase(fd);
}

// Extract the routing fd from an event via type dispatch.
namespace {

file_descriptor event_fd(const event &source_event) {
  switch (source_event.type) {
    case read_event_type:
      return static_cast<const read_event *>(&source_event)->fd;
    case write_completed_event_type:
      return static_cast<const write_completed_event *>(&source_event)->fd;
    case write_failed_event_type:
      return static_cast<const write_failed_event *>(&source_event)->fd;
    default:
      // KeyEvent and job events don't carry fd (they're produced by handlers)
      return posix::INVALID_FD;
  }
}

}  // namespace

// Funky filter semantics: transform events in place, removing consumed
// events and keeping survivors. When a handler produces new events, those
// are recursively re-dispatched through this same function — allowing
// multi-stage transforms (READ → KEY_PRESS → further processing). Events
// with no matching handler remain unchanged. If no handlers apply, the
// vector is left untouched.
void IoObject::handle_events(std::vector<std::unique_ptr<event>> &events) {
  if (events.empty()) return;

  std::vector<std::unique_ptr<event>> survivors;
  survivors.reserve(events.size());

  for (auto &event_ptr : events) {
    const event &current_event = *event_ptr;
    file_descriptor fd = event_fd(current_event);

    // No fd or no handlers registered → keep unchanged.
    if (!fd.valid()) {
      survivors.push_back(std::move(event_ptr));
      continue;
    }

    auto it = handlers.find(fd);
    if (it == handlers.end()) {
      survivors.push_back(std::move(event_ptr));
      continue;
    }

    // Look for a handler matching this event's type.
    bool consumed = false;
    std::vector<std::unique_ptr<event>> produced;

    for (const auto &entry : it->second) {
      if (entry.type != 0 && entry.type != current_event.type) continue;

      // Handler found — call it and collect any produced events.
      // handle_events MUST NOT THROW (house rule): a throwing handler is
      // logged and its event consumed; dispatch continues with the next one.
      try {
        auto fresh_events = entry.handler(current_event);
        for (auto &fresh : fresh_events) {
          produced.push_back(std::move(fresh));
        }
      } catch (const std::exception &e) {
        log(std::string("ERROR: event handler failed: ") + e.what());
      } catch (...) {
        log("ERROR: event handler failed (unknown exception)");
      }
      consumed = true;  // handler exists for this type → event is consumed
      break;  // Funky uses one handler per (id, type); stop at first match
    }

    if (!consumed) {
      // No handler matched → keep unchanged.
      survivors.push_back(std::move(event_ptr));
    } else if (!produced.empty()) {
      // Handler produced events → recursively re-dispatch them and append
      // the results to survivors (they may themselves be consumed or pass
      // through further transforms).
      handle_events(produced);
      for (auto &produced_event : produced) {
        survivors.push_back(std::move(produced_event));
      }
    }
    // If consumed but produced nothing → event is eaten, not kept.
  }

  events = std::move(survivors);
}

}  // namespace fkcpp::io