// One source color's weighted contribution to a tent pass that reads the coarse edge-light field:
// the alpha channel times the tap weight. The text route emits this form only when the pass reads
// an unpacked source, so this operator carries it alone.
//@op GlassUDFTentContributionAlpha
float tgfxGlassUDFTentContributionAlpha(vec4 color, float weight) {
  return color.a * weight;
}
