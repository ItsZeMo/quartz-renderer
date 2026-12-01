// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#include "ios.hpp"

#import <UIKit/UIKit.h>

#include <string>

namespace quartz::platform {
    static UIViewController* topViewController() {
        UIWindow* window = nil;
        for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
            if (scene.activationState != UISceneActivationStateForegroundActive) continue;
            if (![scene isKindOfClass:UIWindowScene.class]) continue;
            for (UIWindow* candidate in ((UIWindowScene*)scene).windows) {
                if (candidate.isKeyWindow) {
                    window = candidate;
                    break;
                }
            }
            if (window) break;
        }
        if (!window) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            window = UIApplication.sharedApplication.keyWindow ?: UIApplication.sharedApplication.windows.firstObject;
#pragma clang diagnostic pop
        }

        UIViewController* controller = window.rootViewController;
        while (controller.presentedViewController) {
            controller = controller.presentedViewController;
        }
        return controller;
    }

    void presentShareSheet(std::string const& file) {
        std::string path = file;
        dispatch_async(dispatch_get_main_queue(), ^{
            NSString* nsPath = [NSString stringWithUTF8String:path.c_str()];
            if (!nsPath || ![[NSFileManager defaultManager] fileExistsAtPath:nsPath]) return;

            UIViewController* root = topViewController();
            if (!root) return;

            NSURL* url = [NSURL fileURLWithPath:nsPath];
            UIActivityViewController* sheet = [[UIActivityViewController alloc] initWithActivityItems:@[url]
                                                                                applicationActivities:nil];

            NSDictionary* info = NSBundle.mainBundle.infoDictionary;
            if (!info[@"NSPhotoLibraryAddUsageDescription"] && !info[@"NSPhotoLibraryUsageDescription"]) {
                sheet.excludedActivityTypes = @[UIActivityTypeSaveToCameraRoll];
            }

            if (UIPopoverPresentationController* popover = sheet.popoverPresentationController) {
                // iPad: anchor the popover in the middle of the screen
                popover.sourceView = root.view;
                popover.sourceRect = CGRectMake(CGRectGetMidX(root.view.bounds), CGRectGetMidY(root.view.bounds), 1, 1);
                popover.permittedArrowDirections = 0;
            }

            [root presentViewController:sheet animated:YES completion:nil];
        });
    }

    static UIBackgroundTaskIdentifier s_backgroundTask = UIBackgroundTaskInvalid;

    void beginBackgroundTask() {
        if (s_backgroundTask != UIBackgroundTaskInvalid) return;
        s_backgroundTask = [UIApplication.sharedApplication beginBackgroundTaskWithName:@"QuartzRenderFinish"
                                                                      expirationHandler:^{
                                                                          endBackgroundTask();
                                                                      }];
    }

    void endBackgroundTask() {
        if (s_backgroundTask == UIBackgroundTaskInvalid) return;
        [UIApplication.sharedApplication endBackgroundTask:s_backgroundTask];
        s_backgroundTask = UIBackgroundTaskInvalid;
    }

    static std::function<void()> s_resignActiveCallback;
    static id s_resignActiveObserver = nil;

    void onWillResignActive(std::function<void()> callback) {
        s_resignActiveCallback = std::move(callback);
        if (s_resignActiveObserver) return;
        // queue:nil runs the block synchronously on the posting (main) thread,
        // while the app is still allowed to use the GPU and the encoder
        s_resignActiveObserver = [[NSNotificationCenter defaultCenter]
            addObserverForName:UIApplicationWillResignActiveNotification
                        object:nil
                         queue:nil
                    usingBlock:^(NSNotification*) {
                        if (s_resignActiveCallback) s_resignActiveCallback();
                    }];
    }
}
