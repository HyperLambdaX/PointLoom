#include "render/Overlay.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "pointloom/render/ColorTables.hpp"

namespace pointloom::render {
namespace {

void line(std::vector<OverlayLine>& out, double x0, double y0, double x1, double y1, double width, Color8 color,
          float alpha) {
  OverlayLine l;
  l.x0 = static_cast<float>(x0);
  l.y0 = static_cast<float>(y0);
  l.x1 = static_cast<float>(x1);
  l.y1 = static_cast<float>(y1);
  l.widthPx = static_cast<float>(width);
  l.color = color;
  l.alpha = alpha;
  out.push_back(l);
}

struct Stroke {
  double x0, y0, x1, y1;  // glyph units: x right, y up, within [0, 1]
};

// Stroke font for the axis letters.
constexpr Stroke kX[] = {{0, 0, 1, 1}, {0, 1, 1, 0}};
constexpr Stroke kY[] = {{0, 1, 0.5, 0.5}, {1, 1, 0.5, 0.5}, {0.5, 0.5, 0.5, 0}};
constexpr Stroke kZ[] = {{0, 1, 1, 1}, {1, 1, 0, 0}, {0, 0, 1, 0}};

template <size_t N>
void glyph(std::vector<OverlayLine>& out, const Stroke (&strokes)[N], double cx, double cy, double widthPx,
           double heightPx, double stroke, Color8 color) {
  for (const Stroke& s : strokes) {
    // Glyph y grows upward; screen y grows downward.
    line(out, cx + (s.x0 - 0.5) * widthPx, cy - (s.y0 - 0.5) * heightPx, cx + (s.x1 - 0.5) * widthPx,
         cy - (s.y1 - 0.5) * heightPx, stroke, color, 1.0f);
  }
}

}  // namespace

void appendPivotMarker(std::vector<OverlayLine>& out, double xPx, double yPx, double backingScale, float alpha,
                       CanvasTheme canvasTheme) {
  if (alpha <= 0.0f) return;
  const color::Theme& palette = color::theme(canvasTheme);
  const double pt = backingScale > 0.0 ? backingScale : 1.0;
  const double inner = 3.0 * pt, outer = 10.0 * pt, radius = 6.0 * pt;
  constexpr int kSegments = 20;
  // A contrasting outline under the primary line keeps the marker visible on any colour.
  for (const auto& [width, color] : {std::pair{3.5 * pt, palette.markerHalo}, std::pair{1.5 * pt, palette.markerPrimary}}) {
    line(out, xPx - outer, yPx, xPx - inner, yPx, width, color, alpha);
    line(out, xPx + inner, yPx, xPx + outer, yPx, width, color, alpha);
    line(out, xPx, yPx - outer, xPx, yPx - inner, width, color, alpha);
    line(out, xPx, yPx + inner, xPx, yPx + outer, width, color, alpha);
    for (int i = 0; i < kSegments; ++i) {
      const double a0 = 2.0 * kPi * i / kSegments;
      const double a1 = 2.0 * kPi * (i + 1) / kSegments;
      line(out, xPx + radius * std::cos(a0), yPx + radius * std::sin(a0), xPx + radius * std::cos(a1),
           yPx + radius * std::sin(a1), width, color, alpha);
    }
  }
}

void appendAxisGizmo(std::vector<OverlayLine>& out, const CameraState& camera, const Viewport& viewport,
                     CanvasTheme canvasTheme) {
  if (!viewport.valid()) return;
  const color::Theme& palette = color::theme(canvasTheme);
  const double pt = viewport.backingScale > 0.0 ? viewport.backingScale : 1.0;
  const double radius = kAxisGizmoRadiusPt * pt;
  const double cx = viewport.widthPx - (kAxisGizmoMarginPt + kAxisGizmoRadiusPt) * pt;
  const double cy = viewport.heightPx - (kAxisGizmoMarginPt + kAxisGizmoRadiusPt) * pt;
  const Mat3d r = camera::viewRotation(camera);

  struct Axis {
    int index;
    Vec3d view;  // x right, y up, z towards the viewer
  };
  std::array<Axis, 3> axes{};
  for (int i = 0; i < 3; ++i) {
    const Vec3d unit{i == 0 ? 1.0 : 0.0, i == 1 ? 1.0 : 0.0, i == 2 ? 1.0 : 0.0};
    axes[static_cast<size_t>(i)] = Axis{i, r * unit};
  }
  // Axes pointing away from the viewer first, so the nearer ones overlap them.
  std::sort(axes.begin(), axes.end(), [](const Axis& a, const Axis& b) { return a.view.z < b.view.z; });

  const double letterW = 6.5 * pt, letterH = 9.0 * pt, letterStroke = 1.75 * pt;
  // Keep the letters outside the shafts. Give an overlapping pair separate
  // positions when looking along the diagonal between two axes.
  std::array<Vec3d, 3> labels{};
  for (const Axis& a : axes) {
    const Color8 color = palette.axisColors[a.index];
    const double ex = cx + a.view.x * radius;
    const double ey = cy - a.view.y * radius;
    line(out, cx, cy, ex, ey, 4.0 * pt, palette.markerHalo, 0.75f);
    line(out, cx, cy, ex, ey, 1.8 * pt, color, 1.0f);
    line(out, ex, ey, ex, ey, 5.0 * pt, color, 1.0f);
    // The letter sits beyond the tip, or beside the centre when the axis
    // points straight at the viewer.
    const double len = std::hypot(a.view.x, a.view.y);
    const double offset = (len * kAxisGizmoRadiusPt + 11.0) * pt;
    labels[a.index] = len > 0.2 ? Vec3d{offset * a.view.x / len, -offset * a.view.y / len, 0}
                                : Vec3d{11.0 * pt, -11.0 * pt, 0};
  }
  line(out, cx, cy, cx, cy, 7.0 * pt, palette.markerHalo, 1);
  line(out, cx, cy, cx, cy, 5.0 * pt, palette.markerPrimary, 1);
  for (size_t i = 0; i < labels.size(); ++i) {
    for (size_t j = i + 1; j < labels.size(); ++j) {
      if (length(labels[i] - labels[j]) >= 14.0 * pt) continue;
      const Vec3d perpendicular{-labels[i].y, labels[i].x, 0};
      const double side = dot(perpendicular, labels[i] - labels[j]) >= 0 ? 1 : -1;
      const Vec3d shift = perpendicular * (side * 7.0 * pt / length(perpendicular));
      labels[i] = labels[i] + shift;
      labels[j] = labels[j] - shift;
    }
    const double lx = cx + labels[i].x, ly = cy + labels[i].y;
    for (const auto& [stroke, color] : {std::pair{letterStroke + 2 * pt, palette.markerHalo},
                                       std::pair{letterStroke, palette.axisColors[i]}}) {
      switch (i) {
        case 0: glyph(out, kX, lx, ly, letterW, letterH, stroke, color); break;
        case 1: glyph(out, kY, lx, ly, letterW, letterH, stroke, color); break;
        default: glyph(out, kZ, lx, ly, letterW, letterH, stroke, color); break;
      }
    }
  }
}

}  // namespace pointloom::render
