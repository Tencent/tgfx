// The Perlin noise kernel for turbulence without tile stitching: each octave contributes the
// absolute value of its noise, and the result skips the fractal form's remap to half coverage. The
// text route appends the abs() only for the turbulence form, so this variant carries it.
#ifndef TGSL_PERLIN_NOISE_TURBULENCE_INCLUDED
#define TGSL_PERLIN_NOISE_TURBULENCE_INCLUDED

//@op PerlinNoiseTurbulence
vec4 tgfxPerlinNoiseTurbulence(sampler2D permSampler, sampler2D noiseSampler, highp vec2 texCoord,
                               vec2 baseFrequency, int numOctaves) {
  highp vec2 noiseVec = tgfxNoiseCoord(texCoord, baseFrequency);
  vec4 color = vec4(0.0);
  float ratio = 1.0;
  for (int octave = 0; octave < 255; ++octave) {
    if (octave >= numOctaves) {
      break;
    }
    vec4 noiseResult = tgfxNoiseOctave(permSampler, noiseSampler, noiseVec, vec2(0.0));
    color += abs(noiseResult) * ratio;
    noiseVec *= 2.0;
    ratio *= 0.5;
  }
  return tgfxNoisePremul(color);
}

#endif  // TGSL_PERLIN_NOISE_TURBULENCE_INCLUDED
