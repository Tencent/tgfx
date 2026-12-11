// Round-stroke-rect edge coverage without anti-aliasing: a hard inside step in normalized offset
// space. The text route emits the ramp math only for the coverage form, so this variant carries the
// step alone and needs neither the radii nor the per-vertex coverage.
#ifndef TGSL_ROUND_STROKE_RECT_COVERAGE_NON_AA_INCLUDED
#define TGSL_ROUND_STROKE_RECT_COVERAGE_NON_AA_INCLUDED

//@op RoundStrokeRectCoverageNonAA

float tgfxRoundStrokeRectCoverageNonAA(vec2 offsets) {
  highp float test = dot(offsets, offsets);
  return step(test, 1.0);
}


#endif  // TGSL_ROUND_STROKE_RECT_COVERAGE_NON_AA_INCLUDED
