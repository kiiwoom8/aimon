// AimonPet.h - the pet on this Mac's screen: the pet core (tailmon_core.c) in species mode, drawn in a transparent
// borderless window that stays above other windows, clicks pass through it except over her body, walking along the
// bottom of the main screen's usable area. One pet, one screen at a time (the presence decides when she is shown).
#import <Cocoa/Cocoa.h>

@interface AimonPet : NSObject
// The active form's pack: <form>-z.vtm (zlib) and <form>.clips. While she is shown the old form teleports out and the new
// one in (tm_core_morph_*); else the pack is swapped at once.
- (BOOL)setPack:(NSData *)pack clips:(NSData *)clips form:(NSString *)form;
@property (nonatomic, readonly, copy) NSString *form;
@property (nonatomic, readonly) BOOL hasPack;

// the presence's decisions (main thread)
- (void)arriveWithState:(NSString *)stateJSON;   // teleport in (the state of the device she came from, or nil)
- (void)resume;                                  // show her where she is, no teleport (a confirmed lease lapse)
- (void)leave;                                   // teleport out
- (void)vanish;                                  // hide at once
- (void)recall;                                  // bring her back into the middle of the screen's bottom
- (NSString *)saveState;                         // tm_core_save_state, or nil
@property (nonatomic, readonly) BOOL visible;    // drawn now (or fading)

// every refresh (60 Hz), main thread; `ms` is a monotonic millisecond clock
- (void)tick:(uint32_t)ms;
// ~30 Hz: click-through everywhere except over her body
- (void)updateHitTest;
// she was clicked (press and release without a drag)
@property (nonatomic, copy) void (^onMenuRequest)(NSEvent *event, NSView *view);
// the screen's size changed
- (void)screenChanged;
@end
