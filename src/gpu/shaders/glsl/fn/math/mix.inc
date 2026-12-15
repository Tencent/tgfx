// The color blend the grain attenuation uses: a vector pair and a scalar weight, spelled through
// the language builtin so every backend computes the value the GLSL text route computes.
//@op Mix
vec3 tgfxMix(highp vec3 from, highp vec3 to, highp float weight) {
  return mix(from, to, weight);
}
