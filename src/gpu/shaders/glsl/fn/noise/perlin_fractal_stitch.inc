// The Perlin noise kernel for fractal noise with tile stitching: the octave loop wraps the lattice
// coordinates back into the tile and doubles the stitch data each octave. The text route appends
// that math only for the stitched form, so this variant carries it.
#ifndef TGSL_PERLIN_NOISE_FRACTAL_STITCH_INCLUDED
#define TGSL_PERLIN_NOISE_FRACTAL_STITCH_INCLUDED

//@op PerlinNoiseFractalStitch
vec4 tgfxPerlinNoiseFractalStitch(sampler2D permSampler, sampler2D noiseSampler,
                                  highp vec2 texCoord, vec2 baseFrequency, vec2 stitchData,
                                  int numOctaves) {
  highp vec2 noiseVec = tgfxNoiseCoord(texCoord, baseFrequency);
  vec4 color = vec4(0.0);
  float ratio = 1.0;
  for (int octave = 0; octave < 255; ++octave) {
    if (octave >= numOctaves) {
      break;
    }
    vec4 noiseResult = tgfxNoiseOctave(permSampler, noiseSampler, noiseVec, stitchData);
    color += noiseResult * ratio;
    noiseVec *= 2.0;
    ratio *= 0.5;
    stitchData *= 2.0;
  }
  color = color * 0.5 + 0.5;
  return tgfxNoisePremul(color);
}

#endif  // TGSL_PERLIN_NOISE_FRACTAL_STITCH_INCLUDED
