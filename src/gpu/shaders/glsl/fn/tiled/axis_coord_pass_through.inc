// The axis transform for the modes that need none: None, Clamp, ClampToBorderNearest and
// ClampToBorderLinear pass the coordinate through, because the clamp arithmetic or the border pass
// owns it. Every axis transform returns (subsetCoord, extraCoord, weight, 0); only the mipmap seam
// modes fill the last two.
//@op TiledAxisCoordPassThrough
highp vec4 tgfxTiledAxisCoordPassThrough(highp float coord) {
  return vec4(coord, 0.0, 0.0, 0.0);
}
