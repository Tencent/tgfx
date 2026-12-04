
// The vertex position path: the model-view matrix and the per-instance offset in one call. The
// offset is a zero vector for the processors that carry none. The RTAdjust viewport mapping stays
// in the caller's IR: a multiply-add that crosses into a compiled operator module is contracted
// differently than the SPIR-V route's separately emitted ops, which moves the Vulkan pixels.
//@function tgfxTransformPosition
//@op TransformPosition
//@vert
highp vec2 tgfxTransformPosition(highp mat3 matrix, highp vec2 position, highp vec2 offset) {
  highp vec3 position3 = vec3(position, 1.0);
  return (matrix * position3).xy + offset;
}
