// Hairline line edge coverage with anti-aliasing: the edge alpha is the clamped distance, scaled by
// the coverage.
#ifndef TGSL_HAIRLINE_LINE_COVERAGE_AA_INCLUDED
#define TGSL_HAIRLINE_LINE_COVERAGE_AA_INCLUDED

//@op HairlineLineCoverageAA

float tgfxHairlineLineEdgeCoverageAA(float edgeDistance, float coverageScale) {
  highp float edgeAlpha = abs(edgeDistance);
  edgeAlpha = clamp(edgeAlpha, 0.0, 1.0);
  return coverageScale * edgeAlpha;
}


#endif  // TGSL_HAIRLINE_LINE_COVERAGE_AA_INCLUDED
