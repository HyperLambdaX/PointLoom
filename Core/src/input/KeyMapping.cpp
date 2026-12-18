#include "input/KeyMapping.hpp"

namespace pointloom::input {
namespace {

constexpr uint32_t kShift = static_cast<uint32_t>(Modifier::Shift);
constexpr uint32_t kAlt = static_cast<uint32_t>(Modifier::Alt);
constexpr uint32_t kPrimary = static_cast<uint32_t>(Modifier::Primary);

}  // namespace

std::optional<Action> mapKey(Key key, uint32_t modifiers, const KeyContext& context) noexcept {
  if (context.focus == Focus::TextField || context.focus == Focus::Modal) return std::nullopt;
  const uint32_t m = modifiers & (kShift | kAlt | kPrimary);
  switch (key) {
    case Key::Up:
    case Key::Down: {
      const bool up = key == Key::Up;
      if (m == 0) return up ? Action::Previous : Action::Next;
      if (m == kPrimary) return up ? Action::PreviousKeepView : Action::NextKeepView;
      if (m == (kPrimary | kShift) && up) return Action::BrowseEnclosingFolder;
      return std::nullopt;
    }
    case Key::Left:
    case Key::Right:
      return std::nullopt;  // press-and-hold rotation, not an Action (isRotateKey)
    case Key::Escape:
      // P mode first: Esc leaves it; elsewhere Esc cancels the load (SPEC 8.5).
      if (m != 0) return std::nullopt;
      return context.pickingPivot ? Action::PickPivot : Action::CancelLoad;
    case Key::F:
      if (m == 0) return Action::FitActive;
      if (m == kAlt) return Action::FitActiveFullExtent;
      if (m == kShift) return Action::FitVisible;
      return std::nullopt;
    case Key::R:
      return m == 0 ? std::optional<Action>(Action::ResetView) : std::nullopt;
    case Key::H:
      return m == 0 ? std::optional<Action>(Action::ToggleHud) : std::nullopt;
    case Key::O:
      return m == 0 ? std::optional<Action>(Action::ToggleOverlayMode) : std::nullopt;
    case Key::P:
      if (m == 0) return Action::PickPivot;
      if (m == kShift) return Action::PivotAtScreenCenter;
      if (m == kAlt) return Action::ResetPivot;
      return std::nullopt;
    case Key::Digit1:
    case Key::Digit2:
    case Key::Digit3:
    case Key::Digit4:
    case Key::Digit5: {
      if (m != 0) return std::nullopt;
      static constexpr Action kColors[] = {Action::ColorHeight, Action::ColorIntensity, Action::ColorRgb,
                                           Action::ColorLabel, Action::ColorByCloud};
      return kColors[static_cast<int>(key) - static_cast<int>(Key::Digit1)];
    }
    case Key::Plus:
      // "+" is Shift-"=" on many layouts.
      return (m & ~kShift) == 0 ? std::optional<Action>(Action::PointSizeUp) : std::nullopt;
    case Key::Minus:
      return m == 0 ? std::optional<Action>(Action::PointSizeDown) : std::nullopt;
  }
  return std::nullopt;
}

bool isRotateKey(Key key, uint32_t modifiers, Focus focus) noexcept {
  if (focus == Focus::TextField || focus == Focus::Modal) return false;
  if ((modifiers & (kShift | kAlt | kPrimary)) != 0) return false;
  return key == Key::Left || key == Key::Right;
}

bool repeatsWhileHeld(Action action) noexcept {
  switch (action) {
    case Action::Next:
    case Action::Previous:
    case Action::NextKeepView:
    case Action::PreviousKeepView:
    case Action::PointSizeUp:
    case Action::PointSizeDown:
      return true;
    default:
      return false;
  }
}

}  // namespace pointloom::input
