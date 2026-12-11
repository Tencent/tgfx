// One source color's weighted contribution to a tent pass: the packed fine field decodes RGB, and
// the coarse edge-light field reads alpha.
//@op GlassUDFTentContribution
float tgfxGlassUDFTentContribution(vec4 color, float weight, int refractionPacked) {
  const vec3 UNPACK24 = vec3(1.0, 1.0 / 255.0, 1.0 / 65025.0);
  if (refractionPacked != 0) {
    return dot(color.rgb, UNPACK24) * weight;
  }
  return color.a * weight;
}
