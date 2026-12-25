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

#include <iterator>
#include "core/Checksum.h"
#include "core/PathRef.h"
#include "core/PictureRecords.h"
#include "core/filters/ShaderMaskFilter.h"
#include "core/shapes/MatrixShape.h"
#include "core/shapes/PathShape.h"
#include "core/shapes/StrokeShape.h"
#include "core/utils/AtomicCache.h"
#include "core/utils/MathExtra.h"
#include "core/utils/PlacementPtr.h"
#include "core/utils/Types.h"
#include "tgfx/core/BytesKey.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Picture.h"

namespace tgfx {
// Only explicit rasterization requests pay for visiting the commands. Write the values read by
// playback, never the object representation (which includes pointers and padding).
class Picture::ContentHasher {
 public:
  ContentHash compute(const Picture& picture) {
    for (const auto& record : picture.records) {
      if (!writeRecord(*record)) {
        return {};
      }
    }
    flush();
    return hash;
  }

 private:
  // Two independently seeded streams over fixed-size blocks keep scratch space bounded even for
  // long paths. The all-zero result is reserved for pictures without a usable content key.
  ContentHash hash = {0x243f6a8885a308d3ULL, 0x13198a2e03707344ULL};
  uint32_t words[48] = {};
  size_t count = 0;

  void flush() {
    if (count > 0) {
      auto size = count * sizeof(uint32_t);
      hash.low = checksum::Hash64(words, size, hash.low);
      hash.high = checksum::Hash64(words, size, hash.high);
      count = 0;
    }
  }

  void write(uint32_t value) {
    words[count++] = value;
    if (count == std::size(words)) {
      flush();
    }
  }

  void write(float value) {
    write(value == 0 ? 0u : Float2Bits(value));
  }

  // Reuse the largest temporary key across all resources in this recording.
  BytesKey resourceKey = {};

  void writeResourceKey() {
    write(static_cast<uint32_t>(resourceKey.size()));
    for (size_t i = 0; i < resourceKey.size(); ++i) {
      write(resourceKey.data()[i]);
    }
  }

  template <typename T>
  bool writeResource(const std::shared_ptr<T>& resource) {
    if (!resource) {
      // Supported keys always start with a type. Zero words denotes an absent resource.
      write(0u);
      return true;
    }
    resourceKey.clear();
    if (!resource->writeKey(&resourceKey) || !resourceKey.isValid()) {
      return false;
    }
    writeResourceKey();
    return true;
  }

  void write(const Color& color) {
    write(color.red);
    write(color.green);
    write(color.blue);
    write(color.alpha);
  }

  void write(const Rect& rect) {
    write(rect.left);
    write(rect.top);
    write(rect.right);
    write(rect.bottom);
  }

  void write(const RRect& rect) {
    write(rect.rect());
    for (const auto& radius : rect.radii()) {
      write(radius.x);
      write(radius.y);
    }
    write(rect.smoothness());
  }

  void write(const Matrix& matrix) {
    for (int i = 0; i < 9; ++i) {
      write(matrix[i]);
    }
  }

  void write(const Stroke& stroke) {
    write(stroke.width);
    write(static_cast<uint32_t>(stroke.cap));
    write(static_cast<uint32_t>(stroke.join));
    write(stroke.miterLimit);
  }

  void write(const Path& path) {
    write(static_cast<uint32_t>(path.getFillType()));
    // Path::Iterator adds closing lines and drops trailing moves. Preserve the original verbs
    // and points, including any that only affect the path bounds.
    pk::SkPath::RawIter iter(PathRef::ReadAccess(path));
    pk::SkPoint points[4];
    while (true) {
      auto verb = iter.next(points);
      write(static_cast<uint32_t>(verb));
      int pointCount = 0;
      switch (verb) {
        case pk::SkPath::kMove_Verb:
          write(points[0].x());
          write(points[0].y());
          continue;
        case pk::SkPath::kLine_Verb:
          pointCount = 2;
          break;
        case pk::SkPath::kConic_Verb:
          write(iter.conicWeight());
          [[fallthrough]];
        case pk::SkPath::kQuad_Verb:
          pointCount = 3;
          break;
        case pk::SkPath::kCubic_Verb:
          pointCount = 4;
          break;
        case pk::SkPath::kClose_Verb:
          continue;
        case pk::SkPath::kDone_Verb:
          return;
      }
      // Point zero repeats the previous endpoint.
      for (int i = 1; i < pointCount; ++i) {
        write(points[i].x());
        write(points[i].y());
      }
    }
  }

  bool writeShape(const Shape* shape) {
    auto type = Types::Get(shape);
    write(static_cast<uint32_t>(type));
    switch (type) {
      case Types::ShapeType::Path:
        write(static_cast<const PathShape*>(shape)->path);
        return true;
      case Types::ShapeType::Stroke: {
        auto stroke = static_cast<const StrokeShape*>(shape);
        write(stroke->stroke);
        return writeShape(stroke->shape.get());
      }
      case Types::ShapeType::Matrix: {
        auto transformed = static_cast<const MatrixShape*>(shape);
        write(transformed->matrix);
        return writeShape(transformed->shape.get());
      }
      default:
        return false;
    }
  }

  void write(const ClipStack& clip) {
    write(static_cast<uint32_t>(clip.state()));
    write(clip.bounds());
    const auto& elements = clip.elements();
    for (size_t i = clip.oldestValidIndex(); i < elements.size(); ++i) {
      const auto& element = elements[i];
      if (!element.isValid()) {
        continue;
      }
      const auto& shape = element.shape();
      write(static_cast<uint32_t>(shape.type()));
      switch (shape.type()) {
        case GeometryShape::Type::Rect:
          write(shape.rect());
          break;
        case GeometryShape::Type::RRect:
          write(shape.rRect());
          break;
        case GeometryShape::Type::Path:
          write(shape.path());
          break;
        case GeometryShape::Type::Empty:
          break;
      }
      write(element.matrix());
      write(static_cast<uint32_t>(element.antiAlias()));
    }
    write(UINT32_MAX);
  }

  // OpsCompositor can batch consecutive draws of the same image at their maximum scale.
  // Record whether the run continues across this boundary, without hashing pointer values.
  void appendImages(const Image* first, const Image* last) {
    if (!first) {
      return;
    }
    if (hash.lastImage) {
      write(static_cast<uint32_t>(hash.lastImage == first));
    } else {
      hash.firstImage = first;
    }
    hash.lastImage = last;
  }

  bool writePicture(const Picture& picture) {
    auto child = picture.getContentHash();
    if (!child.isValid()) {
      return false;
    }
    appendImages(child.firstImage, child.lastImage);
    write(static_cast<uint32_t>(child.low));
    write(static_cast<uint32_t>(child.low >> 32));
    write(static_cast<uint32_t>(child.high));
    write(static_cast<uint32_t>(child.high >> 32));
    return true;
  }

  bool writeImage(const Image* image, const SamplingOptions& sampling) {
    resourceKey.clear();
    appendImages(image, image);
    if (!image->writeSamplingKey(&resourceKey, sampling)) {
      return false;
    }
    writeResourceKey();
    return true;
  }

  bool writeImageRect(const DrawImageRect& record) {
    if (!writeImage(record.image.get(), record.sampling)) {
      return false;
    }
    write(record.rect);
    write(static_cast<uint32_t>(record.constraint));
    write(record.strictRect);
    return true;
  }

  bool writeRecord(const PictureRecord& record) {
    const auto type = record.type();
    write(static_cast<uint32_t>(type));
    switch (type) {
      case PictureRecordType::SetMatrix:
        write(static_cast<const SetMatrix&>(record).matrix);
        break;
      case PictureRecordType::SetClip:
        write(static_cast<const SetClip&>(record).clip);
        break;
      case PictureRecordType::SetColor:
        write(static_cast<const SetColor&>(record).color);
        break;
      case PictureRecordType::SetFill: {
        const auto& brush = static_cast<const SetBrush&>(record).brush;
        write(brush.color);
        write(static_cast<uint32_t>(brush.blendMode));
        write(static_cast<uint32_t>(brush.antiAlias));
        if (!writeResource(brush.shader) || !writeResource(brush.colorFilter)) {
          return false;
        }
        write(static_cast<uint32_t>(brush.maskFilter != nullptr));
        if (brush.maskFilter) {
          if (Types::Get(brush.maskFilter.get()) != Types::MaskFilterType::Shader) {
            return false;
          }
          auto mask = static_cast<const ShaderMaskFilter*>(brush.maskFilter.get());
          write(static_cast<uint32_t>(mask->isInverted()));
          auto shader = mask->getShader();
          return shader && writeResource(shader);
        }
        break;
      }
      case PictureRecordType::SetStrokeWidth:
        write(static_cast<const SetStrokeWidth&>(record).width);
        break;
      case PictureRecordType::SetStroke:
        write(static_cast<const SetStroke&>(record).stroke);
        break;
      case PictureRecordType::SetHasStroke:
        write(static_cast<uint32_t>(static_cast<const SetHasStroke&>(record).hasStroke));
        break;
      case PictureRecordType::DrawFill:
        break;
      case PictureRecordType::DrawRect:
        write(static_cast<const DrawRect&>(record).rect);
        break;
      case PictureRecordType::DrawRRect:
        write(static_cast<const DrawRRect&>(record).rRect);
        break;
      case PictureRecordType::DrawPath:
        write(static_cast<const DrawPath&>(record).path);
        break;
      case PictureRecordType::DrawShape:
        return writeShape(static_cast<const DrawShape&>(record).shape.get());
      case PictureRecordType::DrawImage: {
        const auto& imageRecord = static_cast<const DrawImage&>(record);
        return writeImage(imageRecord.image.get(), imageRecord.sampling);
      }
      case PictureRecordType::DrawImageRect:
        return writeImageRect(static_cast<const DrawImageRect&>(record));
      case PictureRecordType::DrawImageRectToRect: {
        const auto& imageRecord = static_cast<const DrawImageRectToRect&>(record);
        if (!writeImageRect(imageRecord)) {
          return false;
        }
        write(imageRecord.dstRect);
        return true;
      }
      case PictureRecordType::DrawPicture:
        return writePicture(*static_cast<const DrawPicture&>(record).picture);
      case PictureRecordType::DrawLayer: {
        const auto& layer = static_cast<const DrawLayer&>(record);
        return writeResource(layer.filter) && writePicture(*layer.picture);
      }
      default:
        // Unsupported resources must invalidate the entire parent, including nested pictures.
        return false;
    }
    return true;
  }
};

Picture::ContentHash Picture::getContentHash() const {
  if (auto cached = AtomicCacheGet(contentHash)) {
    return *cached;
  }
  auto result = ContentHasher().compute(*this);
  AtomicCacheSet(contentHash, &result);
  return result;
}
}  // namespace tgfx
