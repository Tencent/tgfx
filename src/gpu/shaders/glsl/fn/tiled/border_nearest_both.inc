// The nearest border on both axes: a snapped texel outside the subset reads the transparent border
// color.
//@op TiledBorderNearestBoth
vec4 tgfxTiledBorderNearestBoth(highp vec4 color, highp vec2 inCoord, highp vec4 subset) {
  vec4 result = color;
  highp float snappedX = floor(inCoord.x + 0.001) + 0.5;
  if (snappedX < subset.x || snappedX > subset.z) {
    result = vec4(0.0);
  }
  highp float snappedY = floor(inCoord.y + 0.001) + 0.5;
  if (snappedY < subset.y || snappedY > subset.w) {
    result = vec4(0.0);
  }
  return result;
}
