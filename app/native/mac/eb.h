// Shared by the Mac layer's files. Everything of AppKit's lives on the main thread, which is the UI thread: blocks sent to
// the main queue run while the window toolkit waits for events.
#pragma once
#include "unix.h"
#import <Cocoa/Cocoa.h>

NSString *ns(const uint8_t *s, size_t n);     // never nil
void path_add(Buf *b, NSString *path);        // a line more, its letters composed as other systems write them
NSWindow *win_of(uint64_t host);
NSString *app_id(void);                       // the bundle's, or what it would be
void desk_flash(bool on);
void downloaded(NSString *path);              // marks it as from the internet; the Dock's Downloads bounce

// The window toolkit's side (vendor/ui/mac/shell_mac.m).
typedef void (*UiMacDrop)(uint64_t host, int32_t what, int32_t x, int32_t y, const uint8_t *paths, size_t n);
extern void blood_mac_setup(UiMacDrop on_drop, bool accessory); // before the first window
extern void blood_mac_edit_menu(void *menu);
extern void blood_mac_wake(void);
extern void blood_mac_drag(uint64_t host);
extern uint32_t blood_mac_last_letter(bool *shift);
extern void *blood_mac_nswindow(uint64_t host);
extern uint64_t blood_ui_set_visible(uint64_t host, uint64_t visible);
int64_t eb_folder(int32_t which, uint8_t *out, size_t n);

void files_dragged(uint64_t host, int32_t what, int32_t x, int32_t y, const uint8_t *paths, size_t n);
