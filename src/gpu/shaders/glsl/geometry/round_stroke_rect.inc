// Round-stroke-rect edge coverage with anti-aliasing: the normalized offset-space ellipse SDF scales
// the per-vertex coverage inside the ramp band.
//@op RoundStrokeRectCoverageAA

highp float tgfxRoundStrokeRectCoverageAA(highp vec2 offsets, highp vec2 ellipseRadii,
                                          highp float vertexCoverage) {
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

// Round-stroke-rect edge coverage without anti-aliasing: a hard inside step in normalized offset
// space. The text route emits the ramp math only for the coverage form, so this variant carries the
// step alone and needs neither the radii nor the per-vertex coverage.
//@op RoundStrokeRectCoverageNonAA

highp float tgfxRoundStrokeRectCoverageNonAA(highp vec2 offsets) {
  highp float test = dot(offsets, offsets);
  return step(test, 1.0);
}
