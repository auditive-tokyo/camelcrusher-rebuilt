#import "camelcrusher_recalled/CamelCrusherRecalledAudioUnit.h"
#import "CamelCrusherRecalledViewController.h"

#include "PresetMenuChecks.h"

#include <cmath>

namespace {
NSArray<NSNumber*>* parameterValues(AUAudioUnit* unit) {
  NSMutableArray<NSNumber*>* values = [NSMutableArray array];
  for (AUParameter* parameter in unit.parameterTree.allParameters) {
    [values addObject:@(parameter.value)];
  }
  return values;
}

NSControl* findControl(NSView* view, SEL action) {
  if ([view isKindOfClass:NSControl.class] && ((NSControl*)view).action == action) {
    return (NSControl*)view;
  }
  for (NSView* child in view.subviews) {
    if (NSControl* control = findControl(child, action)) return control;
  }
  return nil;
}

void collectKnobs(NSView* view, NSMutableDictionary<NSNumber*, NSNumber*>* knobs) {
  if ([view isKindOfClass:NSControl.class] &&
      ((NSControl*)view).action == NSSelectorFromString(@"handleParameterChange:")) {
    knobs[@(view.tag)] = @(((NSControl*)view).floatValue);
  }
  for (NSView* child in view.subviews) collectKnobs(child, knobs);
}

void press(NSView* root, NSString* action) {
  NSControl* button = findControl(root, NSSelectorFromString(action));
  CC_CHECK(button != nil);
  [button sendAction:button.action to:button.target];
}
}  // namespace

int main() {
  @autoreleasepool {
    [NSApplication sharedApplication];
    NSError* error = nil;
    auto* unit = [[CamelCrusherRecalledAudioUnit alloc]
        initWithComponentDescription:[CamelCrusherRecalledAudioUnit componentDescription]
                             options:0
                               error:&error];
    CC_CHECK(unit != nil);
    auto* controller = [[CamelCrusherRecalledViewController alloc] initWithAudioUnit:unit];
    NSView* root = controller.view;
    NSPopUpButton* menu = findPresetMenu(root);
    CC_CHECK(menu != nil);

    NSMutableArray<NSString*>* expected = [NSMutableArray arrayWithObject:@"Current State"];
    for (AUAudioUnitPreset* preset in unit.factoryPresets) [expected addObject:preset.name];
    CC_CHECK(expected.count == 21U);
    CC_CHECK([menu.itemTitles isEqualToArray:expected]);
    CC_CHECK(menu.indexOfSelectedItem == 0);

    // Every preset can be chosen, and the list stays complete and in order.
    for (NSInteger index = 1; index <= 20; ++index) {
      choosePreset(menu, index);
      CC_CHECK(unit.currentPreset.number == index - 1);
      CC_CHECK([menu.itemTitles isEqualToArray:expected]);
      CC_CHECK(menu.indexOfSelectedItem == index);
    }

    // Current State forgets the preset and keeps the sound.
    choosePreset(menu, 1);
    NSArray<NSNumber*>* before = parameterValues(unit);
    choosePreset(menu, 0);
    CC_CHECK(unit.currentPreset == nil);
    CC_CHECK(menu.indexOfSelectedItem == 0);
    CC_CHECK([parameterValues(unit) isEqualToArray:before]);

    // The arrows go through all entries in both directions.
    press(root, @"handlePreviousProgram:");
    CC_CHECK(unit.currentPreset.number == 19);
    for (NSInteger step = 0; step < 21; ++step) press(root, @"handleNextProgram:");
    CC_CHECK(unit.currentPreset.number == 19);
    press(root, @"handleNextProgram:");
    CC_CHECK(unit.currentPreset == nil);

    // Randomize leaves the preset, and the knobs show the new settings.
    choosePreset(menu, 1);
    press(root, @"handleRandomize:");
    CC_CHECK(unit.currentPreset == nil);
    CC_CHECK(menu.indexOfSelectedItem == 0);
    NSMutableDictionary<NSNumber*, NSNumber*>* knobs = [NSMutableDictionary dictionary];
    collectKnobs(root, knobs);
    CC_CHECK(knobs.count == 12U);
    for (NSNumber* tag in knobs) {
      const float value = [unit.parameterTree parameterWithAddress:tag.unsignedLongLongValue].value;
      CC_CHECK(std::abs(knobs[tag].floatValue - value) < 1.0e-4F);
    }

    // The state saved with no preset selected comes back that way.
    unit.fullState = unit.fullState;
    CC_CHECK(unit.currentPreset == nil || unit.currentPreset.number < 0);
    choosePreset(menu, 1);
    CC_CHECK([menu.itemTitles isEqualToArray:expected]);
    CC_CHECK(menu.indexOfSelectedItem == 1);
  }
  return 0;
}
