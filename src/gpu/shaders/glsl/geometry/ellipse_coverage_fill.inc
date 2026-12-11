// Ellipse edge coverage for fills: the outer curve only, from the ellipse varyings. The math is
// verbatim from the runtime EllipseGeometryProcessor emission; keep it character-identical so the
// precompiled path stays byte-exact with JIT. The text route emits the inner-curve math only for
// strokes, so this variant carries the outer curve alone.
#ifndef TGSL_ELLIPSE_COVERAGE_FILL_INCLUDED
#define TGSL_ELLIPSE_COVERAGE_FILL_INCLUDED

//@op EllipseCoverageFill

float tgfxEllipseEdgeCoverageFill(vec2 ellipseOffsets, vec4 ellipseRadii) {
  highp vec2 offset = ellipseOffsets;
  highp float test = dot(offset, offset) - 1.0;
  highp vec2 grad = 2.0 * offset * ellipseRadii.xy;
  highp float gradDot = dot(grad, grad);
  gradDot = max(gradDot, 1.1755e-38);
  highp float invlen = inversesqrt(gradDot);
  return clamp(0.5 - test * invlen, 0.0, 1.0);
}


#endif  // TGSL_ELLIPSE_COVERAGE_FILL_INCLUDED
