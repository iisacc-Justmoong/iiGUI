#import <AppKit/AppKit.h>
#import <CoreServices/CoreServices.h>
#include <iiGUI/Application.h>
#include <iiGUI/Host.h>
#include <iostream>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <crt_externs.h>

// Send a normal quit Apple event to exactly the supplied fixture process.
// No other running app or user document is addressed.
int send_quit(pid_t pid) {
    @autoreleasepool {
        auto target=[NSAppleEventDescriptor descriptorWithProcessIdentifier:pid];
        auto event=[NSAppleEventDescriptor appleEventWithEventClass:kCoreEventClass
            eventID:kAEQuitApplication targetDescriptor:target
            returnID:kAutoGenerateReturnID transactionID:kAnyTransactionID];
        NSError* error=nil;
        auto reply=[event sendEventWithOptions:NSAppleEventSendWaitForReply timeout:5 error:&error];
        if (error) return static_cast<int>(error.code);
        if (!reply) return INT32_MIN;
        auto value=[reply paramDescriptorForKeyword:keyErrorNumber];
        return value ? value.int32Value : 0;
    }
}

// Exercise the same Core-owned application driver used by applications such
// as Congregation. The sender is a child process that addresses only this
// fixture; a rejected first close is followed by a local accepted close.
int application_driver_quit(bool veto, char** argv) {
    @autoreleasepool {
        ii::runtime::Application application;
        std::shared_ptr<ii::gui::Host> host;
        std::thread sender;
        int requests=0, status=INT32_MIN;
        bool closed=false;
        auto attached=ii::gui::attach_application(application,
            {.title="iiGUI application driver quit fixture", .size={500,400}}, {
            .opened=[&] {
                const auto ui=host->executor();
                sender=std::thread([&,ui] {
                    auto pid_text=std::to_string(getpid());
                    char send[]="send";
                    char* arguments[]{argv[0],send,pid_text.data(),nullptr};
                    pid_t child=0;
                    if (posix_spawn(&child,argv[0],nullptr,nullptr,arguments,*_NSGetEnviron())==0) {
                        int result=0;
                        if (waitpid(child,&result,0)==child && WIFEXITED(result)) {
                            const int exit_status=WEXITSTATUS(result);
                            status=exit_status==0 ? 0 : exit_status==128 ? userCanceledErr : INT32_MIN;
                        }
                    }
                    if (veto || status!=0) (void)ui.post([&] { (void)host->request_close(); });
                });
            },
            .close_requested=[&] { return !veto || ++requests>1; },
            .closed=[&] { closed=true; }
        });
        if (!attached) return 1;
        host=*attached;
        const auto result=application.exec();
        if (sender.joinable()) sender.join();
        if (!result || !closed || status!=(veto ? userCanceledErr : 0) || (veto && requests!=2)) {
            std::cerr << "driver quit status=" << status << " closed=" << closed << " requests=" << requests << '\n';
            return 1;
        }
        std::cout << "COCOA_DRIVER_QUIT_OK " << (veto ? "veto" : "allow") << '\n';
        return 0;
    }
}

// The fixture addresses only its own process and creates no documents. A
// denied first request is followed by an accepted local close so neither test
// can leave a window running. All host state remains on the owner thread.
int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "send") {
        const auto status=send_quit(static_cast<pid_t>(std::stoi(argv[2])));
        std::cout << "COCOA_QUIT_SEND status=" << status << std::endl;
        return status==0 ? 0 : status==userCanceledErr ? 128 : 1;
    }
    if (argc != 2) return 2;
    const std::string_view mode(argv[1]);
    if (mode == "driver-allow" || mode == "driver-veto")
        return application_driver_quit(mode == "driver-veto", argv);
    const bool veto = mode == "veto" || mode == "external-veto";
    const bool external = mode == "external-allow" || mode == "external-veto";
    if (!veto && mode != "allow" && mode != "external-allow") return 2;
    @autoreleasepool {
        ii::gui::Host host({.title="iiGUI Apple event quit fixture", .size={500,400}});
        const auto ui = host.executor();
        std::thread sender;
        int requests=0, status=INT32_MIN;
        bool closed=false;
        const auto result=host.run({
            .opened=[&] {
                sender=std::thread([&] {
                    @autoreleasepool {
                        if (external) {
                            auto pid_text=std::to_string(getpid());
                            char send[]="send";
                            char* arguments[]{argv[0],send,pid_text.data(),nullptr};
                            pid_t child=0;
                            if (posix_spawn(&child,argv[0],nullptr,nullptr,arguments,*_NSGetEnviron())==0) {
                                int result=0;
                                if (waitpid(child,&result,0)==child && WIFEXITED(result)) {
                                    const int exit_status=WEXITSTATUS(result);
                                    status=exit_status==0 ? 0 : exit_status==128 ? userCanceledErr : INT32_MIN;
                                }
                            }
                        } else {
                            status=send_quit(getpid());
                        }
                        // Also release the fixture if the event was vetoed or
                        // the reply failed, rather than leave its window open.
                        if (veto || status!=0) (void)ui.post([&] { (void)host.request_close(); });
                    }
                });
            },
            .close_requested=[&] { return !veto || ++requests>1; },
            .closed=[&] { closed=true; }
        });
        if (sender.joinable()) sender.join();
        if (!result || !closed || status!=(veto ? userCanceledErr : 0) || (veto && requests!=2)) {
            std::cerr << "quit event status=" << status << " closed=" << closed << " requests=" << requests << '\n';
            return 1;
        }
        std::cout << "COCOA_QUIT_EVENT_OK " << argv[1] << '\n';
    }
}
