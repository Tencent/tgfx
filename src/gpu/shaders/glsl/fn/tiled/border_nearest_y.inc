// The nearest border on the y axis: a snapped texel outside the subset reads the transparent border
// color.
//@op TiledBorderNearestY
vec4 tgfxTiledBorderNearestY(highp vec4 color, highp vec2 inCoord, highp vec4 subset) {
  highp float snappedY = floor(inCoord.y + 0.001) + 0.5;
  if (snappedY < subset.y || snappedY > subset.w) {
    return vec4(0.0);
  }
  return color;
}
