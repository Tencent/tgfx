// The ShaderMode::None axis transform: the coordinate passes through. Every axis transform returns
// (subsetCoord, extraCoord, weight, 0); only the mipmap seam modes fill the last two.
//@op TiledAxisCoordNone
vec4 tgfxTiledAxisCoordNone(highp float coord) {
  return vec4(coord, 0.0, 0.0, 0.0);
}
