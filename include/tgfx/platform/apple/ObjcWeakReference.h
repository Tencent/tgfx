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

#import <Foundation/NSObject.h>
#include <objc/runtime.h>

namespace tgfx {

/**
 * ObjcWeakReference holds a zeroing weak reference to an Objective-C object and returns a strong
 * reference on demand. It registers the weak reference on construction and clears it on
 * destruction. ObjcWeakReference is neither copyable nor movable.
 */
template <typename T>
class ObjcWeakReference {
 public:
  /**
   * Creates a weak reference to the specified object. Pass nil for an empty reference.
   */
  explicit ObjcWeakReference(T* object = nil) {
#if __has_feature(objc_arc)
    _weak = object;
#else
    objc_storeWeak(&_weak, object);
#endif
  }

  ~ObjcWeakReference() {
#if !__has_feature(objc_arc)
    objc_storeWeak(&_weak, nil);
#endif
  }

  ObjcWeakReference(const ObjcWeakReference&) = delete;
  ObjcWeakReference& operator=(const ObjcWeakReference&) = delete;
  ObjcWeakReference(ObjcWeakReference&&) = delete;
  ObjcWeakReference& operator=(ObjcWeakReference&&) = delete;

  /**
   * Returns a +1 retained strong reference to the object, or nil if the object was deallocated.
   * Under manual reference counting the caller must release the returned object.
   */
  T* retain() const NS_RETURNS_RETAINED {
#if __has_feature(objc_arc)
    return _weak;
#else
    @autoreleasepool {
      return static_cast<T*>([objc_loadWeak(&_weak) retain]);
    }
#endif
  }

 private:
#if __has_feature(objc_arc)
  // Qualify the pointer, not the dependent type T. Otherwise Clang can infer strong storage.
  T* __weak _weak = nil;
#else
  mutable id _weak = nil;
#endif
};

}  // namespace tgfx
