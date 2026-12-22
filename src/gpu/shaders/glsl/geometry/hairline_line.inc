// Hairline line edge coverage with anti-aliasing: the edge alpha is the clamped distance, scaled by
// the coverage.
//@op HairlineLineCoverageAA

highp float tgfxHairlineLineEdgeCoverageAA(highp float edgeDistance, highp float coverageScale) {
  highp float edgeAlpha = abs(edgeDistance);
  edgeAlpha = clamp(edgeAlpha, 0.0, 1.0);
  return coverageScale * edgeAlpha;
}

// Hairline line edge coverage without anti-aliasing: the clamped distance is thresholded at half
// coverage. The text route appends the threshold only for the non-coverage form.
//@op HairlineLineCoverageNonAA

highp float tgfxHairlineLineEdgeCoverageNonAA(highp float edgeDistance, highp float coverageScale) {
  highp float edgeAlpha = abs(edgeDistance);
  edgeAlpha = clamp(edgeAlpha, 0.0, 1.0);
  edgeAlpha = edgeAlpha >= 0.5 ? 1.0 : 0.0;
  return coverageScale * edgeAlpha;
}
