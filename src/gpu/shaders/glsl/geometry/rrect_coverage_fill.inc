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
