// Key mapping (SPEC 8.5, ADR-017): the pure function, table by table.

#include <catch_amalgamated.hpp>

#include "input/KeyMapping.hpp"

using namespace pointloom;
using namespace pointloom::input;

namespace {

constexpr uint32_t kShift = static_cast<uint32_t>(Modifier::Shift);
constexpr uint32_t kAlt = static_cast<uint32_t>(Modifier::Alt);
constexpr uint32_t kCmd = static_cast<uint32_t>(Modifier::Primary);

std::optional<Action> map(Key key, uint32_t modifiers = 0, Focus focus = Focus::Viewport) {
  KeyContext context;
  context.focus = focus;
  return mapKey(key, modifiers, context);
}

}  // namespace

TEST_CASE("Key mapping table", "[input][keys]") {
  struct Row {
    Key key;
    uint32_t modifiers;
    Action action;
  };
  const Row rows[] = {
      {Key::Down, 0, Action::Next},
      {Key::Up, 0, Action::Previous},
      {Key::Down, kCmd, Action::NextKeepView},
      {Key::Up, kCmd, Action::PreviousKeepView},
      {Key::Up, kCmd | kShift, Action::BrowseEnclosingFolder},
      {Key::Escape, 0, Action::CancelLoad},
      {Key::F, 0, Action::FitActive},
      {Key::F, kAlt, Action::FitActiveFullExtent},
      {Key::F, kShift, Action::FitVisible},
      {Key::R, 0, Action::ResetView},
      {Key::H, 0, Action::ToggleHud},
      {Key::O, 0, Action::ToggleOverlayMode},
      {Key::P, 0, Action::PickPivot},
      {Key::P, kShift, Action::PivotAtScreenCenter},
      {Key::P, kAlt, Action::ResetPivot},
      {Key::Digit1, 0, Action::ColorHeight},
      {Key::Digit2, 0, Action::ColorIntensity},
      {Key::Digit3, 0, Action::ColorRgb},
      {Key::Digit4, 0, Action::ColorLabel},
      {Key::Digit5, 0, Action::ColorByCloud},
      {Key::Plus, 0, Action::PointSizeUp},
      {Key::Plus, kShift, Action::PointSizeUp},  // "+" is Shift-"=" on many layouts
      {Key::Minus, 0, Action::PointSizeDown},
  };
  for (const Row& row : rows) {
    for (Focus focus : {Focus::Viewport, Focus::List}) {
      CAPTURE(static_cast<int>(row.key), row.modifiers, static_cast<int>(focus));
      const std::optional<Action> action = map(row.key, row.modifiers, focus);
      REQUIRE(action.has_value());
      CHECK(*action == row.action);
    }
  }
}

TEST_CASE("Typing in a text field or a modal window never triggers anything", "[input][keys]") {
  for (int k = 0; k <= static_cast<int>(Key::Minus); ++k) {
    for (uint32_t m : {0u, kShift, kAlt, kCmd, kCmd | kShift}) {
      CAPTURE(k, m);
      CHECK_FALSE(map(static_cast<Key>(k), m, Focus::TextField).has_value());
      CHECK_FALSE(map(static_cast<Key>(k), m, Focus::Modal).has_value());
    }
  }
}

TEST_CASE("Modifier combinations that mean nothing are not handled", "[input][keys]") {
  CHECK_FALSE(map(Key::F, kCmd));  // ⌘F belongs to the App (search field)
  CHECK_FALSE(map(Key::R, kCmd));  // ⌘R is a menu shortcut
  CHECK_FALSE(map(Key::H, kCmd));  // ⌘H hides the App
  CHECK_FALSE(map(Key::O, kCmd));
  CHECK_FALSE(map(Key::Down, kShift));
  CHECK_FALSE(map(Key::Down, kAlt));
  CHECK_FALSE(map(Key::Down, kCmd | kShift));  // only ⇧⌘↑ is defined
  CHECK_FALSE(map(Key::Escape, kShift));
  CHECK_FALSE(map(Key::Digit1, kShift));
  CHECK_FALSE(map(Key::Minus, kShift));
  CHECK_FALSE(map(Key::F, kAlt | kShift));
  // ← / → drive press-and-hold rotation, not an action.
  CHECK_FALSE(map(Key::Left));
  CHECK_FALSE(map(Key::Right));
}

TEST_CASE("Esc leaves the pick mode before it cancels a load", "[input][keys]") {
  KeyContext picking;
  picking.focus = Focus::Viewport;
  picking.pickingPivot = true;
  CHECK(mapKey(Key::Escape, 0, picking) == Action::PickPivot);
  CHECK(mapKey(Key::P, 0, picking) == Action::PickPivot);  // P again leaves it too
  picking.focus = Focus::TextField;
  CHECK_FALSE(mapKey(Key::Escape, 0, picking).has_value());  // the search field keeps its Esc
  CHECK(map(Key::Escape) == Action::CancelLoad);
}

TEST_CASE("← and → rotate without modifiers outside text fields", "[input][keys]") {
  for (Key key : {Key::Left, Key::Right}) {
    CHECK(isRotateKey(key, 0, Focus::Viewport));
    CHECK(isRotateKey(key, 0, Focus::List));
    CHECK_FALSE(isRotateKey(key, 0, Focus::TextField));
    CHECK_FALSE(isRotateKey(key, 0, Focus::Modal));
    for (uint32_t m : {kShift, kAlt, kCmd}) CHECK_FALSE(isRotateKey(key, m, Focus::Viewport));
  }
  CHECK_FALSE(isRotateKey(Key::Up, 0, Focus::Viewport));
}

TEST_CASE("Only browsing and point-size keys repeat while held", "[input][keys]") {
  CHECK(repeatsWhileHeld(Action::Next));
  CHECK(repeatsWhileHeld(Action::PreviousKeepView));
  CHECK(repeatsWhileHeld(Action::PointSizeUp));
  CHECK_FALSE(repeatsWhileHeld(Action::FitActive));
  CHECK_FALSE(repeatsWhileHeld(Action::ResetView));
  CHECK_FALSE(repeatsWhileHeld(Action::ToggleHud));
  CHECK_FALSE(repeatsWhileHeld(Action::CancelLoad));
}
