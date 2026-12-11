// The ShaderMode::ClampToBorderLinear axis transform: the border pass owns the arithmetic, so this
// step passes the coordinate through.
//@op TiledAxisCoordClampToBorderLinear
vec4 tgfxTiledAxisCoordClampToBorderLinear(highp float coord) {
  return vec4(coord, 0.0, 0.0, 0.0);
}
