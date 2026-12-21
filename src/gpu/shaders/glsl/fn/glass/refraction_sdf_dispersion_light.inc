// The refraction kernel for the SDF shape with chromatic dispersion and edge lighting on: the shared
// offset and source read helpers, plus the edge light term when it is on.
//@op GlassRefractionSDFDispersionLight
vec4 tgfxGlassRefractionSDFDispersionLight(sampler2D sourceSampler, highp vec2 texCoord,
                                           vec4 geometry, highp vec4 GlassOpticsP0,
                                           highp vec2 GlassOpticsP1, highp vec4 GlassOpticsP2,
                                           int readSwizzle) {
  vec2 sourceUV = texCoord * GlassOpticsP0.xy;
  vec2 uvOffset = tgfxGlassRefractionOffsetSDF(geometry, GlassOpticsP0, GlassOpticsP1);
  vec4 srcColor = tgfxGlassRefractionSampleDispersion(sourceSampler, sourceUV, uvOffset,
                                                      GlassOpticsP0.z, readSwizzle);
  vec3 finalColor = srcColor.rgb + vec3(geometry.w * GlassOpticsP2.z);
  return vec4(finalColor, srcColor.a);
}
