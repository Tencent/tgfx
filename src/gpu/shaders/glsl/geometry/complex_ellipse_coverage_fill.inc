// Complex rounded-rect (per-corner radii) edge coverage for fills: the offset-based region dispatch
// (corner ellipse distance, linear edge distance, full interior) with no inner curve. The math is
// verbatim from the runtime emission; the text route emits the inner-curve math only for strokes,
// so this variant carries the outer dispatch alone.
#ifndef TGSL_COMPLEX_ELLIPSE_COVERAGE_FILL_INCLUDED
#define TGSL_COMPLEX_ELLIPSE_COVERAGE_FILL_INCLUDED

//@op ComplexEllipseCoverageFill

float tgfxComplexEllipseEdgeCoverageFill(vec2 ellipseOffsets, vec4 ellipseRadii, vec2 edgeDist) {
  highp vec2 offset = ellipseOffsets;
  highp vec2 eDist = edgeDist;

  bool hasXCurve = offset.x > 0.0;
  bool hasYCurve = offset.y > 0.0;

  if (hasXCurve && hasYCurve) {
    highp vec2 safeOffset = max(offset, vec2(1.0 / 4096.0));
    highp float test = dot(safeOffset, safeOffset) - 1.0;
    highp vec2 grad = 2.0 * safeOffset * ellipseRadii.xy;
    highp float gradDot = max(dot(grad, grad), 1.1755e-38);
    highp float invlen = inversesqrt(gradDot);
    return clamp(0.5 - test * invlen, 0.0, 1.0);
  } else if (hasYCurve) {
    return clamp(0.5 + eDist.y, 0.0, 1.0);
  } else if (hasXCurve) {
    return clamp(0.5 + eDist.x, 0.0, 1.0);
  }
  return 1.0;
}


#endif  // TGSL_COMPLEX_ELLIPSE_COVERAGE_FILL_INCLUDED
