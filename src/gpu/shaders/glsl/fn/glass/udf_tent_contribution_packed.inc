// One source color's weighted contribution to a tent pass that reads the packed fine field: the
// 24-bit RGB decode times the tap weight. The text route emits this form only when the pass
// decodes a packed source, so this operator carries it alone.
//@op GlassUDFTentContributionPacked
float tgfxGlassUDFTentContributionPacked(vec4 color, float weight) {
  const vec3 UNPACK24 = vec3(1.0, 1.0 / 255.0, 1.0 / 65025.0);
  return dot(color.rgb, UNPACK24) * weight;
}
