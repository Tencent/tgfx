// The tent weight of one tap: the kernel falls off linearly from the center and is zero past the
// radius. The slow path walks every integer tap, so a tap outside the radius contributes nothing.
//@function tgxxGlassUDFTapWeight
//@op GlassUDFTapWeight
//@frag
float tgxxGlassUDFTapWeight(float radius, float tapIndex) {
  return max(0.0, radius - abs(tapIndex));
}
