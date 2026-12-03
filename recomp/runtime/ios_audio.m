// The audio session on iPadOS and iOS (QILIN_IOS builds only; ios.hpp
// declares these). SDL3 plays through an AudioQueue on the shared
// AVAudioSession: it sets the session's category (playback), makes it active,
// and pauses its queue for an interruption (a call, an alarm, Siri) until the
// interruption ends or the app is active again. What it leaves alone is here:
// - the session's hardware I/O buffer, the system's default (often about
//   20 ms) unless asked: a rhythm game asks for a short one, as the desktops'
//   SDL path asks for a 128-sample device buffer (host.cpp). The system
//   grants what the hardware allows;
// - saying that an interruption is on, so the game stands still while its
//   sound does (host.cpp parks it) instead of running on in silence;
// - saying that the output changed (headphones in or out, a wireless
//   speaker), which changes the I/O buffer and the output's own latency.
// Objective-C: AVFoundation's API. No ARC is assumed (nothing is kept here
// but what the notification centre keeps itself).
#import <AVFoundation/AVFoundation.h>

#include <stdatomic.h>
#include <stdio.h>

static atomic_int g_interrupted;    // 1 from an interruption's start to its end
static atomic_int g_route_changes;  // how many times the output changed
static atomic_int g_resets;         // how many times the system's sound service started again

void qilin_ios_audio_watch(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        // (The blocks run on whichever thread posts: they only set atomics.)
        NSNotificationCenter* centre = [NSNotificationCenter defaultCenter];
        (void)[centre addObserverForName:AVAudioSessionInterruptionNotification
                            object:nil
                             queue:nil
                        usingBlock:^(NSNotification* note) {
                            NSNumber* type = note.userInfo[AVAudioSessionInterruptionTypeKey];
                            if (type && type.unsignedIntegerValue == AVAudioSessionInterruptionTypeBegan) {
                                // Before iOS 16 a "began" also said, late, that the app had been
                                // suspended (reason 1), with no end to follow: not one to wait out.
                                NSNumber* reason = note.userInfo[AVAudioSessionInterruptionReasonKey];
                                if (reason && reason.unsignedIntegerValue == 1) return;
                                atomic_store(&g_interrupted, 1);
                            } else {
                                atomic_store(&g_interrupted, 0);
                            }
                        }];
        (void)[centre addObserverForName:AVAudioSessionRouteChangeNotification
                            object:nil
                             queue:nil
                        usingBlock:^(NSNotification* note) {
                            (void)note;
                            atomic_fetch_add(&g_route_changes, 1);
                        }];
        (void)[centre addObserverForName:AVAudioSessionMediaServicesWereResetNotification
                            object:nil
                             queue:nil
                        usingBlock:^(NSNotification* note) {
                            (void)note;
                            atomic_fetch_add(&g_resets, 1);
                        }];
    });
}

int qilin_ios_audio_interrupted(void) { return atomic_load(&g_interrupted); }
void qilin_ios_audio_interruption_over(void) { atomic_store(&g_interrupted, 0); }
int qilin_ios_audio_route_changes(void) { return atomic_load(&g_route_changes); }
int qilin_ios_audio_resets(void) { return atomic_load(&g_resets); }

double qilin_ios_prefer_io_buffer(double seconds) {
    @autoreleasepool {
        AVAudioSession* session = [AVAudioSession sharedInstance];
        NSError* error = nil;
        if (![session setPreferredIOBufferDuration:seconds error:&error]) return -1.0;
        return session.preferredIOBufferDuration;
    }
}

double qilin_ios_io_buffer(void) {
    @autoreleasepool {
        return [AVAudioSession sharedInstance].IOBufferDuration;
    }
}

double qilin_ios_output_latency(void) {
    @autoreleasepool {
        return [AVAudioSession sharedInstance].outputLatency;
    }
}

void qilin_ios_audio_describe(char* text, size_t size) {
    if (!text || size == 0) return;
    @autoreleasepool {
        AVAudioSession* session = [AVAudioSession sharedInstance];
        AVAudioSessionPortDescription* port = session.currentRoute.outputs.firstObject;
        const char* name = port.portName.UTF8String;
        const char* type = port.portType.UTF8String;
        snprintf(text, size, "%s (%s), %.0f Hz", name ? name : "no output", type ? type : "none", session.sampleRate);
    }
}
