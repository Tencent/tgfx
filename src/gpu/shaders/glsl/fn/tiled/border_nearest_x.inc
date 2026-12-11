// The nearest border on the x axis: a snapped texel outside the subset reads the transparent border
// color.
//@op TiledBorderNearestX
vec4 tgfxTiledBorderNearestX(highp vec4 color, highp vec2 inCoord, highp vec4 subset) {
  highp float snappedX = floor(inCoord.x + 0.001) + 0.5;
  if (snappedX < subset.x || snappedX > subset.z) {
    return vec4(0.0);
  }
  return color;
}
