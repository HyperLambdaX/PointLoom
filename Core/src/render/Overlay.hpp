#pragma once

// Screen-space overlays drawn over the points (SPEC 8.6 / 8.7): the pivot
// marker and the XYZ axis gizmo. The core computes the geometry (in double,
// from the camera) and hands the backend plain line segments.

#include <vector>

#include "pointloom/backend/RenderScene.hpp"
#include "pointloom/camera/Camera.hpp"

namespace pointloom::render {

/// Size of the axis gizmo in points: distance of its centre from the bottom
/// and right edges, and the length of an axis seen side-on.
inline constexpr double kAxisGizmoMarginPt = 28.0;
inline constexpr double kAxisGizmoRadiusPt = 26.0;

/// A cross with a small circle centred on (xPx, yPx); `alpha` fades it.
void appendPivotMarker(std::vector<OverlayLine>& out, double xPx, double yPx, double backingScale, float alpha,
                       CanvasTheme canvasTheme = CanvasTheme::Dark);

/// X (red), Y (green) and Z (blue) world axes in the bottom-right corner,
/// rotated like the view, each labelled with its letter. Back to front.
void appendAxisGizmo(std::vector<OverlayLine>& out, const CameraState& camera, const Viewport& viewport,
                     CanvasTheme canvasTheme = CanvasTheme::Dark);

}  // namespace pointloom::render
