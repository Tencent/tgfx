// The ShaderMode::ClampToBorderNearest axis transform: the border pass owns the arithmetic, so
// this step passes the coordinate through.
//@op TiledAxisCoordClampToBorderNearest
vec4 tgfxTiledAxisCoordClampToBorderNearest(highp float coord) {
  return vec4(coord, 0.0, 0.0, 0.0);
}
