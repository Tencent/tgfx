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
#include <vector>
#include "gpu/SLType.h"
#include "gpu/SamplerHandle.h"
#include "gpu/ShaderVar.h"
#include "gpu/Swizzle.h"
#include "gpu/emit/OpValue.h"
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
  static constexpr size_t WIDTH = SLTypeComponentCount(TagTraits<Tag>::kType);
};

/// One emission's typed surface. A processor that reads its inputs through the accessors below and
/// writes its outputs through out() / outColor() / outCoverage() names no value id, no type
/// spelling and no IR enum: every concept of the IR layer stays behind this class.
///
/// The three stage roles share one class because they share every input shape: a fragment processor
/// reads a coordinate, a geometry processor reads an attribute and an xfer processor reads a
/// destination color. A stage that has no such input reports through the builder from the accessor
/// that asked for it, so a processor needs no entry guard.
class ShaderCtx {
 public:
  ShaderCtx() = default;

  /// The emitter's name mangler: it appends the current processor's suffix so two processors cannot
  /// declare one interface name. The context holds the driver instead of reaching for it through an
  /// emission argument, so a processor declares a varying without knowing which driver mangles it.
  ProgramBuilder* programBuilder = nullptr;

  // ── Declaration ────────────────────────────────────────────────────────────────────────────
  /// A local of the tag's type that the caller assigns and reads. The value is created without a
  /// debug name, so no lookup by name can ever claim it; a reader receives the handle instead.
  template <typename Tag>
  Local<Tag> local() const {
    return Local<Tag>(ir, "");
  }

  /// A local the emitter's own wiring declares under a name: the child-input alias a parent mints
  /// for its child is the one local a name still belongs to, because the emitter dedupes that
  /// declaration against the chain's output value.
  template <typename Tag>
  Local<Tag> namedLocal(const std::string& name) const {
    return Local<Tag>(ir, name.c_str());
  }

  /// The same named local, carrying its initial value: a read that several blend forms share is
  /// declared and filled in one step.
  template <typename Tag>
  Local<Tag> namedLocal(const std::string& name, const Value<Tag>& initial) const {
    return Local<Tag>(ir, name.c_str(), initial);
  }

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
        ir, ir->AddVarying({MangleName(name), TagTraits<Tag>::kType, Precision::High, 0, isFlat}));
    if (!declared.valid()) {
      return {};
    }
    auto value = attribute<Tag>(source);
    if (!value.valid()) {
      return {};
    }
    ir->StoreVarying({ValueAccess::Id(declared), ""}, ValueAccess::Id(value));
    return declared;
  }

  /// A varying of the tag's type the caller stores into itself. The name is a real key here too.
  template <typename Tag>
  Value<Tag> varying(const std::string& name, bool isFlat = false) const {
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(
        ir, ir->AddVarying({MangleName(name), TagTraits<Tag>::kType, Precision::High, 0, isFlat}));
  }

  /// The coordinate varying a coord transform publishes: a perspective transform carries a Float3
  /// and an affine one a Float2, so the caller states the fact and never the type.
  Value<Float2> affineVarying(const std::string& name) const;
  Value<Float3> perspVarying(const std::string& name) const;

  /// Stores a source into the varying the caller declared. The tag constrains both ends, so a
  /// source of another width fails the compile instead of storing a value the varying cannot carry.
  template <typename Tag>
  void storeVarying(Value<Tag> varying, Value<Tag> source) const {
    if (ir == nullptr) {
      return;
    }
    ir->StoreVarying({ValueAccess::Id(varying), ""}, ValueAccess::Id(source));
  }

  /// Records one coord transform's published coordinate: the interface name the fragment stage
  /// spells and the value its context reads. The width comes from the tag, so a caller states the
  /// fact and never the type.
  template <typename Tag>
  void specifyCoord(const std::string& name, Value<Tag> value) const {
    if (rawCoordSink == nullptr) {
      return;
    }
    rawCoordSink->push_back({name, TagTraits<Tag>::kType, ValueAccess::Id(value)});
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
    return Value<Tag>::Make(ir,
                            ir->AddOpUniform(name, TagTraits<Tag>::kType, ShaderStage::Vertex));
  }

  /// A fragment-stage uniform of the tag's type this processor declares under its own context.
  template <typename Tag>
  Value<Tag> fragmentUniform(const std::string& name) const {
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(
        ir, ir->AddOpUniform(name, TagTraits<Tag>::kType, ShaderStage::Fragment));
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
    const auto array = ir->AddOpUniform(name, TagTraits<Tag>::kType, ShaderStage::Fragment,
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

  /// The suffix the program appends to a processor's names, so two processors cannot declare one
  /// interface name. An emission without a program takes no suffix.
  std::string mangledSuffix(const Processor* processor) const;

  /// Whether the program registered this sampler as a 2D texture reader. A caller that can only
  /// describe a 2D read refuses the others instead of spelling their type.
  bool is2DSampler(SamplerHandle handle) const;

  /// Registers a texture as one of this stage's samplers and returns its handle. A processor that
  /// samples a texture of its own asks here instead of reaching for the emitter.
  SamplerHandle makeSampler(std::shared_ptr<Texture> texture, const std::string& name) const;

  // ── Operator calls ────────────────────────────────────────────────────────────────────────
  /// Records one operator call. The generated glue for every operator routes through here, so a
  /// processor names an operator and never the builder or a value id.
  template <typename Tag>
  Value<Tag> op(OperatorID id, std::initializer_list<ValueID> args) const {
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(ir, ir->CreateCall(id, std::vector<ValueID>(args)));
  }

  /// The int constant an operator parameter that the glue bakes as a literal records.
  ValueID intConstant(int value) const {
    return ir != nullptr ? ir->CreateIntConstant(value) : INVALID_VALUE_ID;
  }

  /// The name an interface value is declared under, after the emitter's mangler. A caller that
  /// records a declaration beside its value asks here instead of spelling the base name twice.
  std::string declaredName(const std::string& name) const;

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
    if (var.type() != TagTraits<Tag>::kType) {
      ir->MarkFailed("the attribute '" + var.name() + "' is not the declared width");
      return {};
    }
    return Value<Tag>::Make(ir, value);
  }

  /// The attribute narrowed to a vec2, the shape every coordinate transform reads. A position
  /// attribute may carry a coverage channel, so this is the one place the context narrows on its
  /// own; every other accessor returns the declared width.
  Value<Float2> coordAttribute(const ShaderVar& var) const;

  /// The tag's width selected out of a wider value by a spelling the caller holds at runtime, such
  /// as the channel names a YUV plane layout carries. Value::Select takes a compile-time literal,
  /// so a layout that names its channels at the call site needs this one.
  template <typename Tag>
  Value<Tag> select(Value<Float4> source, const std::string& spelling) const {
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(ir, ir->CreateSwizzle(ValueAccess::Id(source), spelling));
  }

  /// The reader a sampler's registered type calls for. A blend that picks one operator body per
  /// reader asks here instead of comparing an IR enum.
  enum class SamplerKind { Texture2D, TextureRect, TextureExternal };
  SamplerKind samplerKind(SamplerHandle handle) const;

  /// One sampler the stage declared, typed as the reader its texture format needs. The tag states
  /// the reader, so a call site that samples a rect or an external texture says so in one place.
  template <typename Tag>
  Value<Tag> sampler(size_t index) const {
    static_assert(TagTraits<Tag>::kType == SLType::Texture2DSampler ||
                      TagTraits<Tag>::kType == SLType::Texture2DRectSampler ||
                      TagTraits<Tag>::kType == SLType::TextureExternalSampler,
                  "a sampler handle carries one of the three texture reader types");
    if (ir == nullptr || rawSamplers == nullptr || index >= rawSamplerCount ||
        rawSamplerValues == nullptr || rawSamplers[index].toIndex() >= rawSamplerValues->size()) {
      if (ir != nullptr) {
        ir->ReportMissing("sampler value");
      }
      return {};
    }
    return Value<Tag>::Make(ir, (*rawSamplerValues)[rawSamplers[index].toIndex()]);
  }

  /// One texture read at the coordinate through a sampler handle the stage declared, with the
  /// sampler's channel selection applied. A processor that samples one texture at several
  /// coordinates names the handle once. The reader follows the sampler's registered type, so one
  /// call serves every texture format.
  Value<Float4> sample(SamplerHandle handle, Value<Float2> coord) const;

  /// A runtime for loop whose counter is a typed int value: the body is emitted once between the
  /// constructor and the destructor, and the shader runs it once per iteration.
  ForRange forRange(Value<Int1> init, Value<Int1> bound, Value<Int1> step,
                    const char* counterName) const {
    return ForRange(ir, init, bound, step, counterName);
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

  /// The handle of the sampler this stage declared at an index, for a caller that hands the handle
  /// to something else instead of reading through it here. An index the stage never declared yields
  /// the invalid handle.
  SamplerHandle samplerHandle(size_t index) const;

  /// Whether the stage registered a value for this sampler handle, whatever its reader type.
  bool hasSampler(SamplerHandle handle) const {
    return rawSamplerValues != nullptr && handle.toIndex() < rawSamplerValues->size() &&
           (*rawSamplerValues)[handle.toIndex()] != INVALID_VALUE_ID;
  }

  /// The subset clamps that precede a texture read: the strict constraint first, then the draw
  /// subset. The coordinate passes through when neither applies.
  Value<Float2> clampToSubsets(Value<Float2> coord, Value<Float4> strictSubset,
                               Value<Float4> drawSubset) const;

  /// The 2D coordinate at one coord transform: a perspective varying divides xy/zz here, so no
  /// processor branches on Float2 versus Float3.
  Value<Float2> coord(size_t index) const;

  /// The same projection as coord(), minted into a named local so a reader that samples through it
  /// registers a defined value. The two are not interchangeable.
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

  /// The handle of one of a child's own samplers, for a caller that hands the handle to something
  /// else instead of reading through it here. An index the child never declared yields the invalid
  /// handle.
  SamplerHandle childSamplerHandle(size_t childIndex, size_t samplerIndex) const;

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

  /// Whether this processor sits on the coverage leg of a chain.
  bool isCoverage() const {
    return rawIsCoverage;
  }

  /// The input color. A missing value reports through the builder and yields the invalid handle.
  Value<Float4> input() const;

  /// The input color, or the constant vec4(1) when this processor starts a chain.
  Value<Float4> inputOrWhite() const;

  /// The source color and coverage an xfer stage blends, each the constant vec4(1) when the draw
  /// carries no processor for it.
  Value<Float4> inputColorOrWhite() const;
  Value<Float4> inputCoverageOrWhite() const;

  /// The fragment's framebuffer coordinate, xy.
  Value<Float2> fragCoord() const;

  /// The source coverage an xfer stage blends. A missing value reports through the builder.
  Value<Float4> inputCoverage() const;

  /// Drops the fragment when the coverage chain reads zero, so a premultiplied transparent source
  /// leaves the destination untouched.
  void discard(Value<Float4> coverage) const;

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
    static_assert((ConstructOperand<Parts>::WIDTH + ... + 0) ==
                      SLTypeComponentCount(TagTraits<Tag>::kType),
                  "the operands must supply exactly the tag's component count");
    static_assert(SLTypeComponentCount(TagTraits<Tag>::kType) >= 1 &&
                      SLTypeComponentCount(TagTraits<Tag>::kType) <= 4,
                  "a construct assembles a scalar or a vector, never a matrix or a sampler");
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(
        ir, ir->CreateConstruct(TagTraits<Tag>::kType, {ValueAccess::Id(parts)...}));
  }

  /// The tag's vector or matrix with the scalar in every component.
  template <typename Tag>
  Value<Tag> splat(Value<Float1> scalar) const {
    const size_t width = SLTypeComponentCount(TagTraits<Tag>::kType);
    std::vector<ValueID> operands(width, ValueAccess::Id(scalar));
    return Value<Tag>::Make(ir, ir->CreateConstruct(TagTraits<Tag>::kType, operands));
  }

  // ── Outputs ────────────────────────────────────────────────────────────────────────────────
  /// Writes the stage's color output the fragment and xfer stages share.
  void out(Value<Float4> color) const;

  /// The name this emission's output local is declared under. A node that records a debug name
  /// beside its value asks here instead of spelling the stage's output name again.
  const std::string& outputName() const {
    return rawOutputName;
  }

  /// Writes the coverage output, splatted to vec4.
  void outCoverage(Value<Float1> coverage) const;

  /// Writes the coverage output a vec4 source already fills.
  void outCoverage4(Value<Float4> coverage) const;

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
  /// the samplers down to the child's own, mints the child's input alias and output local, and
  /// records the statement mark. Leaving it pops the scope and checks the IR contract: a child that
  /// returns an output must define it, or the printed body references a value nothing writes.
  class ChildScope;

  /// Enters one child emission: the caller emits through the returned scope's context and reads its
  /// output, and the scope checks the contract when it goes out of scope.
  ChildScope enterChild(const FragmentProcessor* child, size_t childIndex,
                        const std::string& outputColor, Value<Float4> inputColor,
                        Value<Float2> coordinateOverride) const;

  /// A scope that only pushes a child's processor scope, for a call that registers names and
  /// uniforms under the child without emitting it. Describing a child's read is the one such call.
  class ProcessorScope {
   public:
    ProcessorScope(const ProcessorScope&) = delete;
    ProcessorScope& operator=(const ProcessorScope&) = delete;

    ~ProcessorScope();

   private:
    friend class ShaderCtx;
    explicit ProcessorScope(ProgramBuilder* programBuilder);

    ProgramBuilder* programBuilder_ = nullptr;
  };

  /// Pushes the child's processor scope for the lifetime of the returned object.
  ProcessorScope processorScope(const FragmentProcessor* child) const;

  // ── Failure ────────────────────────────────────────────────────────────────────────────────
  /// Whether the emission already failed. A processor checks this once at its end instead of
  /// guarding every accessor call.
  bool failed() const;

  /// Records a failure reason. The first reason wins, so the earliest fault stays the reported one.
  void fail(std::string reason) const;

 private:
  friend class FragmentProcessor;
  friend class GeometryProcessor;
  friend class XferProcessor;
  friend class ProgramBuilder;

  /// The builder every accessor creates its nodes through. It is private because a processor reads
  /// a coordinate, not a builder: every node a body needs comes from an accessor above.
  ProgramIRBuilder* ir = nullptr;

  /// The name the emitter declares an interface value under. A driver that mangles names wins; a
  /// context built without one takes the name as written.
  std::string MangleName(const std::string& name) const;

  /// One sample node with the channel selection a format needs applied over it. An identity swizzle
  /// adds no node, so a format that needs no selection reads unchanged.
  Value<Float4> ReadSample(ValueID sampler, Value<Float2> coord, const Swizzle& swizzle) const;

  /// Records the statement count a child emission starts from, so a later check only reads the
  /// statements that child appended.
  size_t markStatements() const;

  /// Whether any statement from the mark onward writes the value.
  bool isDefinedSince(size_t mark, ValueID value) const;

  /// A child's own coordinate slice, or null when the child or the index is out of range.
  const CoordValue* ChildCoords(size_t childIndex, size_t* count) const;

  /// A child's own sampler slice, or null when the child or the index is out of range.
  const SamplerHandle* ChildSamplers(size_t childIndex, size_t* count) const;

  /// The raw facts the accessors read. They are private because a processor reads a coordinate, not
  /// a value id: the stage's argument struct fills them in place and no processor writes them.
  ValueID rawInput = INVALID_VALUE_ID;
  ValueID rawInputCoverage = INVALID_VALUE_ID;
  ValueID rawOutput = INVALID_VALUE_ID;
  std::string rawOutputName = {};
  ValueID rawColorOutput = INVALID_VALUE_ID;
  ValueID rawCoverageOutput = INVALID_VALUE_ID;
  ValueID rawSubset = INVALID_VALUE_ID;
  ValueID rawCoordinateOverride = INVALID_VALUE_ID;
  bool rawIsCoverage = false;
  /// The processor whose coordinates and samplers the two arrays below belong to. A child slice is
  /// found by walking this processor's subtree, so the owner travels with the arrays.
  const FragmentProcessor* rawOwner = nullptr;
  const CoordValue* rawCoords = nullptr;
  size_t rawCoordCount = 0;
  const SamplerHandle* rawSamplers = nullptr;
  size_t rawSamplerCount = 0;
  /// The table a geometry processor appends its published coordinates to, and the subset it
  /// publishes for the fragment stage. Both stay in the emit layer: a processor names a coordinate
  /// and a subset, never the value ids these carry.
  std::vector<CoordValue>* rawCoordSink = nullptr;
  ValueID rawPublishedSubset = INVALID_VALUE_ID;
  const std::vector<ValueID>* rawSamplerValues = nullptr;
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

  /// The child's output value.
  Value<Float4> output() const {
    return output_;
  }

 private:
  friend class ShaderCtx;
  ChildScope(ShaderCtx child, Value<Float4> output, const FragmentProcessor* childProcessor,
             size_t childIndex, size_t mark);

  /// Reports the contract breach when the child appended no statement that writes its output.
  void VerifyChildDefined() const;

  ShaderCtx child_ = {};
  Value<Float4> output_ = {};
  const FragmentProcessor* childProcessor_ = nullptr;
  size_t childIndex_ = 0;
  size_t mark_ = 0;
};

}  // namespace tgfx
