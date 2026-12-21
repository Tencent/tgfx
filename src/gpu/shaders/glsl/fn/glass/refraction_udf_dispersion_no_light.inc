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
