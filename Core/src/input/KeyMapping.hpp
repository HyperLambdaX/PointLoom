#pragma once

// Key mapping (SPEC 8.5, ADR-017): a pure function from a key press, its
// modifiers, the focus and the display mode to an Action, or nothing. Keys
// with Command + a letter never get here: they are menu shortcuts.

#include <optional>

#include "pointloom/Facade.hpp"

namespace pointloom::input {

struct KeyContext {
  Focus focus = Focus::Viewport;
  DisplayMode mode = DisplayMode::Single;
};

/// The action a key-down means, or nothing (the App lets the event through).
/// Text fields and modal windows never map anything.
std::optional<Action> mapKey(Key key, uint32_t modifiers, const KeyContext& context) noexcept;

/// Holding these keys repeats them (browsing with ↑/↓, point size).
bool repeatsWhileHeld(Action action) noexcept;

}  // namespace pointloom::input
