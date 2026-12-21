// One octave's four-channel noise: the lattice position, the permutation and noise reads and the
// per-channel corner interpolation. stitchData wraps the lattice back into the tile; the un-stitched
// form passes vec2(0.0), for which the wrap term is an identity (step(0, x) * 0).
vec4 tgfxNoiseOctave(sampler2D permSampler, sampler2D noiseSampler, highp vec2 noiseVec,
                     highp vec2 stitchData) {
  highp vec4 floorVal;
  floorVal.xy = floor(noiseVec);
  floorVal.zw = floorVal.xy + vec2(1.0);
  highp vec2 fractVal = fract(noiseVec);
  vec2 noiseSmooth = smoothstep(0.0, 1.0, fractVal);
  floorVal -= step(stitchData.xyxy, floorVal) * stitchData.xyxy;
  floorVal = mod(floorVal, 256.0);
  highp float permX = texture(permSampler, vec2((floorVal.x + 0.5) / 256.0, 0.5)).r;
  highp float permZ = texture(permSampler, vec2((floorVal.z + 0.5) / 256.0, 0.5)).r;
  highp vec2 latticeIdx = tgfxNoiseLatticeIdx(vec2(permX, permZ));
  highp vec4 bcoords = tgfxNoiseBcoords(latticeIdx, floorVal);
  vec4 noiseResult;
  noiseResult.x = tgfxNoiseChannel(noiseSampler, bcoords, fractVal, noiseSmooth, 0.125);
  noiseResult.y = tgfxNoiseChannel(noiseSampler, bcoords, fractVal, noiseSmooth, 0.375);
  noiseResult.z = tgfxNoiseChannel(noiseSampler, bcoords, fractVal, noiseSmooth, 0.625);
  noiseResult.w = tgfxNoiseChannel(noiseSampler, bcoords, fractVal, noiseSmooth, 0.875);
  return noiseResult;
}
