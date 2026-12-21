// Round-stroke-rect edge coverage without anti-aliasing: a hard inside step in normalized offset
// space. The text route emits the ramp math only for the coverage form, so this variant carries the
// step alone and needs neither the radii nor the per-vertex coverage.
//@op RoundStrokeRectCoverageNonAA

highp float tgfxRoundStrokeRectCoverageNonAA(highp vec2 offsets) {
  highp float test = dot(offsets, offsets);
  return step(test, 1.0);
}
