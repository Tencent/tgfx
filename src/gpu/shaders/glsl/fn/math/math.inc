// The color blend the grain attenuation uses: a vector pair and a scalar weight, spelled through
// the language builtin so every backend computes the value the GLSL text route computes.
//@op Mix
vec3 tgfxMix(highp vec3 from, highp vec3 to, highp float weight) {
  return mix(from, to, weight);
}

// The power the grain attenuation uses: one scalar base and exponent, spelled through the
// language builtin so every backend computes the value the GLSL text route computes.
//@op Pow
float tgfxPow(highp float base, highp float exponent) {
  return pow(base, exponent);
}

// The visibility ramp the grain attenuation uses: the builtin keeps the same edge handling the
// GLSL text route had, which a hand-written clamp-and-polynomial would not reproduce bit for bit.
//@op SmoothStep
float tgfxSmoothStep(highp float edge0, highp float edge1, highp float x) {
  return smoothstep(edge0, edge1, x);
}
