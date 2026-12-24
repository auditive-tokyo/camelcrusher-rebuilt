#pragma once

#import <AppKit/AppKit.h>
#include "TestSupport.h"

namespace {
NSPopUpButton* findPresetMenu(NSView* view) {
  if ([view isKindOfClass:NSPopUpButton.class]) {
    return (NSPopUpButton*)view;
  }
  for (NSView* child in view.subviews) {
    if (NSPopUpButton* menu = findPresetMenu(child)) return menu;
  }
  return nil;
}

// What a user does: choose an entry, which runs the menu's action.
void choosePreset(NSPopUpButton* menu, NSInteger index) {
  [menu selectItemAtIndex:index];
  [menu sendAction:menu.action to:menu.target];
}
}  // namespace
