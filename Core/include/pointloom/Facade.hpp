#pragma once

// The boundary between the App (Swift) and the core (SPEC 7.1).
//
// Rules for everything declared here:
//  - Call only on the main thread. The single exception is the event callback,
//    which the core may invoke from any thread.
//  - Every Engine method is noexcept; exceptions are caught inside and turned
//    into an error code in the UI snapshot.
//  - Simple types only: fundamentals, plain structs, std::string, std::vector.
//    No std::optional / std::pair / std::array / std::function / C arrays.
//  - Point data never crosses this boundary; the App only sees snapshots.
//  - Swift interop annotations do NOT belong here; they live in
//    PointLoomMacBridge (see docs/adr/ADR-019).

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "pointloom/Types.hpp"

namespace pointloom {

struct EngineConfig;  // C++-only creation parameters, see EngineBackend.hpp

/// A match of the search query inside a file name. UTF-8 byte offsets, [begin, end).
struct MatchRange {
  int32_t begin = 0;
  int32_t end = 0;
};

/// Menu commands and key presses all end up as one of these actions. Opening
/// a folder or file is not an action: the App shows the open panel itself and
/// calls Engine::openFolder / openFile (ADR-022).
enum class Action : uint16_t {
  BrowseEnclosingFolder,
  ReloadFolder,
  Next,
  Previous,
  NextKeepView,
  PreviousKeepView,
  FitActive,
  FitActiveFullExtent,
  FitVisible,
  ResetView,
  PickPivot,
  PivotAtScreenCenter,
  ResetPivot,
  ToggleOverlayMode,
  ColorHeight,
  ColorIntensity,
  ColorRgb,
  ColorLabel,
  ColorByCloud,
  PointSizeUp,
  PointSizeDown,
  ToggleHud,
  ToggleInspector,
  TogglePerf,
  CancelLoad,
};

enum class Key : uint16_t {
  Up,
  Down,
  Left,
  Right,
  Escape,
  F,
  R,
  H,
  O,
  P,
  Digit1,
  Digit2,
  Digit3,
  Digit4,
  Digit5,
  Plus,
  Minus,
};

/// Modifier bit flags for KeyEvent::modifiers and PointerEvent::modifiers
/// (combine the raw values with bitwise OR).
enum class Modifier : uint32_t {
  Shift = 1,
  Alt = 2,
  Primary = 4,  // Command on macOS
};

constexpr bool hasModifier(uint32_t modifiers, Modifier m) noexcept {
  return (modifiers & static_cast<uint32_t>(m)) != 0;
}

/// Which part of the window has keyboard focus. Focus itself is managed by the App.
enum class Focus : uint8_t { List, Viewport, TextField, Modal };

enum class PointerKind : uint8_t {
  LeftDown,
  LeftDrag,
  LeftUp,
  RightDown,
  RightDrag,
  RightUp,
  Scroll,
  Magnify,
};

struct KeyEvent {
  Key key = Key::Up;
  uint32_t modifiers = 0;
  bool down = true;
  bool repeat = false;
};

/// Pointer coordinates are in pixels with the origin at the top-left of the viewport.
struct PointerEvent {
  PointerKind kind = PointerKind::LeftDown;
  float x = 0.0f;
  float y = 0.0f;
  float dx = 0.0f;  // drag delta or scroll delta, pixels (y grows downward)
  float dy = 0.0f;
  float magnify = 0.0f;  // pinch amount; > 0 means zoom in
  uint32_t modifiers = 0;
  int32_t clickCount = 0;
  bool precise = false;  // true for trackpad scroll events
};

enum class DisplayMode : uint8_t { Single, Overlay };
enum class ColorMode : uint8_t { Height, Intensity, Rgb, Label, ByCloud };
enum class CanvasTheme : uint8_t { Dark, Light };
/// Colours for ColorMode::Label: a fixed categorical palette, or the ASPRS
/// classes. Automatic (the default) picks per cloud: ASPRS for LAS, whose
/// classification is defined as ASPRS classes, categorical for PCD (SPEC 8.6).
enum class LabelPalette : uint8_t { Categorical, Asprs, Automatic };
enum class SwitchPolicy : uint8_t { Smart, AlwaysFrame, KeepView };
/// Camera orbit interaction model (ADR-024).
enum class RotationMode : uint8_t { Trackball, Turntable };

/// The Settings window (SPEC 9.4, M7). The App keeps the values between
/// launches and hands them over at launch and on every change; the core
/// clamps each to its range (`settings()` returns what is in effect).
struct ViewerSettings {
  uint64_t memoryBudgetBytes = 0;    // 0: the default, min(2 GiB, 12% of RAM) (SPEC 8.4)
  uint64_t pointBudget = 3'000'000;  // points per frame while the camera moves (SPEC 8.6)
  double rotationStepDegrees = 5.0;  // one press of ← / → (SPEC 8.5)
  double smartThreshold = 3.0;       // Smart frames the new cloud above this separation (SPEC 8.7)
  bool pivotMarkerAlways = false;    // keep the pivot marker on screen instead of fading it (SPEC 8.7)
  bool autoPickOffscreen = true;     // pick at the screen centre when the pivot is off screen (SPEC 8.7)
  RotationMode rotationMode = RotationMode::Trackball;  // default virtual trackball (ADR-024)
  double rotationSensitivity = 1.0;                     // multiplier for pointer rotation [0.25, 3.0]
};
enum class PivotSource : uint8_t { None, ActiveCenter, Picked, ScreenCenter, VisibleCenter };
enum class RowState : uint8_t { Unloaded, Loading, Ready, Failed };
enum class WorkspaceKind : uint8_t { None, Folder, SingleFile };

/// Result of Engine::openFolder / openFile. The App adds the path to Open
/// Recent only for Opened.
enum class OpenResult : uint8_t { Opened, NotFound, NotAFolder, NotAFile, AccessDenied, Failed };

/// Why a file could not be read (mirrors the reader's error codes; the App
/// turns it into a sentence).
enum class FileError : uint8_t {
  None,
  NotFound,
  IoError,
  InvalidHeader,
  UnsupportedDataFormat,
  UnsupportedFieldType,
  MissingCoordinates,
  PointCountMismatch,
  TooLarge,
  Truncated,
  CorruptData,
  Changed,  // the file kept changing while it was read
  OutOfMemory,
  ExceedsMemoryBudget,  // cannot be read within the memory budget; HudInfo::requiredBytes says how much it needs
  Internal,
  NotLas,                  // a .las / .laz file without the LAS signature
  UnsupportedVersion,      // LAS version other than 1.2-1.4; the detail is "major.minor"
  UnsupportedPointFormat,  // LAS point format above 10; the detail is the format
  LazUnsupported,          // compressed LAS: the header is shown, the points are not read
};
/// NoVisibleClouds: overlay mode with every display toggle off (SPEC 8.8).
enum class LoadStatus : uint8_t { Idle, Loading, Cancelled, Failed, Subset, NoPoints, NoVisibleClouds };

enum class ToastKind : uint8_t {
  None,
  KeptView,             // a file switch kept the view
  Framed,               // a file switch framed the new cloud (Always Frame, double-click)
  FramedDifferentArea,  // Smart: the new cloud is in a different area
  FramedOutOfView,      // Smart: the new cloud was outside the view
  NoPointHere,          // a pick found no point
  PivotSet,             // a pick set the pivot; HudInfo::pivotWorld holds the point
  FileReloaded,
  NoPoints,
  NoIntensity,          // the chosen colour mode needs an attribute this file lacks
  NoColors,
  NoLabels,
  NotEnoughMemory,      // overlay mode: a display toggle was refused; hide other clouds first (SPEC 8.8)
  CloudsHidden,         // entering overlay mode: some clouds did not fit and were left hidden
  AddedOutsideView,     // a cloud added via viewport drop lies outside the current view
  PivotReset,           // restored the active cloud's robust center without framing
};

/// A short-lived notice. `serial` changes every time a toast is raised, so the
/// App can restart its fade timer even when the kind stays the same.
struct Toast {
  ToastKind kind = ToastKind::None;
  uint64_t serial = 0;
};

enum class ErrorCode : uint8_t { None, OutOfMemory, Internal };

/// The file's format, judged from its content once the header is read
/// (compressed LAS is Laz whatever the extension), else from the extension.
enum class FileFormat : uint8_t { Unknown, Pcd, Las, Laz };

/// Units of the coordinates as the file's coordinate system declares them
/// (SPEC 8.1). Never converted: the App labels the numbers with the unit.
/// Unspecified: no coordinate system or no unit; the App assumes metres.
enum class LengthUnit : uint8_t { Unspecified, Metre, Foot, UsSurveyFoot, Degree, Other };

struct AxisUnitInfo {
  LengthUnit kind = LengthUnit::Unspecified;
  std::string name;  // as declared; the label for Other
};

/// One row of the navigation list. Rows carry what the list shows, not the
/// selection: the selected file is HudInfo::selected, so switching files does
/// not change the rows (UiSnapshot::rowsRevision stays).
struct FileRow {
  FileId id = 0;
  /// Source group (0 = Added Files, >= 1 = folder group in order added).
  uint32_t groupId = 0;
  std::string groupName;
  std::string name;
  std::string fullPath;
  std::string subfolder;
  uint64_t pointCount = 0;
  uint64_t fileBytes = 0;
  std::vector<MatchRange> matches;
  RowState state = RowState::Unloaded;
  FileError error = FileError::None;  // when state == Failed
  std::string errorDetail;            // the offending value, e.g. "1.1" for UnsupportedVersion
  FileFormat format = FileFormat::Unknown;
  /// LAS / LAZ once the header is read (0 before): the row shows "LAS 1.4" (SPEC 9.4).
  uint8_t versionMajor = 0;
  uint8_t versionMinor = 0;
  bool visible = false;  // overlay mode's display toggle (M5); false in single mode
  /// The cloud's By Cloud colour, the same in the viewport and the legend;
  /// overlay mode's display toggle is drawn in it (SPEC 9.4).
  Color8 color;
  bool precisionWarning = false;
  /// Overlay mode: visible but not matching the search, so it is listed in
  /// the "Visible" group at the top (pinned rows come first, SPEC 8.3).
  bool pinned = false;
};

/// Structured HUD data; the App formats it into text.
struct HudInfo {
  FileId selected = 0;
  FileId requested = 0;
  FileId displayed = 0;
  std::string selectedName;   // file names (data, not sentences): "Loading A · showing B"
  std::string displayedName;
  bool displayedRemoved = false;  // dimmed fallback after its row disappeared
  int32_t index = 0;
  int32_t total = 0;
  uint32_t visibleCount = 0;  // checked clouds in Overlay, including pending loads
  uint64_t sourcePointCount = 0;
  uint64_t loadedPointCount = 0;
  Vec3d extent;                     // robust bounding box size, in the cloud's units
  /// Units of the displayed (active) cloud: x and y, and z (SPEC 8.1).
  AxisUnitInfo horizontalUnit;
  AxisUnitInfo verticalUnit;
  /// The displayed cloud's horizontal axes are angular (degrees): not reprojected.
  bool geographic = false;
  float sourceQuantization = 0.0f;  // metres, see SPEC 8.1
  bool coarseQuantization = false;  // above 1 cm: show the hint (decided by the core)
  LoadStatus status = LoadStatus::Idle;
  FileError failure = FileError::None;  // why `selected` failed (status == Failed)
  std::string failureDetail;            // see FileRow::errorDetail
  FileFormat selectedFormat = FileFormat::Unknown;
  Toast toast;
  Vec3d pivotWorld;  // display-reconstructed coordinates (origin + local), in the active cloud's units
  PivotSource pivotSource = PivotSource::None;
  /// The load has taken more than 300 ms: show a progress indicator (SPEC 8.4).
  bool showProgress = false;
  /// Fraction of the requested file decoded, 0-1; < 0 when not known yet.
  float loadProgress = -1.0f;
  /// failure == ExceedsMemoryBudget: the memory the file needs at least.
  uint64_t requiredBytes = 0;
  /// Overlay mode with two or more visible clouds: PCD has no coordinate
  /// reference system, nothing checked that they line up (SPEC 8.8).
  bool alignmentNotVerified = false;
};

/// One visible cloud in the By Cloud legend (overlay mode).
struct LegendCloud {
  FileId file = 0;
  std::string name;
  Color8 color;
  bool active = false;
  FileError error = FileError::None;
};

/// One label value of the active cloud and how many of its points carry it.
struct LegendClass {
  uint32_t value = 0;
  uint64_t points = 0;
  Color8 color;
};

/// Colour legend data (SPEC 8.6 / 9.4). The App draws it; the ramp and the
/// palettes are defined only in the core.
struct LegendInfo {
  ColorMode mode = ColorMode::Height;  // the active cloud's mode
  /// Height / Intensity: a colour bar with `ramp` from `low` to `high`. The
  /// range is shared by every cloud drawn (SPEC 8.6), so one bar fits all.
  bool available = false;
  double low = 0.0;   // Height: robust z (in `heightUnit`); Intensity: the 2% quantile
  double high = 0.0;  // Height: robust z (in `heightUnit`); Intensity: the 98% quantile
  AxisUnitInfo heightUnit;  // the active cloud's vertical unit
  std::vector<Color8> ramp;  // evenly spaced samples, low to high
  /// Label: every label value of the active cloud with its point count,
  /// ascending (counted over all points while decoding).
  std::vector<LegendClass> classes;
  /// The palette of `classes`: the active cloud's (Categorical or Asprs, never Automatic).
  LabelPalette labelPalette = LabelPalette::Categorical;
  /// Points whose label value was not counted individually (too many
  /// distinct values); they are not part of `classes`.
  uint64_t untrackedLabelPoints = 0;
  /// By Cloud, overlay mode only: the visible clouds in row order, at most
  /// 12 lines with the active cloud always among them; `moreClouds` more are
  /// left out ("+ N more" takes the last line, SPEC 8.8).
  std::vector<LegendCloud> clouds;
  uint32_t moreClouds = 0;
};

enum class DataFormat : uint8_t { Unknown, Ascii, Binary, BinaryCompressed };  // PCD DATA
enum class ScalarKind : uint8_t { Float, Signed, Unsigned };  // PCD TYPE F / I / U

/// One field of the file (SPEC 9.4 Inspector).
struct InspectorField {
  std::string name;
  ScalarKind kind = ScalarKind::Float;
  uint32_t size = 0;   // bytes per element (0 for a bit field)
  uint32_t count = 1;  // elements
  uint32_t bits = 0;   // > 0: a bit field (LAS) of this many bits
};

/// Header warnings (SPEC 8.1); the App words them.
enum class HeaderWarningKind : uint8_t {
  UnknownKeyword,      // PCD: a header keyword this reader does not know; the line was skipped
  DuplicateFieldName,  // PCD: the first field with this name is used
  FieldRoleIgnored,    // PCD: e.g. intensity with COUNT 2, kept in the field list, not displayed
  FieldDropped,        // PCD: COUNT 0, the field was removed
  PointFormatVersion,  // LAS: the point format is not defined for this version; token "1.2/6"
  VlrOverflow,         // LAS: a VLR runs past the point data; the rest were not read
  VlrSkipped,          // LAS: a VLR beyond the size limit was not read; token = user id
  EvlrSkipped,         // LAS: an EVLR could not be read or exceeds the limits; token = user id
  CrsInvalid,          // LAS: a coordinate system record could not be parsed; token "WKT" / "GeoTIFF"
  ExtraBytesMismatch,  // LAS: the Extra Bytes VLR does not match the record length
};

struct HeaderWarningInfo {
  HeaderWarningKind kind = HeaderWarningKind::UnknownKeyword;
  std::string token;
  uint64_t line = 0;  // PCD header line, when known
};

enum class CrsSourceKind : uint8_t { None, GeoTiff, Wkt };

/// The coordinate reference system a LAS file declares (SPEC 8.1): shown
/// only, never used to reproject.
struct CrsInfo {
  CrsSourceKind source = CrsSourceKind::None;
  std::string name;        // WKT name or GeoTIFF citation (may be empty)
  uint32_t epsg = 0;       // 0 = not given
  std::string verticalName;
  uint32_t verticalEpsg = 0;
  bool geographic = false;
  std::string wkt;         // the full WKT (WKT source)
};

/// What only a LAS header tells (SPEC 9.4 Inspector).
struct LasHeaderInfo {
  uint8_t versionMajor = 0;
  uint8_t versionMinor = 0;
  uint8_t pointFormat = 0;
  bool compressed = false;
  uint16_t recordLength = 0;
  uint16_t extraBytes = 0;  // record length beyond the point format's standard length
  std::string systemIdentifier;
  std::string generatingSoftware;
  uint16_t creationDay = 0;  // day of year, 0 = not given
  uint16_t creationYear = 0;
  uint16_t fileSourceId = 0;
  Vec3d scale;
  Vec3d offset;
  Vec3d headerMin;  // bounds as stored in the header
  Vec3d headerMax;
};

/// Time spent in each stage of a load, milliseconds.
struct LoadTimings {
  double readMs = 0.0;
  double decompressMs = 0.0;
  double decodeMs = 0.0;
  double shuffleMs = 0.0;
  double statsMs = 0.0;
  double totalMs = 0.0;    // the decode as a whole
  double publishMs = 0.0;  // from the end of decoding until the GPU could use the cloud
};

/// The Inspector (SPEC 9.4) describes the selected file. What only a load
/// tells (`loaded` false) belongs to that file alone: while it loads, or when
/// it failed (HudInfo::status / failure), the App shows none of it, never the
/// numbers of the cloud still on screen.
struct InspectorInfo {
  FileId file = 0;  // 0 with the synthetic debug cloud
  std::string name;
  // From the header (known from the scan on).
  bool hasHeader = false;
  FileFormat fileFormat = FileFormat::Unknown;
  DataFormat format = DataFormat::Unknown;  // PCD DATA
  std::vector<InspectorField> fields;
  std::vector<HeaderWarningInfo> warnings;
  bool hasLas = false;
  LasHeaderInfo las;
  CrsInfo crs;
  /// Units of the coordinates (SPEC 8.1). Unspecified for PCD; for LAS the
  /// App notes "Units not specified · assumed metres".
  AxisUnitInfo horizontalUnit;
  AxisUnitInfo verticalUnit;
  uint32_t width = 0;
  uint32_t height = 0;
  uint64_t sourcePointCount = 0;
  // From the load.
  bool loaded = false;
  uint64_t loadedPointCount = 0;
  bool subset = false;
  Vec3d origin;
  Vec3d sourceBoundsMin;
  Vec3d sourceBoundsMax;
  Vec3d robustBoundsMin;
  Vec3d robustBoundsMax;
  uint64_t withheldPointCount = 0;   // LAS: points flagged withheld (displayed anyway)
  double sourceQuantization = 0.0;   // metres (SPEC 8.1)
  /// Largest |local coordinate| of the loaded points in the file's units:
  /// x / y in horizontalUnit, z in verticalUnit (they can differ, SPEC 8.1).
  double maxLocalHorizontal = 0.0;
  double maxLocalVertical = 0.0;
  /// float32 spacing at those magnitudes, in the same units.
  double displayQuantizationHorizontal = 0.0;
  double displayQuantizationVertical = 0.0;
  /// displayQuantizationHorizontal in metres; angular units on the equatorial
  /// arc (1 degree ~ 111.32 km), so approximate for geographic files.
  double displayQuantizationHorizontalMetres = 0.0;
  bool coarseQuantization = false;   // sourceQuantization above 1 cm
  bool largeLocalMagnitude = false;  // local magnitude in metres > 50 km
  LoadTimings timings;
};

/// One extra/custom attribute of a picked source point (Point Inspector).
struct PickedPointField {
  std::string name;
  ScalarKind kind = ScalarKind::Float;
  uint32_t count = 1;
  std::vector<double> floats;
  std::vector<int64_t> signedInts;
  std::vector<uint64_t> unsignedInts;
};

/// Structured metadata for the last user-picked point (P / ⌥-click / M).
struct PickedPointInfo {
  bool valid = false;
  FileId file = 0;
  std::string fileName;
  bool isLas = false;
  uint64_t displayIndex = 0;
  bool hasSourceIndex = false;
  uint64_t sourceIndex = 0;
  /// Display-reconstructed coordinates (origin + local float32), available immediately.
  Vec3d displayWorld;
  /// Exact source-precision coordinates from the file (valid when sourceLoaded == true).
  Vec3d sourceWorld;
  bool sourceLoading = false;
  bool sourceLoaded = false;
  bool sourceUnavailable = false;
  double sourceQuantization = 0.0;  // metres
  AxisUnitInfo horizontalUnit;
  AxisUnitInfo verticalUnit;
  bool geographic = false;
  bool hasIntensity = false;
  double intensity = 0.0;
  bool hasColor = false;
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  bool hasLabel = false;
  uint32_t label = 0;
  /// Non-XYZ, non-standard extra/custom fields read from the source record.
  std::vector<PickedPointField> fields;
};

struct PerfInfo {
  uint64_t visibleLoadedPoints = 0;  // all drawn clouds before applying the interaction budget
  uint64_t lastFramePoints = 0;    // points drawn by the last frame (the point budget while moving)
  uint64_t memoryInUseBytes = 0;   // used: allocations (including those the GPU still holds) + index maps
  uint64_t memoryReservedBytes = 0;  // reserved for running decodes
  uint64_t memoryTransientBytes = 0;  // part of used + reserved still awaiting release or cancellation
  uint64_t memoryBudgetBytes = 0;
  uint32_t cachedClouds = 0;       // clouds kept in the cache (not on screen)
  double lastLoadMs = 0.0;    // from the switch to the file until its cloud was ready
  double lastDecodeMs = 0.0;  // reading and decoding only
  LoadTimings lastLoad;       // stages of the last decode shown
  /// From the switch until the new cloud's first frame was on screen; < 0
  /// before the first measurement. `switchSamples` counts measurements.
  double lastSwitchToFrameMs = -1.0;
  bool lastSwitchFromCache = false;
  bool lastSwitchOnScreen = true;  // false: the frame was not actually shown (see deliverFramePresented)
  uint64_t switchSamples = 0;
  double lastPickMs = -1.0;   // from a pick request until its result was applied
};

struct UiSnapshot {
  uint64_t revision = 0;      // increments only when the content changes
  /// Increments only when Engine::fileRows() would change (the files, the
  /// search, a row's state); a file switch alone leaves it.
  uint64_t rowsRevision = 0;
  uint64_t workspaceEpoch = 0;
  WorkspaceKind workspaceKind = WorkspaceKind::None;
  std::string workspaceName;  // folder or file name, for the window title
  /// The folder to watch for changes: the open folder, or the folder of the open file.
  std::string workspaceFolder;
  /// Folder groups and parents of individually referenced files, for change notifications.
  std::vector<std::string> watchedFolders;
  uint32_t totalFiles = 0;    // files in the workspace
  uint32_t matchingFiles = 0; // files matching the search (the navigation list)
  bool scanning = false;      // listing or header reads still running
  DisplayMode mode = DisplayMode::Single;
  /// The colour mode the active cloud is drawn with (SPEC 8.6: the preferred
  /// mode when the cloud has the attribute, else RGB when it has colours,
  /// else Height).
  ColorMode colorMode = ColorMode::Height;
  /// Attributes of the active cloud; modes that need a missing one are greyed out.
  bool hasIntensity = false;
  bool hasColors = false;
  bool hasLabels = false;
  LabelPalette labelPalette = LabelPalette::Automatic;  // the choice in View ▸ Color ▸ Label Colors
  bool eyeDomeLighting = false;
  SwitchPolicy switchPolicy = SwitchPolicy::AlwaysFrame;
  HudInfo hud;
  LegendInfo legend;
  PickedPointInfo pickedPoint;
  InspectorInfo inspector;
  PerfInfo perf;
  bool hasData = false;
  bool hudVisible = true;
  bool inspectorVisible = false;
  bool perfVisible = false;
  bool canBrowseEnclosingFolder = false;
  bool canNavigate = false;
  bool pickingPivot = false;
  bool canResetPivot = false;
  float pointSizePt = 2.0f;
  ErrorCode lastError = ErrorCode::None;
  uint64_t errorSerial = 0;
};

enum class EventKind : uint8_t { PendingWork, NeedsRedraw };

/// Called by the core from ANY thread. The callee must not call back into the
/// Engine synchronously; it should hop to the main thread and call
/// processPendingEvents() (for PendingWork) or schedule a redraw (NeedsRedraw).
using EventCallback = void (*)(void* context, EventKind kind);

class Engine {
 public:
  explicit Engine(const EngineConfig& config);
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Workspace
  /// Opens a folder (scanned recursively in the background) or a single PCD
  /// file. Paths are UTF-8. Returns Opened once the workspace was replaced.
  OpenResult openFolder(const char* utf8Path) noexcept;
  OpenResult openFile(const char* utf8Path) noexcept;
  /// Appends a file to the current workspace (or opens it when empty).
  /// When `overlayInViewport` is true and a workspace is already open, enters
  /// Overlay mode while keeping the current view and makes the added file visible.
  OpenResult addFile(const char* utf8Path, bool overlayInViewport) noexcept;
  /// Appends a folder as a new group in the current workspace (or opens it when empty).
  OpenResult addFolder(const char* utf8Path, bool overlayInViewport) noexcept;
  /// Removes a file reference from the workspace (never modifies disk).
  void removeFile(FileId id) noexcept;
  /// Clears the workspace back to the empty state (never modifies disk).
  void clearWorkspace() noexcept;
  /// Search text; keywords separated by spaces must all occur in the path.
  void setQuery(const char* utf8) noexcept;
  /// A click on a list row; a double-click passes fitActive = true.
  void selectFile(FileId id, bool fitActive) noexcept;
  /// Overlay mode's display toggle of a row (SPEC 8.8); ignored in single mode.
  void setVisible(FileId id, bool visible) noexcept;
  /// The navigation list (files matching the search). Fetch it only when
  /// UiSnapshot::rowsRevision changed.
  std::vector<FileRow> fileRows() const noexcept;

  // Commands
  void perform(Action action) noexcept;
  /// Point size in points, clamped to 1-8 (the toolbar's size menu).
  void setPointSize(float pointSizePt) noexcept;
  /// Camera policy for file switches in single mode (SPEC 8.7, ADR-008).
  void setSwitchPolicy(SwitchPolicy policy) noexcept;
  void setLabelPalette(LabelPalette palette) noexcept;
  /// Resolved viewport theme (dark or light canvas); updates ramps, palettes and overlays.
  void setCanvasTheme(CanvasTheme theme) noexcept;
  /// Eye-Dome Lighting post pass on or off (SPEC 8.6, M7). Off by default.
  void setEyeDomeLighting(bool enabled) noexcept;
  /// Settings window values (M7). Lowering the memory budget drops cached clouds.
  void setSettings(const ViewerSettings& settings) noexcept;
  /// The values in effect (the memory budget resolved to bytes).
  ViewerSettings settings() const noexcept;
  /// The defaults on this Mac, for Restore Defaults.
  ViewerSettings defaultSettings() const noexcept;
  /// The App's folder watcher saw a change in `UiSnapshot::watchedFolders`
  /// (SPEC 8.3, M7). Refresh after 0.3 s of quiet or 2 s of changes.
  /// During a walk, coalesce changes into a follow-up after it finishes.
  void notifyFolderChanged() noexcept;
  /// Debug helper (M0): generates a synthetic cloud at UTM-scale coordinates
  /// and displays it through the regular coordinate chain.
  void debugLoadSyntheticCloud(uint32_t pointCount) noexcept;
  /// Debug helper (M4): turns the cache and prefetching off (to measure
  /// loads that miss the cache) or back on.
  void debugSetCacheEnabled(bool enabled) noexcept;

  // Viewport and input
  void setViewport(uint32_t widthPx, uint32_t heightPx, float backingScale) noexcept;
  /// Returns true when the core handled the key and the App should swallow it.
  bool handleKey(const KeyEvent& event, Focus focus) noexcept;
  void handlePointer(const PointerEvent& event) noexcept;
  /// Ends every held key and in-progress drag (window lost focus, modal shown, ...).
  void releaseAllInputs() noexcept;
  bool wantsContinuousRedraw() const noexcept;

  // Time, system services and events
  /// Seconds until the next timed task is due; < 0 means none is scheduled.
  double nextDeadline() const noexcept;
  /// 0 = normal, 1 = warning, 2 = critical.
  void onMemoryPressure(int32_t level) noexcept;
  /// Passing a null callback stops callbacks: once this returns, the previous
  /// callback is not running and will never be invoked again.
  void setEventCallback(EventCallback callback, void* context) noexcept;
  /// Runs due timers and drains (a bounded number of) queued events.
  void processPendingEvents() noexcept;
  UiSnapshot snapshot() const noexcept;

  /// Cancels background work, waits for it and releases GPU allocations.
  /// Idempotent; the destructor calls it too.
  void shutdown() noexcept;

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
  friend Impl& engineImpl(Engine& engine) noexcept;
};

}  // namespace pointloom
