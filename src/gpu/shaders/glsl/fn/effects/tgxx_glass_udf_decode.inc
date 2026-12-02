// Decodes one sampled UDF texel: the fine field is a 24-bit value packed into RGB, the coarse
// field an 8-bit value in alpha.
//@function tgxxGlassUDFDecode
//@op GlassUDFDecode
//@frag
float tgxxGlassUDFDecode(vec4 color, int refractionPacked) {
  if (refractionPacked != 0) {
    return dot(color.rgb, vec3(1.0, 1.0/255.0, 1.0/65025.0));
  }
  return color.a;
}
