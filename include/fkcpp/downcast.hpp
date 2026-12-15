#pragma once

#include <memory>
#include <typeinfo>

namespace fkcpp {

// Downcast a smart pointer to a derived event type.
// Throws std::bad_cast if the cast fails (indicates a logic error - caller should verify type_id first).
//
// Usage:
//   if (ev_ptr->type_id == io::key_event_type_id) {
//       const auto* ev = downcast<term::KeyEvent>(ev_ptr);
//       editor.handle_key(*ev);
//   }
template<typename Target, typename Source>
const Target* downcast(const std::unique_ptr<Source>& ptr) {
    auto* result = dynamic_cast<const Target*>(ptr.get());
    if (!result) {
        throw std::bad_cast();
    }
    return result;
}

// Overload for raw pointers (if needed in the future)
template<typename Target, typename Source>
Target* downcast(Source* ptr) {
    auto* result = dynamic_cast<Target*>(ptr);
    if (!result) {
        throw std::bad_cast();
    }
    return result;
}

} // namespace fkcpp