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

#include "TestEnvironment.h"
#include "gpu/ShaderDump.h"
#include "utils/Baseline.h"

namespace {

// The dump files a case produces land under the case's own name, so a developer reading the dump
// directory sees which test wrote what. The library never depends on gtest; this listener is the
// only place that does.
class DumpContextListener : public testing::EmptyTestEventListener {
 public:
  void OnTestStart(const testing::TestInfo& info) override {
    tgfx::ShaderDump::SetContext((std::string(info.test_suite_name()) + "." + info.name()).c_str());
  }

  void OnTestEnd(const testing::TestInfo&) override {
    tgfx::ShaderDump::SetContext("runtime");
  }
};

}  // namespace

int main(int argc, char** argv) {
  printf("Running main() from %s\n", __FILE__);
  AddGlobalTestEnvironment(new tgfx::TestEnvironment());
  testing::InitGoogleTest(&argc, argv);
  testing::UnitTest::GetInstance()->listeners().Append(new DumpContextListener());
  auto result = RUN_ALL_TESTS();
  tgfx::Baseline::ReportMissingCache();
  return result;
}
