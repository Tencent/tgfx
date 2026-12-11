// Hairline line edge coverage without anti-aliasing: the clamped distance is thresholded at half
// coverage. The text route appends the threshold only for the non-coverage form.
#ifndef TGSL_HAIRLINE_LINE_COVERAGE_NON_AA_INCLUDED
#define TGSL_HAIRLINE_LINE_COVERAGE_NON_AA_INCLUDED

//@op HairlineLineCoverageNonAA

float tgfxHairlineLineEdgeCoverageNonAA(float edgeDistance, float coverageScale) {
  highp float edgeAlpha = abs(edgeDistance);
  edgeAlpha = clamp(edgeAlpha, 0.0, 1.0);
  edgeAlpha = edgeAlpha >= 0.5 ? 1.0 : 0.0;
  return coverageScale * edgeAlpha;
}


#endif  // TGSL_HAIRLINE_LINE_COVERAGE_NON_AA_INCLUDED
