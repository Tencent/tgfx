// Hairline line edge coverage with anti-aliasing: the edge alpha is the clamped distance, scaled by
// the coverage.
//@op HairlineLineCoverageAA

float tgfxHairlineLineEdgeCoverageAA(float edgeDistance, float coverageScale) {
  highp float edgeAlpha = abs(edgeDistance);
  edgeAlpha = clamp(edgeAlpha, 0.0, 1.0);
  return coverageScale * edgeAlpha;
}
