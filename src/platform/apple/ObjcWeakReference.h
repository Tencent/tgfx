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

#include <objc/runtime.h>

namespace tgfx {

// Objective-C zeroing weak references for manual reference counting. The slot must be initialized
// by ObjcInitWeak() and destroyed by ObjcDestroyWeak().
inline void ObjcInitWeak(id* slot, id object) {
  objc_storeWeak(slot, object);
}

inline void ObjcDestroyWeak(id* slot) {
  objc_storeWeak(slot, nil);
}

// Returns a +1 retained strong reference to the object in a weak slot, or nil if it was
// deallocated. The caller must release the returned object.
template <typename T>
T* ObjcRetainWeak(id* slot) {
  @autoreleasepool {
    return static_cast<T*>([objc_loadWeak(slot) retain]);
  }
}

}  // namespace tgfx
