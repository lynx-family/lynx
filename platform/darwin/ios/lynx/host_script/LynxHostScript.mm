// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "LynxHostScript.h"

#import <Lynx/LynxConfig.h>
#import <Lynx/LynxEnv.h>
#import <Lynx/LynxTemplateProvider.h>

#include "core/base/threading/task_runner_manufactor.h"
#include "core/shell/host_script/lynx_view/lynx_view_registry.h"
#include "core/shell/host_script/runtime/host_script_interceptor_bindings.h"
#include "core/shell/host_script/runtime/host_script_module_interceptor.h"
#include "core/shell/host_script/runtime/host_script_platform_registry.h"

namespace {
using namespace lynx::shell;
using Domain = ProcessRuntime::Domain;

// Installation, runtime publication and source fetches are serialized on main.
bool initialized = false;
LynxHostScriptCompletion pendingLoad;
uint64_t loadID = 0;

bool Prepare() {
  if (!ProcessRuntime::IsInstalled()) return false;
  if (initialized) return true;
  lynx::base::TaskRunnerManufactor runners(lynx::base::MOST_ON_TASM, false, false);
  initialized = ProcessRuntime::GetInstance().Initialize(
      {runners.GetJSTaskRunner(), runners.GetTASMTaskRunner(), runners.GetUITaskRunner()}, {},
      &HostScriptInterceptorBindings::Create, {}, ProcessRuntime::InitializationMode::kLazy);
  if (initialized) {
    LynxViewRegistry::GetInstance().SetUIRunner(runners.GetUITaskRunner());
    HostScriptPlatformRegistry::GetInstance().SetUIRunner(runners.GetUITaskRunner());
  }
  return initialized;
}

void Run(NSString *source, NSString *url, LynxHostScriptThread thread,
         LynxHostScriptCompletion completion) {
  if (!Prepare()) {
    completion(
        nil, ProcessRuntime::IsInstalled() ? @"HSR_INIT_FAILED" : @"HSR runtime is not connected");
    return;
  }
  Domain domain;
  switch (thread) {
    case LynxHostScriptThreadBTS:
      domain = Domain::kBTS;
      break;
    case LynxHostScriptThreadMTS:
      domain = Domain::kMTS;
      break;
    case LynxHostScriptThreadUI:
      domain = Domain::kUI;
      break;
    default:
      completion(nil, @"HSR_INVALID_THREAD");
      return;
  }
  auto finish = [completion](ProcessRuntime::Result result) {
    completion(result.has_value ? @(result.value_json.c_str()) : nil,
               result.success ? nil : @(result.error.c_str()));
  };
  auto &runtime = ProcessRuntime::GetInstance();
  std::string code(source.UTF8String, [source lengthOfBytesUsingEncoding:NSUTF8StringEncoding]);
  if (url) {
    runtime.LoadScript(std::move(code), url.UTF8String, finish, domain);
  } else {
    runtime.Evaluate(domain, code.empty() ? "void 0;" : std::move(code), "host-script://eval.js",
                     finish);
  }
}
}  // namespace

@implementation LynxHostScript
+ (void)install {
  NSAssert(NSThread.isMainThread, @"Install Host Script on main");
  if (!NSThread.isMainThread || ProcessRuntime::IsInstalled()) return;
  [LynxEnv sharedInstance];
  HostScriptModuleInterceptor::Register();
  ProcessRuntime::MarkInstalled();
}

+ (void)evaluate:(NSString *)expression
          thread:(LynxHostScriptThread)thread
      completion:(LynxHostScriptCompletion)completion {
  dispatch_async(dispatch_get_main_queue(), ^{
    Run(expression, nil, thread, completion);
  });
}

+ (void)loadScript:(NSString *)source
           fromURL:(BOOL)fromURL
            thread:(LynxHostScriptThread)thread
        completion:(LynxHostScriptCompletion)completion {
  dispatch_async(dispatch_get_main_queue(), ^{
    if (!ProcessRuntime::IsInstalled()) {
      completion(nil, @"HSR runtime is not connected");
      return;
    }
    if (pendingLoad) {
      completion(nil, @"HSR_LOAD_IN_PROGRESS");
      return;
    }
    if (!fromURL) {
      Run(source, @"host-script://cdp-main.js", thread, completion);
      return;
    }
    id<LynxTemplateProvider> provider = LynxEnv.sharedInstance.config.templateProvider;
    if (!provider) {
      completion(nil, @"HSR_NO_TEMPLATE_PROVIDER");
      return;
    }
    if (![NSURL URLWithString:source].scheme.length) {
      completion(nil, @"HSR_INVALID_URL");
      return;
    }
    pendingLoad = [completion copy];
    const uint64_t token = ++loadID;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC), dispatch_get_main_queue(),
                   ^{
                     if (token != loadID || !pendingLoad) return;
                     auto callback = pendingLoad;
                     pendingLoad = nil;
                     callback(nil, @"HSR_SOURCE_LOAD_TIMEOUT");
                   });
    [provider loadTemplateWithUrl:source
                       onComplete:^(id data, NSError *error) {
                         dispatch_async(dispatch_get_main_queue(), ^{
                           if (token != loadID || !pendingLoad) return;
                           auto callback = pendingLoad;
                           pendingLoad = nil;
                           NSString *script =
                               [data isKindOfClass:NSData.class]
                                   ? [[NSString alloc] initWithData:data
                                                           encoding:NSUTF8StringEncoding]
                                   : nil;
                           if (error || !script) {
                             callback(nil, error.localizedDescription ?: @"HSR_INVALID_SOURCE");
                             return;
                           }
                           Run(script, source, thread, callback);
                         });
                       }];
  });
}
@end
