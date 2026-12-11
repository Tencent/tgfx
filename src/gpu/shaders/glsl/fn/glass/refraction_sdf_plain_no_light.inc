// The refraction kernel for the SDF shape with a single source read and edge lighting off: the
// displacement math with the component-wise clamp, one source sample and the final color assembly.
// The text route decides each variant flag with a C++ if, so this operator carries one combination
// and neither the light term nor the optics uniform it reads reaches the shader.
//@op GlassRefractionSDFPlainNoLight
vec4 tgfxGlassRefractionSDFPlainNoLight(sampler2D sourceSampler, highp vec2 texCoord, vec4 geometry,
                                        vec4 GlassOpticsP0, vec2 GlassOpticsP1, int readSwizzle) {
  vec2 sourceUV = texCoord * GlassOpticsP0.xy;
  vec2 refractDir = geometry.xy;
  float offsetDist = geometry.z;
  vec2 displacement = refractDir * offsetDist;
  displacement = clamp(displacement, vec2(-GlassOpticsP0.w), vec2(GlassOpticsP0.w));
  vec2 uvOffset = vec2(displacement.x * GlassOpticsP1.x, -displacement.y * GlassOpticsP1.y);
  vec4 srcColor = tgfxReadSwizzle(texture(sourceSampler, sourceUV + uvOffset), readSwizzle);
  return vec4(srcColor.rgb, srcColor.a);
}
