/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#ifdef TGFX_USE_QT
#include <QApplication>
#include <QSurfaceFormat>
#include "utils/DevicePool.h"
#endif
#include "TestEnvironment.h"
#include "utils/Baseline.h"

int main(int argc, char** argv) {
  printf("Running main() from %s\n", __FILE__);
  AddGlobalTestEnvironment(new tgfx::TestEnvironment());
  testing::InitGoogleTest(&argc, argv);
#ifdef TGFX_USE_QT
  // Destroy Qt before thread-local font and platform caches are torn down at process exit.
  QSurfaceFormat format;
  format.setVersion(3, 2);
  format.setProfile(QSurfaceFormat::CoreProfile);
  QSurfaceFormat::setDefaultFormat(format);
  QApplication application(argc, argv);
#endif
  auto result = RUN_ALL_TESTS();
#ifdef TGFX_USE_QT
  tgfx::DevicePool::Reset();
#endif
  tgfx::Baseline::ReportMissingCache();
  return result;
}
