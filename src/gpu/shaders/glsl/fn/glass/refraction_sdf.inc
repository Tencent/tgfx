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

// The refraction kernel for the SDF shape with chromatic dispersion and edge lighting off: the shared
// offset and source read helpers, plus the edge light term when it is on.
//@op GlassRefractionSDFDispersionNoLight
vec4 tgfxGlassRefractionSDFDispersionNoLight(sampler2D sourceSampler, highp vec2 texCoord,
                                             vec4 geometry, highp vec4 GlassOpticsP0,
                                             highp vec2 GlassOpticsP1, int readSwizzle) {
  vec2 sourceUV = texCoord * GlassOpticsP0.xy;
  vec2 uvOffset = tgfxGlassRefractionOffsetSDF(geometry, GlassOpticsP0, GlassOpticsP1);
  vec4 srcColor = tgfxGlassRefractionSampleDispersion(sourceSampler, sourceUV, uvOffset,
                                                      GlassOpticsP0.z, readSwizzle);
  return vec4(srcColor.rgb, srcColor.a);
}

// The refraction kernel for the SDF shape with a single source read and edge lighting on: the shared
// offset and source read helpers, plus the edge light term when it is on.
//@op GlassRefractionSDFPlainLight
vec4 tgfxGlassRefractionSDFPlainLight(sampler2D sourceSampler, highp vec2 texCoord, vec4 geometry,
                                      highp vec4 GlassOpticsP0, highp vec2 GlassOpticsP1,
                                      highp vec4 GlassOpticsP2, int readSwizzle) {
  vec2 sourceUV = texCoord * GlassOpticsP0.xy;
  vec2 uvOffset = tgfxGlassRefractionOffsetSDF(geometry, GlassOpticsP0, GlassOpticsP1);
  vec4 srcColor = tgfxGlassRefractionSample(sourceSampler, sourceUV, uvOffset, readSwizzle);
  vec3 finalColor = srcColor.rgb + vec3(geometry.w * GlassOpticsP2.z);
  return vec4(finalColor, srcColor.a);
}

// The refraction kernel for the SDF shape with a single source read and edge lighting off: the shared
// offset and source read helpers, plus the edge light term when it is on.
//@op GlassRefractionSDFPlainNoLight
vec4 tgfxGlassRefractionSDFPlainNoLight(sampler2D sourceSampler, highp vec2 texCoord,
                                        vec4 geometry, highp vec4 GlassOpticsP0,
                                        highp vec2 GlassOpticsP1, int readSwizzle) {
  vec2 sourceUV = texCoord * GlassOpticsP0.xy;
  vec2 uvOffset = tgfxGlassRefractionOffsetSDF(geometry, GlassOpticsP0, GlassOpticsP1);
  vec4 srcColor = tgfxGlassRefractionSample(sourceSampler, sourceUV, uvOffset, readSwizzle);
  return vec4(srcColor.rgb, srcColor.a);
}
