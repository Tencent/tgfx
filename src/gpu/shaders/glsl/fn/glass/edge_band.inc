// The edge-light band floor and the falloff that turns an edge distance into a weight. Both geometry
// paths read the same two definitions, so retuning them changes the SDF and the UDF path together.
float tgfxGlassEdgeBand(float bandLayerPixels) {
  return max(1.0, bandLayerPixels);
}

float tgfxGlassEdgeBandWeight(float edgeDistance, float band) {
  return smoothstep(-(band + 0.001), -0.2 * band, -edgeDistance);
}
