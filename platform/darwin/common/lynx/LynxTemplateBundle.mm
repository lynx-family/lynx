// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxDevToolPool.h>
#import <Lynx/LynxEnv.h>
#import <Lynx/LynxError.h>
#import <Lynx/LynxService.h>
#import <Lynx/LynxSubErrorCode.h>
#import <Lynx/LynxTemplateBundle.h>

#import "LynxBytecodeResponseBlock+Converter.h"
#import "LynxResourceHandle+Internal.h"
#import "LynxTemplateBundle+Converter.h"
#include "base/include/string/string_utils.h"
#include "base/include/value/byte_array.h"
#include "core/renderer/dom/ios/lepus_value_converter.h"
#include "core/runtime/js/bytecode/js_cache_manager_facade.h"
#import "core/shell/ios/data_utils.h"

@implementation LynxTemplateBundle {
  std::shared_ptr<lynx::tasm::LynxTemplateBundle> template_bundle_;
  LynxDevToolPool* _devtool_pool;
  NSString* _error;
  NSDictionary* _extraInfo;
}

- (BOOL)isValid {
  return template_bundle_ != nullptr;
}

- (void)decodeTemplate:(NSData*)tem
                   url:(NSString*)url
            debuggable:(BOOL)debuggable
               skipCSS:(BOOL)skipCSS {
  _url = url;
  if ([[LynxEnv sharedInstance] lynxDebugEnabled]) {
    _devtool_pool = [[LynxDevToolPool alloc] initWithURL:url debuggable:debuggable];
  }
  auto securityService = LynxService(LynxServiceSecurityProtocol);
  if (securityService != nil) {
    LynxVerificationResult* verification = [securityService verifyTASM:tem
                                                                target:self
                                                                   url:url
                                                                  type:LynxTASMTypeTemplate];
    if (!verification.verified) {
      _error =
          verification.errorMsg.length ? verification.errorMsg : @"Template verification failed";
      return;
    }
  }
  auto source = ConvertNSBinary(tem);
  auto template_bundle = std::make_shared<lynx::tasm::LynxTemplateBundle>();
  std::string error = template_bundle->FromBinaryGreedy(
      std::move(source), lynx::base::SafeStringConvert([url UTF8String]), skipCSS);
  if (error.empty()) {
    // decode success.
    template_bundle_ = std::move(template_bundle);
    [_devtool_pool onTemplateBundleCreated:reinterpret_cast<intptr_t>(template_bundle_.get())];
    template_bundle_->EnsureMTSRuntimePool();
  } else {
    // decode failed.
    _error = [NSString stringWithUTF8String:error.c_str()];
  }
}

- (instancetype _Nullable)initWithTemplate:(NSData*)tem
                                       url:(NSString*)url
                                debuggable:(BOOL)debuggable {
  if (self = [super init]) {
    [self decodeTemplate:tem url:url debuggable:debuggable skipCSS:NO];
    [self initWithOption:nil];
  }
  return self;
}

- (instancetype _Nullable)initWithTemplate:(NSData*)tem {
  return [self initWithTemplate:tem url:nil debuggable:NO];
}

+ (nullable instancetype)fromLynxML:(nullable NSData*)source
                             option:(nonnull LynxTemplateBundleOption*)option {
  if (!source) {
    return nil;
  }
  LynxTemplateBundle* result = [[self alloc] init];
  result->_url = [option.url copy];
  if (source.length == 0 || result.url.length == 0) {
    result->_error = @"LynxML source and resource URL are required";
    return result;
  }

  LynxEnv* env = [LynxEnv sharedInstance];
  auto bundle = std::make_shared<lynx::tasm::LynxTemplateBundle>();
  auto error = bundle->FromLynxMLWithPrecompile(
      std::string(static_cast<const char*>(source.bytes), source.length),
      lynx::base::SafeStringConvert(result.url.UTF8String));
  if (!error.empty()) {
    result->_error = [[NSString alloc] initWithBytes:error.data()
                                              length:error.size()
                                            encoding:NSUTF8StringEncoding]
                         ?: @"LynxML preparation failed";
    return result;
  }

  if (env.lynxDebugEnabled) {
    result->_devtool_pool = [[LynxDevToolPool alloc] initWithURL:result.url
                                                      debuggable:option.debuggable];
    [result->_devtool_pool onTemplateBundleCreated:reinterpret_cast<intptr_t>(bundle.get())];
  }
  result->template_bundle_ = std::move(bundle);
  return result;
}

+ (instancetype _Nullable)_swiftTemplateBundleWithTemplate:(NSData*)tem {
  return [[self alloc] initWithTemplate:tem];
}

+ (instancetype _Nullable)_swiftTemplateBundleWithTemplate:(NSData*)tem
                                                    option:
                                                        (nullable LynxTemplateBundleOption*)option {
  return [[self alloc] initWithTemplate:tem option:option];
}

- (instancetype _Nullable)initWithTemplate:(nonnull NSData*)tem
                                    option:(nullable LynxTemplateBundleOption*)option {
  BOOL debuggable = option ? [option debuggable] : NO;
  BOOL skipCSS = option ? [option skipCSS] : NO;
  if (self = [super init]) {
    [self decodeTemplate:tem url:[option url] debuggable:debuggable skipCSS:skipCSS];
    [self initWithOption:option];
  }
  return self;
}

- (instancetype _Nullable)_swiftInitWithData:(NSData*)data {
  return [self _swiftInitWithData:data option:nil];
}

- (instancetype _Nullable)_swiftInitWithData:(NSData*)data
                                      option:(nullable LynxTemplateBundleOption*)option {
  if ([self isValid] || _error != nil) {
    return self;
  }
  NSString* url = option ? [option url] : nil;
  BOOL debuggable = option ? [option debuggable] : NO;
  BOOL skipCSS = option ? [option skipCSS] : NO;
  [self decodeTemplate:data url:url debuggable:debuggable skipCSS:skipCSS];
  [self initWithOption:option];
  return self;
}

- (instancetype _Nullable)initWithResourceHandle:(nullable LynxResourceHandle*)handle {
  return [self initWithResourceHandle:handle option:nil];
}

- (instancetype _Nullable)initWithResourceHandle:(nullable LynxResourceHandle*)handle
                                          option:(nullable LynxTemplateBundleOption*)option {
  return [self initWithResourceHandle:handle option:option securityTarget:nil];
}

- (instancetype _Nullable)initWithResourceHandle:(nullable LynxResourceHandle*)handle
                                          option:(nullable LynxTemplateBundleOption*)option
                                  securityTarget:(nullable id<LynxSecurityTarget>)target {
  if (handle == nil) {
    return nil;
  }
  if (self = [super init]) {
    _url = option.url ?: handle.filePath;
    [LynxEnv sharedInstance];
    auto resource = [handle rawResourceHandle];
    if (!resource) {
      _error = [NSString
          stringWithFormat:@"Cannot parse template from an invalidated resource handle: %@",
                           handle.filePath];
    } else {
      auto data = resource->GetData();
      if (!data.has_value() || !data.value()) {
        _error =
            [NSString stringWithFormat:@"Failed to read template resource: %@", handle.filePath];
      } else if (data.value()->empty()) {
        _error = @"Cannot parse template from an empty resource";
      } else {
        auto snapshot = std::move(data.value());
        lynx::tasm::TemplateVerification verification;
        verification.enabled = true;
        __attribute__((objc_precise_lifetime)) id<LynxSecurityTarget> realTarget = target ?: self;
        verification.platform_target = (__bridge void*)realTarget;
        if ([[LynxEnv sharedInstance] lynxDebugEnabled]) {
          _devtool_pool = [[LynxDevToolPool alloc] initWithURL:_url debuggable:option.debuggable];
        }
        auto bundle = std::make_shared<lynx::tasm::LynxTemplateBundle>();
        auto error = bundle->FromBinaryGreedy(std::move(snapshot),
                                              lynx::base::SafeStringConvert([_url UTF8String]),
                                              option.skipCSS, std::nullopt, verification);
        if (error.empty()) {
          template_bundle_ = std::move(bundle);
          [_devtool_pool
              onTemplateBundleCreated:reinterpret_cast<intptr_t>(template_bundle_.get())];
          template_bundle_->EnsureMTSRuntimePool();
        } else {
          _error = [[NSString alloc] initWithBytes:error.data()
                                            length:error.size()
                                          encoding:NSUTF8StringEncoding]
                       ?: @"Template decoding failed";
        }
      }
    }
    [self initWithOption:option];
  }
  return self;
}

- (void)initWithOption:(nullable LynxTemplateBundleOption*)option {
  if (!template_bundle_) {
    return;
  }
  template_bundle_->PrepareLepusContextByConfigs(option ? option.contextPoolSize : 0);
  template_bundle_->SetEnableVMAutoGenerate([option enableContextAutoRefill]);
}

- (instancetype)initWithNativeBundle:(std::shared_ptr<lynx::tasm::LynxTemplateBundle>)bundle {
  if (self = [super init]) {
    template_bundle_ = std::move(bundle);
  }
  return self;
}

- (NSString*)errorMsg {
  return _error;
}

- (NSDictionary*)extraInfo {
  if ([self errorMsg] || template_bundle_ == nullptr) {
    LOGI("cannot get extraInfo through a invalid TemplateBundle.");
    return @{};
  }
  if (!_extraInfo) {
    lynx::lepus::Value value = template_bundle_->GetExtraInfo();
    _extraInfo = lynx::tasm::convertLepusValueToNSObject(value);
  }
  return _extraInfo;
}

- (BOOL)constructContext:(int)count {
  return template_bundle_ && template_bundle_->PrepareLepusContext(count);
}

- (BOOL)isElementBundleValid {
  return template_bundle_ && template_bundle_->GetContainsElementTree();
}

- (NSData* _Nullable)customSectionForKey:(nonnull NSString*)key {
  if (!template_bundle_ || key.length == 0) {
    return nil;
  }

  NSData* keyData = [key dataUsingEncoding:NSUTF8StringEncoding];
  if (keyData == nil) {
    return nil;
  }
  std::string keyString(static_cast<const char*>(keyData.bytes), keyData.length);
  lynx::lepus::Value section = template_bundle_->GetCustomSection(keyString);
  if (section.IsString()) {
    const std::string& value = section.StdString();
    return [NSData dataWithBytes:value.data() length:value.size()];
  }
  if (section.IsByteArray()) {
    auto value = section.ByteArray();
    if (value) {
      return [NSData dataWithBytes:value->GetPtr() length:value->GetLength()];
    }
  }
  return nil;
}

- (void)postJsCacheGenerationTask:(NSString*)bytecodeSourceUrl {
  [self postJsCacheGenerationTask:bytecodeSourceUrl callback:nil];
}

- (void)postJsCacheGenerationTask:(nonnull NSString*)bytecodeSourceUrl
                         callback:(nullable LynxBytecodeResponseBlock)callback {
  [self postJsCacheGenerationTask:bytecodeSourceUrl callback:callback continueGeneration:nil];
}

- (void)postJsCacheGenerationTask:(nonnull NSString*)bytecodeSourceUrl
                         callback:(nullable LynxBytecodeResponseBlock)callback
               continueGeneration:(nullable LynxBytecodeContinueBlock)continueGeneration {
  if (template_bundle_ && bytecodeSourceUrl && bytecodeSourceUrl.length > 0) {
    std::unique_ptr<lynx::runtime::js::cache::BytecodeGenerateCallback> bytecode_callback =
        CreateBytecodeGenerateCallback(callback, continueGeneration);
    lynx::runtime::js::cache::JsCacheManagerFacade::PostCacheGenerationTask(
        *template_bundle_, [bytecodeSourceUrl UTF8String],
        lynx::runtime::js::JSRuntimeType::quickjs, std::move(bytecode_callback));
  }
}

- (BOOL)preload:(nonnull NSString*)url
       bytecode:(nonnull NSData*)bytecode
       callback:(nullable dispatch_block_t)callback {
  if (!template_bundle_ || url.length == 0 || bytecode.length == 0) {
    return NO;
  }
  std::vector<uint8_t> bytes = ConvertNSBinary(bytecode);
  dispatch_block_t completion_block = [callback copy];
  lynx::base::MoveOnlyClosure<> completion;
  if (completion_block) {
    completion = lynx::base::MoveOnlyClosure<>([completion_block]() { completion_block(); });
  }
  return template_bundle_->Preload([url UTF8String], std::move(bytes), std::move(completion));
}

LynxTemplateBundle* LynxCreateTemplateBundleFromResourceHandle(LynxResourceHandle* handle,
                                                               NSString* url,
                                                               id<LynxSecurityTarget> target,
                                                               LynxError** error) {
  LynxTemplateBundleOption* option = [[LynxTemplateBundleOption alloc] init];
  option.url = url;
  LynxTemplateBundle* bundle = [[LynxTemplateBundle alloc] initWithResourceHandle:handle
                                                                           option:option
                                                                   securityTarget:target];
  if (bundle == nil || !bundle.isValid) {
    if (error != nullptr) {
      *error = [LynxError lynxErrorWithCode:ECLynxAppBundleLoadBadBundle
                                    message:bundle.errorMsg ?: @"Failed to create template bundle"];
    }
    return nil;
  }
  return bundle;
}

std::shared_ptr<lynx::tasm::LynxTemplateBundle> LynxGetRawTemplateBundle(
    LynxTemplateBundle* bundle) {
  if ([bundle errorMsg]) {
    return nullptr;
  }
  return bundle->template_bundle_;
}

void LynxSetRawTemplateBundle(LynxTemplateBundle* bundle,
                              lynx::tasm::LynxTemplateBundle* raw_bundle) {
  bundle->template_bundle_ = std::shared_ptr<lynx::tasm::LynxTemplateBundle>(raw_bundle);
}

LynxTemplateBundle* ConstructTemplateBundleFromNative(lynx::tasm::LynxTemplateBundle bundle) {
  return [[LynxTemplateBundle alloc]
      initWithNativeBundle:std::make_shared<lynx::tasm::LynxTemplateBundle>(std::move(bundle))];
}

@end
