// Ellipse edge coverage for strokes: the outer curve scaled into radius space and the inner curve
// subtracted from it. The math is verbatim from the runtime EllipseGeometryProcessor emission; keep
// it character-identical so the precompiled path stays byte-exact with JIT.
#ifndef TGSL_ELLIPSE_COVERAGE_STROKE_INCLUDED
#define TGSL_ELLIPSE_COVERAGE_STROKE_INCLUDED

//@op EllipseCoverageStroke

float tgfxEllipseEdgeCoverageStroke(vec2 ellipseOffsets, vec4 ellipseRadii) {
  highp vec2 offset = ellipseOffsets;
  offset *= ellipseRadii.xy;
  highp float test = dot(offset, offset) - 1.0;
  highp vec2 grad = 2.0 * offset * ellipseRadii.xy;
  highp float gradDot = dot(grad, grad);
  gradDot = max(gradDot, 1.1755e-38);
  highp float invlen = inversesqrt(gradDot);
  highp float edgeAlpha = clamp(0.5 - test * invlen, 0.0, 1.0);

  highp vec2 innerOffset = ellipseOffsets * ellipseRadii.zw;
  highp float innerTest = dot(innerOffset, innerOffset) - 1.0;
  highp vec2 innerGrad = 2.0 * innerOffset * ellipseRadii.zw;
  highp float innerGradDot = dot(innerGrad, innerGrad);
  innerGradDot = max(innerGradDot, 1.1755e-38);
  highp float innerInvlen = inversesqrt(innerGradDot);
  edgeAlpha *= clamp(0.5 + innerTest * innerInvlen, 0.0, 1.0);
  return edgeAlpha;
}


#endif  // TGSL_ELLIPSE_COVERAGE_STROKE_INCLUDED
