// Round-stroke-rect edge coverage with anti-aliasing: the normalized offset-space ellipse SDF scales
// the per-vertex coverage inside the ramp band.
#ifndef TGSL_ROUND_STROKE_RECT_COVERAGE_AA_INCLUDED
#define TGSL_ROUND_STROKE_RECT_COVERAGE_AA_INCLUDED

//@op RoundStrokeRectCoverageAA

float tgfxRoundStrokeRectCoverageAA(vec2 offsets, vec2 ellipseRadii, float vertexCoverage) {
  highp vec2 offset = offsets;
  highp float test = dot(offset, offset) - 1.0;
  if (test <= -0.5) {
    return vertexCoverage;
  }
  highp vec2 grad = 2.0 * offset * ellipseRadii;
  highp float gradDot = dot(grad, grad);
  gradDot = max(gradDot, 1.1755e-38);
  highp float invlen = inversesqrt(gradDot);
  highp float edgeAlpha = clamp(0.5 - test * invlen, 0.0, 1.0);
  return vertexCoverage * edgeAlpha;
}


#endif  // TGSL_ROUND_STROKE_RECT_COVERAGE_AA_INCLUDED
