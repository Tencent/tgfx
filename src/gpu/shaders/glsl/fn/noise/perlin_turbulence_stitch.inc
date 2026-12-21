// The Perlin noise kernel for turbulence with tile stitching: each octave contributes the absolute
// value of its noise and wraps the lattice coordinates back into the tile. The text route appends
// the abs() and the stitch math only for the forms that need them, so this variant carries both.
//@op PerlinNoiseTurbulenceStitch
vec4 tgfxPerlinNoiseTurbulenceStitch(sampler2D permSampler, sampler2D noiseSampler,
                                     highp vec2 texCoord, highp vec2 baseFrequency,
                                     highp vec2 stitchData, int numOctaves) {
  highp vec2 noiseVec = tgfxNoiseCoord(texCoord, baseFrequency);
  vec4 color = vec4(0.0);
  float ratio = 1.0;
  for (int octave = 0; octave < 255; ++octave) {
    if (octave >= numOctaves) {
      break;
    }
    vec4 noiseResult = tgfxNoiseOctave(permSampler, noiseSampler, noiseVec, stitchData);
    color += abs(noiseResult) * ratio;
    noiseVec *= 2.0;
    ratio *= 0.5;
    stitchData *= 2.0;
  }
  return tgfxNoisePremul(color);
}
