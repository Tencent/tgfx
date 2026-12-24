// The edge-light band floor. Both geometry paths read it, so retuning it changes the SDF and the
// UDF path together.
//@export
float tgfxGlassEdgeBand(highp float bandLayerPixels) {
  return max(1.0, bandLayerPixels);
}

// The falloff that turns an edge distance into a weight. Both geometry paths read it, so retuning
// it changes the SDF and the UDF path together.
//@export
float tgfxGlassEdgeBandWeight(float edgeDistance, float band) {
  return smoothstep(-(band + 0.001), -0.2 * band, -edgeDistance);
}
