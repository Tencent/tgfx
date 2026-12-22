// The SDF form's source-space offset: the vector clamp keeps the original pixel output.
//@export
vec2 tgfxGlassRefractionOffsetSDF(vec4 geometry, highp vec4 GlassOpticsP0,
                                  highp vec2 GlassOpticsP1) {
  vec2 displacement = geometry.xy * geometry.z;
  displacement = clamp(displacement, vec2(-GlassOpticsP0.w), vec2(GlassOpticsP0.w));
  return vec2(displacement.x * GlassOpticsP1.x, -displacement.y * GlassOpticsP1.y);
}

// The UDF form's source-space offset: the scalar clamp bounds a diagonal displacement the same way
// the vector clamp bounds the SDF form.
//@export
vec2 tgfxGlassRefractionOffsetUDF(vec4 geometry, highp vec4 GlassOpticsP0,
                                  highp vec2 GlassOpticsP1) {
  float offsetDist = clamp(geometry.z, 0.0, GlassOpticsP0.w);
  vec2 displacement = geometry.xy * offsetDist;
  return vec2(displacement.x * GlassOpticsP1.x, -displacement.y * GlassOpticsP1.y);
}
