// The Perlin noise kernel for fractal noise without tile stitching: the octave loop over the shared
// per-octave noise, the accumulation and the remap to half coverage. The text route appends the
// stitch math and the turbulence abs() only for the forms that need them, so this variant carries
// neither.
#ifndef TGSL_PERLIN_NOISE_FRACTAL_INCLUDED
#define TGSL_PERLIN_NOISE_FRACTAL_INCLUDED

//@op PerlinNoiseFractal
vec4 tgfxPerlinNoiseFractal(sampler2D permSampler, sampler2D noiseSampler, highp vec2 texCoord,
                            vec2 baseFrequency, int numOctaves) {
  highp vec2 noiseVec = tgfxNoiseCoord(texCoord, baseFrequency);
  vec4 color = vec4(0.0);
  float ratio = 1.0;
  // PerlinNoiseShader::MAX_OCTAVES is 255. The dynamic break still exits at numOctaves, so this
  // keeps the constant bound GLSL ES needs without truncating every request above eight octaves.
  for (int octave = 0; octave < 255; ++octave) {
    if (octave >= numOctaves) {
      break;
    }
    vec4 noiseResult = tgfxNoiseOctave(permSampler, noiseSampler, noiseVec, vec2(0.0));
    color += noiseResult * ratio;
    noiseVec *= 2.0;
    ratio *= 0.5;
  }
  color = color * 0.5 + 0.5;
  return tgfxNoisePremul(color);
}

#endif  // TGSL_PERLIN_NOISE_FRACTAL_INCLUDED
