#import <AppKit/AppKit.h>
#import <AudioToolbox/AudioToolbox.h>

// The app only carries the Audio Unit extension. The installer opens it once so
// that macOS registers the extension; it shows nothing, so it has to quit itself.

namespace {

constexpr NSTimeInterval kCheckInterval = CAMELCRUSHER_AU_HOST_CHECK_SECONDS;
constexpr NSTimeInterval kGiveUpAfter = CAMELCRUSHER_AU_HOST_GIVE_UP_SECONDS;

constexpr OSType fourCharCode(const char (&code)[5]) {
  OSType value = 0;
  for (int index = 0; index < 4; ++index) {
    value = (value << 8) | static_cast<unsigned char>(code[index]);
  }
  return value;
}

bool audioUnitIsRegistered() {
  const AudioComponentDescription description = {
      .componentType = fourCharCode(CAMELCRUSHER_AU_COMPONENT_TYPE),
      .componentSubType = fourCharCode(CAMELCRUSHER_AU_COMPONENT_SUBTYPE),
      .componentManufacturer = fourCharCode(CAMELCRUSHER_COMPANY_CODE),
  };
  return AudioComponentFindNext(nullptr, &description) != nullptr;
}

}  // namespace

@interface CamelCrusherRecalledHostAppDelegate : NSObject <NSApplicationDelegate>
@end

@implementation CamelCrusherRecalledHostAppDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
  NSDate* giveUp = [NSDate dateWithTimeIntervalSinceNow:kGiveUpAfter];
  [NSTimer scheduledTimerWithTimeInterval:kCheckInterval
                                  repeats:YES
                                    block:^(NSTimer* timer) {
                                      if (audioUnitIsRegistered() || giveUp.timeIntervalSinceNow <= 0) {
                                        [timer invalidate];
                                        [NSApp terminate:nil];
                                      }
                                    }];
}

@end

int main(int argc, const char* argv[]) {
  @autoreleasepool {
    NSApplication* app = [NSApplication sharedApplication];
    [app setActivationPolicy:NSApplicationActivationPolicyProhibited];
    CamelCrusherRecalledHostAppDelegate* delegate =
        [[CamelCrusherRecalledHostAppDelegate alloc] init];
    [app setDelegate:delegate];
    [app run];
  }
  return 0;
}
