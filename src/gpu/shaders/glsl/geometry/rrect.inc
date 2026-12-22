// Non-AA rounded-rect (uniform radii) edge coverage for fills: a rounded-rect SDF per pixel and a
// hard step for the outer edge. The text route emits the inner-edge math only for strokes, so this
// variant carries the outer edge alone.
//@op NonAARRectCoverageFill

highp float tgfxNonAARRectCoverageFill(highp vec2 localCoord, highp vec4 rectBounds,
                                       highp vec2 radii) {
  highp vec2 center = (rectBounds.xy + rectBounds.zw) * 0.5;
  highp vec2 halfSize = (rectBounds.zw - rectBounds.xy) * 0.5;
  highp vec2 q = abs(localCoord - center) - halfSize + radii;
  highp float d = min(max(q.x / radii.x, q.y / radii.y), 0.0) +
                  length(max(q / radii, vec2(0.0))) - 1.0;
  return step(d, 0.0);
}

// Non-AA rounded-rect (uniform radii) edge coverage for strokes: the outer rounded-rect SDF step
// with the inner edge SDF subtracted from it.
//@op NonAARRectCoverageStroke

highp float tgfxNonAARRectCoverageStroke(highp vec2 localCoord, highp vec4 rectBounds,
                                         highp vec2 radii, highp vec2 strokeWidth) {
  highp vec2 center = (rectBounds.xy + rectBounds.zw) * 0.5;
  highp vec2 halfSize = (rectBounds.zw - rectBounds.xy) * 0.5;
  highp vec2 q = abs(localCoord - center) - halfSize + radii;
  highp float d = min(max(q.x / radii.x, q.y / radii.y), 0.0) +
                  length(max(q / radii, vec2(0.0))) - 1.0;
  highp float outerCoverage = step(d, 0.0);

  // Inner round rect SDF for stroke
  highp vec2 innerHalfSize = halfSize - 2.0 * strokeWidth;
  highp vec2 innerRadii = max(radii - 2.0 * strokeWidth, vec2(0.0));
  highp float innerCoverage = 0.0;
  if (innerHalfSize.x > 0.0 && innerHalfSize.y > 0.0) {
    highp vec2 qi = abs(localCoord - center) - innerHalfSize + innerRadii;
    highp vec2 safeInnerRadii = max(innerRadii, vec2(0.001));
    highp float di = min(max(qi.x / safeInnerRadii.x, qi.y / safeInnerRadii.y), 0.0) +
                     length(max(qi / safeInnerRadii, vec2(0.0))) - 1.0;
    innerCoverage = step(di, 0.0);
  }
  return outerCoverage * (1.0 - innerCoverage);
}
