// The refraction kernel for the SDF shape with chromatic dispersion on and edge lighting off: the
// displacement math with the component-wise clamp, the three-channel source sampling and the final
// color assembly. The text route decides each variant flag with a C++ if, so this operator carries
// one combination and neither the light term nor the optics uniform it reads reaches the shader.
//@op GlassRefractionSDFDispersionNoLight
vec4 tgfxGlassRefractionSDFDispersionNoLight(sampler2D sourceSampler, highp vec2 texCoord,
                                             vec4 geometry, vec4 GlassOpticsP0, vec2 GlassOpticsP1,
                                             int readSwizzle) {
  vec2 sourceUV = texCoord * GlassOpticsP0.xy;
  vec2 refractDir = geometry.xy;
  float offsetDist = geometry.z;
  vec2 displacement = refractDir * offsetDist;
  displacement = clamp(displacement, vec2(-GlassOpticsP0.w), vec2(GlassOpticsP0.w));
  vec2 uvOffset = vec2(displacement.x * GlassOpticsP1.x, -displacement.y * GlassOpticsP1.y);
  vec2 uvR = sourceUV + uvOffset * (1.0 + GlassOpticsP0.z);
  vec2 uvG = sourceUV + uvOffset;
  vec2 uvB = sourceUV + uvOffset * (1.0 - GlassOpticsP0.z);
  vec4 srcG = tgfxReadSwizzle(texture(sourceSampler, uvG), readSwizzle);
  vec3 finalColor;
  finalColor.r = tgfxReadSwizzle(texture(sourceSampler, uvR), readSwizzle).r;
  finalColor.g = srcG.g;
  finalColor.b = tgfxReadSwizzle(texture(sourceSampler, uvB), readSwizzle).b;
  float srcAlpha = srcG.a;
  return vec4(finalColor, srcAlpha);
}
