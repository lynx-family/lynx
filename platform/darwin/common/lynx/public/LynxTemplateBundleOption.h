// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

/**
 * Class to control the behavior when constructing TemplateBundle from template
 */

@interface LynxTemplateBundleOption : NSObject

/**
 * Pre-create a certain number of lepus contexts, which could speed up loadTemplateBundle.
 * Notice:
 * 1. one context will be pre-created in TemplateBundle without actively calling if FE marks
 * `enableUseContextPool` true, in which case there is no need to actively call this method.
 * 2. not all TemplateBundles are able to pre-create context, it is only applicable to templates
 * using lepusNG.
 * 3. this API will override the FE settings
 * Default value: 0
 */
@property(nonatomic, assign) int contextPoolSize;

/**
 * Whether to automatically replenish the context after it is consumed
 * Default value: NO
 */
@property(nonatomic, assign) BOOL enableContextAutoRefill;

/**
 * Set the source-url of the loading template.
 */
@property(nonatomic, nullable) NSString* url;

/**
 * A TemplateBundle can be debugged in two cases:
 * 1. The switch `LynxEnv.sharedInstance.devtoolEnabled` is `true`.
 * 2. The switch `LynxEnv.sharedInstance.devtoolEnabled` is `false` and this property is `true`.
 * Default value: NO
 */
@property(nonatomic, assign) BOOL debuggable;

/**
 * Whether to skip CSS decoding when constructing TemplateBundle.
 * Default value: NO
 */
@property(nonatomic, assign) BOOL skipCSS;

/**
 * Predecode external stylesheets when building the bundle. Defaults to NO.
 * Use for background preparation when the consuming page enables inline CSS
 * variables. A mode mismatch requires another decode on first use.
 * This does not affect regular CSS. skipCSS takes precedence.
 */
@property(nonatomic, assign) BOOL predecodeExternalStyleSheets;

@end
