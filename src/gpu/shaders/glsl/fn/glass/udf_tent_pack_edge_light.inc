// Packs one normalized tent result into the coarse field: the edge-light pass carries one 8-bit
// value in alpha. The text route emits this form only for the edge-light field, so this operator
// carries it alone.
//@op GlassUDFTentPackEdgeLight
vec4 tgfxGlassUDFTentPackEdgeLight(float result) {
  return vec4(0.0, 0.0, 0.0, clamp(result, 0.0, 1.0));
}
