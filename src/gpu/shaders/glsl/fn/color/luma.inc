//@op Luma
vec4 tgfxApplyLuma(vec4 color, highp float kr, highp float kg, highp float kb) {
  float luma = dot(color.rgb, vec3(kr, kg, kb));
  return vec4(luma);
}
