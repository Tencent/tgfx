// The refraction kernel for the UDF shape with chromatic dispersion and edge lighting on: the shared
// offset and source read helpers, plus the edge light term when it is on.
//@op GlassRefractionUDFDispersionLight
vec4 tgfxGlassRefractionUDFDispersionLight(sampler2D sourceSampler, highp vec2 texCoord,
                                           vec4 geometry, highp vec4 GlassOpticsP0,
                                           highp vec2 GlassOpticsP1, highp vec4 GlassOpticsP2,
                                           int readSwizzle) {
  vec2 sourceUV = texCoord * GlassOpticsP0.xy;
  vec2 uvOffset = tgfxGlassRefractionOffsetUDF(geometry, GlassOpticsP0, GlassOpticsP1);
  vec4 srcColor = tgfxGlassRefractionSampleDispersion(sourceSampler, sourceUV, uvOffset,
                                                      GlassOpticsP0.z, readSwizzle);
  vec3 finalColor = srcColor.rgb + vec3(geometry.w * GlassOpticsP2.z);
  return vec4(finalColor, srcColor.a);
}

// The refraction kernel for the UDF shape with chromatic dispersion and edge lighting off: the shared
// offset and source read helpers, plus the edge light term when it is on.
//@op GlassRefractionUDFDispersionNoLight
vec4 tgfxGlassRefractionUDFDispersionNoLight(sampler2D sourceSampler, highp vec2 texCoord,
                                             vec4 geometry, highp vec4 GlassOpticsP0,
                                             highp vec2 GlassOpticsP1, int readSwizzle) {
  vec2 sourceUV = texCoord * GlassOpticsP0.xy;
  vec2 uvOffset = tgfxGlassRefractionOffsetUDF(geometry, GlassOpticsP0, GlassOpticsP1);
  vec4 srcColor = tgfxGlassRefractionSampleDispersion(sourceSampler, sourceUV, uvOffset,
                                                      GlassOpticsP0.z, readSwizzle);
  return vec4(srcColor.rgb, srcColor.a);
}

// The refraction kernel for the UDF shape with a single source read and edge lighting on: the shared
// offset and source read helpers, plus the edge light term when it is on.
//@op GlassRefractionUDFPlainLight
vec4 tgfxGlassRefractionUDFPlainLight(sampler2D sourceSampler, highp vec2 texCoord, vec4 geometry,
                                      highp vec4 GlassOpticsP0, highp vec2 GlassOpticsP1,
                                      highp vec4 GlassOpticsP2, int readSwizzle) {
  vec2 sourceUV = texCoord * GlassOpticsP0.xy;
  vec2 uvOffset = tgfxGlassRefractionOffsetUDF(geometry, GlassOpticsP0, GlassOpticsP1);
  vec4 srcColor = tgfxGlassRefractionSample(sourceSampler, sourceUV, uvOffset, readSwizzle);
  vec3 finalColor = srcColor.rgb + vec3(geometry.w * GlassOpticsP2.z);
  return vec4(finalColor, srcColor.a);
}

// The refraction kernel for the UDF shape with a single source read and edge lighting off: the shared
// offset and source read helpers, plus the edge light term when it is on.
//@op GlassRefractionUDFPlainNoLight
vec4 tgfxGlassRefractionUDFPlainNoLight(sampler2D sourceSampler, highp vec2 texCoord,
                                        vec4 geometry, highp vec4 GlassOpticsP0,
                                        highp vec2 GlassOpticsP1, int readSwizzle) {
  vec2 sourceUV = texCoord * GlassOpticsP0.xy;
  vec2 uvOffset = tgfxGlassRefractionOffsetUDF(geometry, GlassOpticsP0, GlassOpticsP1);
  vec4 srcColor = tgfxGlassRefractionSample(sourceSampler, sourceUV, uvOffset, readSwizzle);
  return vec4(srcColor.rgb, srcColor.a);
}
