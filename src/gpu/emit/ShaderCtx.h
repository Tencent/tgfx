/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>
#include "gpu/SLType.h"
#include "gpu/SamplerHandle.h"
#include "gpu/ShaderVar.h"
#include "gpu/Swizzle.h"
#include "gpu/emit/OpValue.h"
#include "gpu/emit/ProcessorChildren.h"
#include "gpu/ir/CoordValue.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

class FragmentProcessor;
class GeometryProcessor;
class Processor;
class ProgramBuilder;
class Texture;

class Varying;
class XferProcessor;

/// What one construct operand contributes: whether it is a typed value at all, and how many
/// components it supplies. Only a Value<Tag> is an operand, so anything else supplies nothing and
/// fails the width check its call site carries.
template <typename T>
struct ConstructOperand {
  static constexpr bool IS_VALUE = false;
  static constexpr size_t WIDTH = 0;
};

template <typename Tag>
struct ConstructOperand<Value<Tag>> {
  static constexpr bool IS_VALUE = true;
  static constexpr size_t WIDTH = SLTypeComponentCount(TagTraits<Tag>::TYPE);
};

/// One emission's typed surface. A processor that reads its inputs through the accessors below and
/// returns its color from emitCode() names no value id, no type spelling and no IR enum: every
/// concept of the IR layer stays behind this class.
///
/// The three stage roles share one class because they share every input shape: a fragment processor
/// reads a coordinate, a geometry processor reads an attribute and an xfer processor reads a
/// destination color. A stage that has no such input reports through the builder from the accessor
/// that asked for it, so a processor needs no entry guard.
class ShaderCtx {
 public:
  ShaderCtx() = default;
  explicit ShaderCtx(ProgramIRBuilder& builder) : ir(&builder) {
  }

  // ── Declaration ────────────────────────────────────────────────────────────────────────────
  /// A varying of the tag's type both stages read and write, with the attribute it carries stored
  /// into it. A varying is an interface value, so its name is a real key: the declaration table
  /// resolves it and a repeat registration returns the same value. The name passes through the
  /// emitter's mangler first, so a varying declared inside a processor cannot collide with another
  /// processor's. Declaring the varying and storing its source in one call is the shape every
  /// geometry processor wants: the value it reads later is the one it declared.
  template <typename Tag>
  Value<Tag> varying(const std::string& name, const ShaderVar& source, bool isFlat = false) const {
    if (ir == nullptr) {
      return {};
    }
    auto declared = Value<Tag>::Make(
        ir, ir->AddVarying({MangleName(name), TagTraits<Tag>::TYPE, Precision::High, 0, isFlat}));
    if (!declared.valid()) {
      return {};
    }
    auto value = attribute<Tag>(source);
    if (!value.valid()) {
      return {};
    }
    ir->StoreVarying({ValueAccess::Use(ir, declared)}, ValueAccess::Use(ir, value));
    return declared;
  }

  /// A varying of the tag's type the caller stores into itself. The name is a real key here too.
  template <typename Tag>
  Value<Tag> varying(const std::string& name, bool isFlat = false) const {
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(
        ir, ir->AddVarying({MangleName(name), TagTraits<Tag>::TYPE, Precision::High, 0, isFlat}));
  }

  /// Stores a source into the varying the caller declared. The tag constrains both ends, so a
  /// source of another width fails the compile instead of storing a value the varying cannot carry.
  template <typename Tag>
  void storeVarying(Value<Tag> varying, Value<Tag> source) const {
    if (ir == nullptr) {
      return;
    }
    ir->StoreVarying({ValueAccess::Use(ir, varying)}, ValueAccess::Use(ir, source));
  }

  /// Records one coord transform's published coordinate: the interface name the fragment stage
  /// spells and the value its context reads. The width comes from the tag, so a caller states the
  /// fact and never the type.
  template <typename Tag>
  void specifyCoord(const std::string& name, Value<Tag> value) const {
    if (rawCoordSink == nullptr) {
      return;
    }
    rawCoordSink->push_back({name, TagTraits<Tag>::TYPE, ValueAccess::Use(ir, value)});
  }

  /// Publishes the strict subset a geometry processor computed, for the fragment stage to read.
  /// An invalid handle publishes nothing, so a processor that computes no subset leaves the
  /// program's value untouched.
  void publishStrictSubset(Value<Float4> subset);

  /// The program-level uniform of the tag's type a name already declared, such as the viewport
  /// adjustment every geometry processor maps its position through. A name the program never
  /// declared fails the emission, and so does a declared type the tag does not match.
  template <typename Tag>
  Value<Tag> uniform(const std::string& name) const {
    if (ir == nullptr) {
      return {};
    }
    const auto value = ir->FindUniform(name);
    if (value == INVALID_VALUE_ID) {
      ir->MarkFailed("the uniform '" + name + "' is not declared");
      return {};
    }
    return Value<Tag>::Make(ir, value);
  }

  /// A vertex-stage uniform of the tag's type this processor declares under its own context, such
  /// as the subset matrix a quad without uv coordinates registers.
  template <typename Tag>
  Value<Tag> vertexUniform(const std::string& name) const {
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(ir, ir->AddOpUniform(name, TagTraits<Tag>::TYPE, ShaderStage::Vertex));
  }

  /// A fragment-stage uniform of the tag's type this processor declares under its own context.
  template <typename Tag>
  Value<Tag> fragmentUniform(const std::string& name) const {
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(ir,
                            ir->AddOpUniform(name, TagTraits<Tag>::TYPE, ShaderStage::Fragment));
  }

  /// A fragment-stage array uniform of the tag's type, one handle per element at a compile-time
  /// index: the operators take a scalar per parameter, and a dynamic index into a std140 block
  /// array is what the backends miscompile.
  template <typename Tag, size_t N>
  std::array<Value<Tag>, N> fragmentUniformArray(const std::string& name) const {
    std::array<Value<Tag>, N> handles = {};
    if (ir == nullptr) {
      return handles;
    }
    const auto array = ir->AddOpUniform(name, TagTraits<Tag>::TYPE, ShaderStage::Fragment,
                                        static_cast<uint32_t>(N));
    for (size_t index = 0; index < N; ++index) {
      handles[index] = Value<Tag>::Make(
          ir, ir->Index(array, ir->CreateIntConstant(static_cast<int32_t>(index))));
    }
    return handles;
  }

  /// Whether this context has a builder to create nodes through. A processor that opens a loop or
  /// declares a local asks here instead of testing the builder itself.
  bool hasBuilder() const {
    return ir != nullptr;
  }

  /// Whether the emitter that mangles names and owns the samplers is present.
  bool hasProgram() const {
    return programBuilder != nullptr;
  }

  /// Whether the program registered this sampler as a 2D texture. A caller that can only describe a
  /// 2D read refuses the others instead of spelling their type.
  bool is2DSampler(SamplerHandle handle) const;

  /// Registers a texture as one of this stage's samplers and returns its handle. A processor that
  /// samples a texture of its own asks here instead of reaching for the emitter.
  SamplerHandle makeSampler(std::shared_ptr<Texture> texture, const std::string& name) const;

  // ── Operator calls ────────────────────────────────────────────────────────────────────────
  /// Records one operator call. The generated glue for every operator routes through here, so a
  /// processor names an operator and never the builder or a value id.
  template <typename Tag, typename... Args>
  Value<Tag> op(OperatorID id, const Args&... args) const {
    if (!ir) {
      return {};
    }
    return Value<Tag>::Make(ir, ir->CreateCall(id, {ValueAccess::Use(ir, args)...}));
  }

  // ── Reads ─────────────────────────────────────────────────────────────────────────────────
  /// The attribute a geometry processor declared, at its declared width. A width the declaration
  /// does not carry fails the emission instead of narrowing silently, so a caller cannot read
  /// components the attribute never had.
  template <typename Tag>
  Value<Tag> attribute(const ShaderVar& var) const {
    if (ir == nullptr) {
      return {};
    }
    const auto value = ir->FindAttribute(var.name());
    if (value == INVALID_VALUE_ID) {
      ir->MarkFailed("the attribute '" + var.name() + "' is not declared");
      return {};
    }
    if (var.type() != TagTraits<Tag>::TYPE) {
      ir->MarkFailed("the attribute '" + var.name() + "' is not the declared width");
      return {};
    }
    return Value<Tag>::Make(ir, value);
  }

  /// The attribute narrowed to a vec2, the shape every coordinate transform reads. A position
  /// attribute may carry a coverage channel, so this is the one place the context narrows on its
  /// own; every other accessor returns the declared width.
  Value<Float2> coordAttribute(const ShaderVar& var) const;

  /// One sampler the stage declared, typed as its texture format needs. The tag states the sampler
  /// type, so a call site that samples a rect or an external texture says so in one place.
  template <typename Tag>
  Value<Tag> sampler(size_t index) const {
    static_assert(TagTraits<Tag>::TYPE == SLType::Texture2DSampler ||
                      TagTraits<Tag>::TYPE == SLType::Texture2DRectSampler ||
                      TagTraits<Tag>::TYPE == SLType::TextureExternalSampler,
                  "a sampler handle carries one of the three texture sampler types");
    if (ir == nullptr) {
      return {};
    }
    const auto handle = samplerHandle(index);
    const auto id = samplerValueOf(handle);
    if (id == INVALID_VALUE_ID) {
      ir->ReportMissing("sampler value");
      return {};
    }
    return Value<Tag>::Make(ir, id);
  }

  /// One texture read at the coordinate through a sampler handle the stage declared, with the
  /// sampler's channel selection applied. A processor that samples one texture at several
  /// coordinates names the handle once. The read follows the sampler's registered type, so one call
  /// serves every texture format.
  /// A name, when given, is the local the read lands in, so the shader spells the texel under it
  /// instead of a generated name.
  Value<Float4> sample(SamplerHandle handle, Value<Float2> coord, const char* name = nullptr) const;

  /// Emit the body once. The shader evaluates it only on the taken path.
  template <typename State, typename Body>
  State when(const Cond& test, const State& fallback, Body&& body) const {
    if (!ir) {
      return {};
    }
    if (!test.valid() || test.ir_ != ir) {
      ir->MarkFailed("invalid branch condition");
      return {};
    }
    ProgramIRBuilder::Region branch(ir, test.op_, test.left_, test.right_, pack(fallback));
    if (!branch.opened()) {
      return {};
    }
    static_assert(std::is_same_v<std::decay_t<decltype(body())>, State>);
    return unpack<State>(branch.finish(pack(body())));
  }

  /// Fold over an inclusive integer range. Only the returned state crosses the back edge.
  template <typename State, typename Body>
  State fold(Value<Int1> first, Value<Int1> last, const State& initial, Body&& body,
             int32_t step = 1) const {
    if (!ir) {
      return {};
    }
    auto inputs = pack(initial);
    ProgramIRBuilder::Region loop(ir, ValueAccess::Use(ir, first), ValueAccess::Use(ir, last),
                                  ir->CreateIntConstant(step), "i", inputs);
    if (!loop.opened() || ir->Failed()) {
      return {};
    }
    for (size_t i = 0; i < inputs.size(); ++i) {
      inputs[i] = loop.argument(i);
    }
    auto next = body(Value<Int1>::Make(ir, loop.counter()), unpack<State>(inputs));
    static_assert(std::is_same_v<decltype(next), State>);
    return unpack<State>(loop.finish(pack(next)));
  }

  template <typename State>
  void breakWhen(const Cond& test, const State& exit) const {
    if (!ir) {
      return;
    }
    if (!test.valid() || test.ir_ != ir) {
      ir->MarkFailed("invalid exit condition");
      return;
    }
    ir->CreateBreakWhen(test.op_, test.left_, test.right_, pack(exit));
  }

  /// The float value an int value converts to.
  Value<Float1> toFloat(Value<Int1> value) const {
    return ToFloat(ir, value);
  }

  /// The identity mat3 an absent gamut transform takes.
  Value<Float3x3> identityMatrix() const;

  /// The value a sampler handle resolves to, for a read that composes its own channel selection.
  Value<Texture2D> samplerOf(SamplerHandle handle) const;

  /// A sampler's read swizzle applied over a vec4 the tiling math already produced, for a read that
  /// composes its own channel selection after the fact. An identity swizzle adds no node.
  Value<Float4> applySamplerSwizzle(SamplerHandle handle, Value<Float4> value) const;

  /// The channel-selection mode a shared function applies to every tap of this sampler:
  /// 0 RGBA, 1 RRRA, 2 RGRG, 3 RRRR.
  int samplerReadSwizzleMode(SamplerHandle handle) const;

  /// The handle of the sampler this stage declared at an index, for a caller that hands the handle
  /// to something else instead of reading through it here. An index the stage never declared yields
  /// the invalid handle.
  SamplerHandle samplerHandle(size_t index) const;

  /// The IR value a sampler handle resolves to, or invalid when the builder carries none. The
  /// definition lives in the .cpp because the builder's own type is only complete there.
  ValueID samplerValueOf(SamplerHandle handle) const;

  /// Whether the stage registered a value for this sampler handle, whatever its sampler type.
  bool hasSampler(SamplerHandle handle) const {
    return samplerValueOf(handle) != INVALID_VALUE_ID;
  }

  /// The subset clamps that precede a texture read: the strict constraint first, then the draw
  /// subset. The coordinate passes through when neither applies.
  Value<Float2> clampToSubsets(Value<Float2> coord, Value<Float4> strictSubset,
                               Value<Float4> drawSubset) const;

  /// The 2D coordinate at one coord transform: a perspective varying divides xy/zz here, so no
  /// processor branches on Float2 versus Float3.
  Value<Float2> perspCoord(size_t index) const;

  /// The coordinate a texture read samples at: the coordinate a parent supplies in place of this
  /// processor's own first transformed coordinate when it has one, and the projected coordinate
  /// otherwise. The projection is minted first either way, as perspCoord() does.
  Value<Float2> textureCoord(size_t index) const;

  /// One of a child's own transformed coordinates, as a float2 value. A coordinate of another type
  /// reports through the builder and yields the invalid handle: a parent that needs the raw vec2
  /// must not silently take a perspective varying.
  Value<Float2> childCoord(size_t childIndex, size_t coordIndex) const;

  /// The same child coordinate projected to 2D: a perspective one divides xy/zz, an affine one
  /// passes through. A parent that displaces the child's coordinate wants this one.
  Value<Float2> childProjectedCoord(size_t childIndex, size_t coordIndex) const;

  /// The coordinate a parent supplies in place of the processor's own first transformed coordinate.
  /// Optional: a top-level processor has none, and asking yields the invalid handle without a report.
  Value<Float2> coordOverride() const;

  /// The strict subset a geometry processor published. Optional, like coordOverride().
  Value<Float4> strictSubset() const;

  /// Whether the chain hands this processor an input color. A processor that modulates through the
  /// input asks here instead of comparing a value id.
  bool hasInput() const {
    return rawInput != INVALID_VALUE_ID;
  }

  /// The input color. A missing value reports through the builder and yields the invalid handle.
  Value<Float4> input() const;

  /// The input color, or the constant vec4(1) when this processor starts a chain.
  Value<Float4> inputOrWhite() const;

  /// The source coverage an xfer stage blends, the constant vec4(1) when the draw carries no
  /// processor for it.
  Value<Float4> inputCoverageOrWhite() const;

  /// The fragment's framebuffer coordinate, xy.
  Value<Float2> fragCoord() const;

  /// The source coverage an xfer stage blends. A missing value reports through the builder.
  Value<Float4> inputCoverage() const;

  /// Drops the fragment when the coverage chain reads zero, so a premultiplied transparent source
  /// leaves the destination untouched.
  void discard(Value<Float4> coverage) const;

  /// Kills the fragment when the condition holds.
  void discardWhen(const Cond& condition) const;

  /// The destination copy an advanced blend reads. A draw whose mode needs none carries no handle,
  /// so hasDestination() answers first.
  bool hasDestination() const {
    return destinationSampler.isValid();
  }

  /// One read of the destination copy at the coordinate, with the copy's channel selection applied.
  Value<Float4> sampleDestination(Value<Float2> coord) const;

  /// Whether the backend fetches the framebuffer color in the fragment shader, the path an advanced
  /// blend takes instead of sampling a destination copy.
  bool supportsFramebufferFetch() const;

  /// Whether implicit-lod texture reads must stay in uniform control flow. WGSL requires it; the
  /// other backends keep the retired text route's branch-local reads.
  bool requiresUniformControlFlow() const;

  /// The framebuffer color the fragment shader fetches, as a named local the shell binds.
  Value<Float4> destinationColor() const;

  // ── Constants ──────────────────────────────────────────────────────────────────────────────
  /// The constant vec4(0) an absent optional takes.
  Value<Float4> zero() const;
  /// The constant vec4(1) a chain's head takes.
  Value<Float4> one() const;
  Value<Float1> constant(float value) const;
  Value<Int1> constant(int32_t value) const;

  // ── Construction ───────────────────────────────────────────────────────────────────────────
  /// A scalar or a vector assembled from its operands; the operand widths must supply exactly the
  /// tag's component count, so a short or long argument list fails the compile instead of building
  /// a value the tag cannot carry.
  template <typename Tag, typename... Parts>
  Value<Tag> construct(const Parts&... parts) const {
    static_assert((ConstructOperand<Parts>::IS_VALUE && ...),
                  "a construct operand is a typed value");
    static_assert(((ConstructOperand<Parts>::WIDTH > 0) && ...),
                  "a scalar or vector cannot include a matrix or sampler");
    static_assert(
        (ConstructOperand<Parts>::WIDTH + ... + 0) == SLTypeComponentCount(TagTraits<Tag>::TYPE),
        "the operands must supply exactly the tag's component count");
    static_assert(SLTypeComponentCount(TagTraits<Tag>::TYPE) >= 1 &&
                      SLTypeComponentCount(TagTraits<Tag>::TYPE) <= 4,
                  "a construct assembles a scalar or a vector, never a matrix or a sampler");
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(
        ir, ir->CreateConstruct(TagTraits<Tag>::TYPE, {ValueAccess::Use(ir, parts)...}));
  }

  /// The tag's vector with the scalar in every component. A null builder yields the
  /// invalid handle instead of dereferencing it.
  template <typename Tag>
  Value<Tag> splat(Value<Float1> scalar) const {
    if (ir == nullptr) {
      return {};
    }
    constexpr size_t width = SLTypeComponentCount(TagTraits<Tag>::TYPE);
    static_assert(width > 0 && SLTypeInfoOf(TagTraits<Tag>::TYPE).family == TypeFamily::Float,
                  "splat needs a floating scalar or vector");
    std::vector<ValueID> operands(width, ValueAccess::Use(ir, scalar));
    return Value<Tag>::Make(ir, ir->CreateConstruct(TagTraits<Tag>::TYPE, operands));
  }

  // ── Outputs ────────────────────────────────────────────────────────────────────────────────
  /// The coverage output's vec4 form: the scalar fills every channel. A geometry processor returns
  /// it through its Result instead of storing it, so no stage owns a hidden output slot.
  Value<Float4> splatCoverage(Value<Float1> coverage) const;

  /// Writes the clip-space position the vertex stage stores.
  void position(Value<Float4> clipSpace) const;

  /// The vertex position path: the model-view product and the per-instance offset come from the
  /// position operator, and the RTAdjust viewport mapping stays in the IR. The multiply-add may not
  /// cross into an operator module: the module compiler contracts it differently from the SPIR-V
  /// route's separate ops, which moves the Vulkan pixels.
  /// @param matrix   The model-view matrix; an invalid handle takes the identity, an exact multiply.
  /// @param position The 2-component position the vertex stage transforms.
  /// @param offset   The per-instance offset; an invalid handle takes a zero vector, an exact add.
  void transformedPosition(Value<Float3x3> matrix, Value<Float2> position,
                           Value<Float2> offset = {}) const;

  /// Moves the emission to the fragment stage: the tail of every geometry processor writes the
  /// fragment outputs, and the varying stores above must stay in the vertex stage.
  void toFragment() const;

  // ── Child emission ─────────────────────────────────────────────────────────────────────────
  /// One child emission's scope. Entering it pushes the child's processor scope so the names and
  /// the uniform owners the child registers carry the child's suffix, slices the coordinates and
  /// the samplers down to the child's own, and aliases the input the parent hands over. Leaving it
  /// pops the scope. The child returns its own color; the scope never owns the result.
  class ChildScope;

  /// Enters one child emission. The child computes its color through emitCode() and the caller uses
  /// that value directly; the scope only owns the processor scope and the resource slice.
  ChildScope enterChild(const FragmentProcessor* child, size_t childIndex, Value<Float4> inputColor,
                        Value<Float2> coordinateOverride) const;

  // ── Failure ────────────────────────────────────────────────────────────────────────────────
  /// Records a failure reason. The first reason wins, so the earliest fault stays the reported one.
  void fail(std::string reason) const;

 private:
  template <typename Tag>
  std::vector<ValueID> pack(const Value<Tag>& v) const {
    return {ValueAccess::Use(ir, v)};
  }
  template <typename... Tags>
  std::vector<ValueID> pack(const std::tuple<Value<Tags>...>& v) const {
    return std::apply(
        [&](const auto&... item) { return std::vector<ValueID>{ValueAccess::Use(ir, item)...}; },
        v);
  }
  template <typename State, size_t... I>
  State unpackTuple(const std::vector<ValueID>& ids, std::index_sequence<I...>) const {
    return {std::tuple_element_t<I, State>::Make(ir, ids[I])...};
  }
  template <typename State>
  State unpack(const std::vector<ValueID>& ids) const {
    if (ir->Failed()) {
      return {};
    }
    if constexpr (ConstructOperand<State>::IS_VALUE) {
      return State::Make(ir, ids[0]);
    } else {
      return unpackTuple<State>(ids, std::make_index_sequence<std::tuple_size_v<State>>{});
    }
  }

  friend class FragmentProcessor;
  friend class GeometryProcessor;
  friend class XferProcessor;
  friend class ProgramBuilder;

  /// The emitter that mangles the interface names and owns the samplers. A processor never reaches
  /// it: the accessors above are the whole surface a body needs, and the entry guard the context
  /// used to require lives in the accessor that asks for a missing input.
  ProgramBuilder* programBuilder = nullptr;

  /// The builder every accessor creates its nodes through. It is private because a processor reads
  /// a coordinate, not a builder: every node a body needs comes from an accessor above.
  ProgramIRBuilder* ir = nullptr;

  /// The name the emitter declares an interface value under. A driver that mangles names wins; a
  /// context built without one takes the name as written.
  std::string MangleName(const std::string& name) const;

  /// One sample node with the channel selection a format needs applied over it. An identity swizzle
  /// adds no node, so a format that needs no selection reads unchanged.
  Value<Float4> ReadSample(ValueID sampler, Value<Float2> coord, const Swizzle& swizzle,
                           const char* name) const;

  /// The raw facts the accessors read. They are private because a processor reads a coordinate, not
  /// a value id: the stage's argument struct fills them in place and no processor writes them.
  ValueID rawInput = INVALID_VALUE_ID;
  ValueID rawInputCoverage = INVALID_VALUE_ID;
  ValueID rawSubset = INVALID_VALUE_ID;
  ValueID rawCoordinateOverride = INVALID_VALUE_ID;
  /// The processor whose coordinates and samplers the reads resolve against, with the slice a
  /// child emission narrows to. The samplers live in the program builder's vector, which a
  /// processor can grow mid-emission by registering its own, so a sampler read resolves the slice
  /// each time instead of caching a base that the growth would dangle.
  ProcessorChildren children = {};
  /// The table a geometry processor appends its published coordinates to, and the subset it
  /// publishes for the fragment stage. Both stay in the emit layer: a processor names a coordinate
  /// and a subset, never the value ids these carry.
  std::vector<CoordValue>* rawCoordSink = nullptr;
  ValueID rawPublishedSubset = INVALID_VALUE_ID;
  SamplerHandle destinationSampler = {};
};

/// The scope one child emission runs in. It holds a whole context, so it is defined here rather
/// than inside the class: a nested class cannot name the enclosing type before that type is
/// complete.
class ShaderCtx::ChildScope {
 public:
  ChildScope(const ChildScope&) = delete;
  ChildScope& operator=(const ChildScope&) = delete;

  ~ChildScope();

  /// The context the child emits through.
  ShaderCtx& ctx() {
    return child_;
  }

 private:
  friend class ShaderCtx;
  ChildScope(ShaderCtx child, const FragmentProcessor* childProcessor);

  ShaderCtx child_ = {};
  const FragmentProcessor* childProcessor_ = nullptr;
};

}  // namespace tgfx
