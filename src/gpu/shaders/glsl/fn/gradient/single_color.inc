// The single-interval gradient color: a straight lerp between the two stops.
//@op SingleGradientColor
vec4 tgfxSingleGradientColor(float t, vec4 start, vec4 end) {
  return (1.0 - t) * start + t * end;
}
