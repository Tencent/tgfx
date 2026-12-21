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
