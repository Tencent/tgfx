// One output channel of one octave: the four corner gradient dots interpolated by the Hermite
// smooth weights. rowY is the noise texture row that channel occupies (0.125 / 0.375 / 0.625 /
// 0.875); the vector subscript stays constant, which the GLSL ES index rules require.
float tgfxNoiseChannel(sampler2D noiseSampler, highp vec4 bcoords, highp vec2 fractVal,
                       vec2 noiseSmooth, float rowY) {
  vec4 lattice = texture(noiseSampler, vec2((bcoords.x + 0.5) / 256.0, rowY));
  float u = tgfxNoiseGradDot(lattice, fractVal, vec2(0.0, 0.0));
  lattice = texture(noiseSampler, vec2((bcoords.y + 0.5) / 256.0, rowY));
  float v = tgfxNoiseGradDot(lattice, fractVal, vec2(1.0, 0.0));
  float a = mix(u, v, noiseSmooth.x);
  lattice = texture(noiseSampler, vec2((bcoords.w + 0.5) / 256.0, rowY));
  v = tgfxNoiseGradDot(lattice, fractVal, vec2(1.0, 1.0));
  lattice = texture(noiseSampler, vec2((bcoords.z + 0.5) / 256.0, rowY));
  u = tgfxNoiseGradDot(lattice, fractVal, vec2(0.0, 1.0));
  float b = mix(u, v, noiseSmooth.x);
  return mix(a, b, noiseSmooth.y);
}
