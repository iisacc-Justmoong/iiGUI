#include "CocoaHostDelegate.h"
#include "HostFileRequests.h"
#import <CoreServices/CoreServices.h>
#include <utility>

@implementation IIGUIHostDelegate
- (void)installQuitAppleEventHandler {
    [NSAppleEventManager.sharedAppleEventManager setEventHandler:self
        andSelector:@selector(handleQuitAppleEvent:withReplyEvent:)
        forEventClass:kCoreEventClass andEventID:kAEQuitApplication];
}
- (void)applicationWillFinishLaunching:(NSNotification*)notification {
    (void)notification;
    // AppKit installs its default core-event handlers during startup. Reapply
    // the host-owned quit handler after that installation when needed.
    [self installQuitAppleEventHandler];
}
- (void)handleQuitAppleEvent:(NSAppleEventDescriptor*)event withReplyEvent:(NSAppleEventDescriptor*)reply {
    (void)event;
    // The accepted path lets Host::run unwind normally after the event reply;
    // AppKit's default NSTerminateCancel would falsely report cancellation.
    __block bool accepted=false;
    void (^request)(void)=^{
        accepted=callbacks && callbacks->request_close && callbacks->request_close();
    };
    // Self-addressed Apple events may be dispatched on their sender thread.
    // All host/window callbacks and their lifetimes belong to the main thread.
    if (NSThread.isMainThread) request();
    else dispatch_sync(dispatch_get_main_queue(),request);
    if (!accepted)
        [reply setParamDescriptor:[NSAppleEventDescriptor descriptorWithInt32:userCanceledErr]
                     forKeyword:keyErrorNumber];
}
- (void)applicationDidBecomeActive:(NSNotification*)notification {
    (void)notification;if(callbacks && callbacks->activity)callbacks->activity(true);
}
- (void)applicationDidResignActive:(NSNotification*)notification {
    (void)notification;if(callbacks && callbacks->activity)callbacks->activity(false);
}
- (void)applicationDidHide:(NSNotification*)notification {
    (void)notification;if(callbacks && callbacks->application_hidden)callbacks->application_hidden(true);
}
- (void)applicationDidUnhide:(NSNotification*)notification {
    (void)notification;if(callbacks && callbacks->application_hidden)callbacks->application_hidden(false);
}
- (void)application:(NSApplication*)application openFiles:(NSArray<NSString*>*)filenames {
    if(!callbacks||!callbacks->files||filenames.count>ii::gui::detail::HostFileRequests::maximum_paths){[application replyToOpenOrPrint:NSApplicationDelegateReplyFailure];return;}
    try {
        std::vector<std::string> paths;
        paths.reserve(filenames.count);
        for(NSString* path in filenames){
            NSData* bytes=[path dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
            if(!bytes||!bytes.length||bytes.length>ii::gui::detail::HostFileRequests::maximum_path_bytes){[application replyToOpenOrPrint:NSApplicationDelegateReplyFailure];return;}
            paths.emplace_back(static_cast<const char*>(bytes.bytes),bytes.length);
        }
        const bool accepted=callbacks->files(std::move(paths));
        [application replyToOpenOrPrint:(accepted ? NSApplicationDelegateReplySuccess : NSApplicationDelegateReplyFailure)];
    } catch (...) { [application replyToOpenOrPrint:NSApplicationDelegateReplyFailure]; }
}
- (void)displayFrame:(CADisplayLink*)sender {
    if(callbacks && callbacks->frame) callbacks->frame(sender.targetTimestamp,sender.targetTimestamp-sender.timestamp);
}
- (void)windowDidResize:(NSNotification*)notification {
    (void)notification;
    if (callbacks && callbacks->resize) callbacks->resize();
}
- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
    (void)notification;
    if (callbacks && callbacks->backing_changed) callbacks->backing_changed();
}
- (void)windowDidChangeScreen:(NSNotification*)notification {
    (void)notification;
    if (callbacks && callbacks->display_profile_changed) callbacks->display_profile_changed();
}
- (void)windowDidMiniaturize:(NSNotification*)notification {
    (void)notification;if(callbacks && callbacks->window_visible)callbacks->window_visible(false);
}
- (void)windowDidDeminiaturize:(NSNotification*)notification {
    (void)notification;if(callbacks && callbacks->window_visible)callbacks->window_visible(true);
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    return !callbacks || !callbacks->may_close || callbacks->may_close();
}
- (void)windowWillClose:(NSNotification*)notification {
    (void)notification;
    if (callbacks && callbacks->did_close) callbacks->did_close();
}
- (void)requestQuit:(id)sender {
    (void)sender;
    if (callbacks && callbacks->request_close) callbacks->request_close();
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
    (void)sender;
    [self requestQuit:nil];
    // Return through Host::run so C++ owners and Runtime workers can shut down.
    return NSTerminateCancel;
}
@end
