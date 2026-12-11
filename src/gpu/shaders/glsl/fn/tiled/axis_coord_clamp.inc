// The ShaderMode::Clamp axis transform: the clamp arithmetic runs on the sampled coordinate, so
// this step passes the coordinate through.
//@op TiledAxisCoordClamp
vec4 tgfxTiledAxisCoordClamp(highp float coord) {
  return vec4(coord, 0.0, 0.0, 0.0);
}
