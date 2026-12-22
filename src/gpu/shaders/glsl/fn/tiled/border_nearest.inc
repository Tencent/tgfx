// The nearest border on both axes: a snapped texel outside the subset reads the transparent border
// color.
//@op TiledBorderNearestBoth
vec4 tgfxTiledBorderNearestBoth(vec4 color, highp vec2 inCoord, highp vec4 subset) {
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

// The nearest border on the x axis: a snapped texel outside the subset reads the transparent border
// color.
//@op TiledBorderNearestX
vec4 tgfxTiledBorderNearestX(vec4 color, highp vec2 inCoord, highp vec4 subset) {
  highp float snappedX = floor(inCoord.x + 0.001) + 0.5;
  if (snappedX < subset.x || snappedX > subset.z) {
    return vec4(0.0);
  }
  return color;
}

// The nearest border on the y axis: a snapped texel outside the subset reads the transparent border
// color.
//@op TiledBorderNearestY
vec4 tgfxTiledBorderNearestY(vec4 color, highp vec2 inCoord, highp vec4 subset) {
  highp float snappedY = floor(inCoord.y + 0.001) + 0.5;
  if (snappedY < subset.y || snappedY > subset.w) {
    return vec4(0.0);
  }
  return color;
}
