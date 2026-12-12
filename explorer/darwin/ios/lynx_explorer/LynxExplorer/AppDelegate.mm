// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "AppDelegate.h"
#if __has_include("Sparkling-umbrella.h")
#import "Sparkling-umbrella.h"
#import "SparklingMacro-umbrella.h"
#define HAS_SPARKLING 1
#endif
#import <XElement/LynxMapKitProvider.h>
#import <XElement/LynxXElementMapService.h>
#import "LynxDebugger.h"
#import "LynxExplorerSwiftInterop.h"
#import "LynxInitProcessor.h"

#if __has_include("addon_use.h")
#include "addon_use.h"
#endif

// PrimJS and LynxWeakNodeAPI expose a C bridge for sharing the weak Node-API
// raw host pointer at app startup.
extern "C" {
typedef const void *(*PrimJSWeakNodeApiRawPtrHostProvider)(void);
void PrimJSInstallWeakNodeApiRawPtrHostProvider(PrimJSWeakNodeApiRawPtrHostProvider provider);
void SetupWeakNodeApiEnv(void);
const void *PrimJSGetWeakNodeApiRawPtrHost(void);
}

static const void *PrimJSProvideWeakNodeApiRawPtrHost(void) {
  return PrimJSGetWeakNodeApiRawPtrHost();
}

static void InstallPrimJSWeakNodeApiBridge(void) {
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    // Register PrimJS as the raw host provider before Lynx creates any runtime.
    PrimJSInstallWeakNodeApiRawPtrHostProvider(PrimJSProvideWeakNodeApiRawPtrHost);
    // Initialize the weak Node-API side once so later runtimes can reuse it.
    SetupWeakNodeApiEnv();
  });
}

NSString *const HOMEPAGE_URL = @"file://lynx?local://homepage.lynx.bundle?fullscreen=true";

API_AVAILABLE(ios(13.0))
@interface LXExplorerSceneDelegate : UIResponder <UIWindowSceneDelegate>

@property(nonatomic, strong) UIWindow *window;

@end

@implementation AppDelegate

- (BOOL)application:(UIApplication *)application
    didFinishLaunchingWithOptions:(NSDictionary<UIApplicationLaunchOptionsKey, id> *)launchOptions {
  [LynxXElementMapService registerProvider:[LynxMapKitProvider new]];
  InstallPrimJSWeakNodeApiBridge();
  [[LynxInitProcessor sharedInstance] setupEnvironment];

#if HAS_SPARKLING
  // Register DI services before boot tasks
  [SPKServiceRegistrar registerAll];
  SPKExecuteAllPrepareBootTask();
#endif

  [LynxDebugger addOpenCardCallback:^(NSString *url) {
    [[LXRouteCoordinator currentBridge] openDebugURL:url
                                            callback:^(__unused id payload){
                                            }];
  }];

  if (@available(iOS 13.0, *)) {
    // UIKit supplies the window scene and any cold launch links at connection time.
    return YES;
  }
  [self connectWindow:[[UIWindow alloc] initWithFrame:[UIScreen mainScreen].bounds]
        launchOptions:launchOptions];
  return YES;
}

- (void)connectWindow:(UIWindow *)window
        launchOptions:(NSDictionary<UIApplicationLaunchOptionsKey, id> *)launchOptions {
  // LynxUI also reads the single Explorer window through UIApplicationDelegate.
  self.window = window;
  self.navigationController = [[UINavigationController alloc] init];
  [self.navigationController setNavigationBarHidden:YES];
  self.navigationController.navigationBar.translucent = YES;
  self.window.rootViewController = self.navigationController;
  self.window.backgroundColor = [UIColor whiteColor];
  [self.window makeKeyAndVisible];

  LXRouteCoordinator *routeCoordinator =
      [LXExplorerRouteComposition makeBridgeWithNavigationController:self.navigationController];
  [LXRouteCoordinator installBridge:routeCoordinator];

  NSDictionary<NSString *, NSString *> *environment = NSProcessInfo.processInfo.environment;
  BOOL isRunningTests = environment[@"XCTestConfigurationFilePath"] != nil ||
                        environment[@"XCInjectBundleInto"] != nil;
  [routeCoordinator openStartupWithEnvironment:environment
                                 launchOptions:launchOptions ?: @{}
                                   homepageURL:HOMEPAGE_URL
                                isRunningTests:isRunningTests
                                      callback:^(__unused id payload){
                                      }];
}

- (BOOL)application:(UIApplication *)app
            openURL:(NSURL *)url
            options:(NSDictionary<UIApplicationOpenURLOptionsKey, id> *)options {
  return [self openExternalURL:url];
}

- (BOOL)openExternalURL:(NSURL *)url {
  if (url.scheme.length == 0) {
    return NO;
  }
  [[LXRouteCoordinator currentBridge] openExternalURL:url
                                             callback:^(__unused id payload){
                                             }];
  return YES;
}

- (BOOL)application:(UIApplication *)application
    continueUserActivity:(NSUserActivity *)userActivity
      restorationHandler:
          (void (^)(NSArray<id<UIUserActivityRestoring>> *_Nullable))restorationHandler {
  return [self continueUserActivity:userActivity];
}

- (BOOL)continueUserActivity:(NSUserActivity *)userActivity {
  NSURL *webpageURL = userActivity.webpageURL;
  if (webpageURL == nil) {
    return NO;
  }
  [[LXRouteCoordinator currentBridge] openUniversalLinkURL:webpageURL
                                                  callback:^(__unused id payload){
                                                  }];
  return YES;
}

@end

@implementation LXExplorerSceneDelegate

- (void)scene:(UIScene *)scene
    willConnectToSession:(UISceneSession *)session
                 options:(UISceneConnectionOptions *)connectionOptions {
  if (![scene isKindOfClass:UIWindowScene.class]) {
    return;
  }

  NSMutableDictionary<UIApplicationLaunchOptionsKey, id> *launchOptions = [NSMutableDictionary new];
  launchOptions[UIApplicationLaunchOptionsURLKey] = connectionOptions.URLContexts.anyObject.URL;
  for (NSUserActivity *activity in connectionOptions.userActivities) {
    if (activity.webpageURL) {
      launchOptions[UIApplicationLaunchOptionsUserActivityDictionaryKey] = activity;
      break;
    }
  }

  self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene];
  AppDelegate *appDelegate = (AppDelegate *)UIApplication.sharedApplication.delegate;
  [appDelegate connectWindow:self.window launchOptions:launchOptions];
}

- (void)scene:(UIScene *)scene openURLContexts:(NSSet<UIOpenURLContext *> *)URLContexts {
  AppDelegate *appDelegate = (AppDelegate *)UIApplication.sharedApplication.delegate;
  for (UIOpenURLContext *context in URLContexts) {
    [appDelegate openExternalURL:context.URL];
  }
}

- (void)scene:(UIScene *)scene continueUserActivity:(NSUserActivity *)userActivity {
  AppDelegate *appDelegate = (AppDelegate *)UIApplication.sharedApplication.delegate;
  [appDelegate continueUserActivity:userActivity];
}

- (void)sceneDidDisconnect:(UIScene *)scene {
  AppDelegate *appDelegate = (AppDelegate *)UIApplication.sharedApplication.delegate;
  if (appDelegate.window == self.window) {
    [LXRouteCoordinator installBridge:nil];
    appDelegate.navigationController = nil;
    appDelegate.window = nil;
  }
  self.window = nil;
}

@end
