// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, LynxHostScriptThread) {
  LynxHostScriptThreadBTS,
  LynxHostScriptThreadMTS,
  LynxHostScriptThreadUI,
};

// A nil JSON value represents undefined. The callback can run on any domain.
typedef void (^LynxHostScriptCompletion)(NSString *_Nullable valueJSON, NSString *_Nullable error);

@interface LynxHostScript : NSObject

// Call once on main after configuring LynxEnv, before creating the first View.
// Link the optional LynxHostScriptRuntime pod when needed. DevTool is optional.
+ (void)install;
+ (void)loadScript:(NSString *)source
           fromURL:(BOOL)fromURL
            thread:(LynxHostScriptThread)thread
        completion:(LynxHostScriptCompletion)completion;
+ (void)evaluate:(NSString *)expression
          thread:(LynxHostScriptThread)thread
      completion:(LynxHostScriptCompletion)completion;

@end

NS_ASSUME_NONNULL_END
