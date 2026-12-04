// AimonPet.m - see AimonPet.h. Coordinates: the core works in pixels with the origin at the top left of the work area
// (the main screen's visibleFrame x backing scale); AppKit's origin is at the bottom left, in points.
#import "AimonPet.h"
#include "tailmon_core.h"
#include <string.h>
#include <zlib.h>

#define PET_POINTS 128   // her height in points

static uint32_t g_now;
static int g_work_w = 1440, g_work_h = 860;
static int g_pressed, g_px, g_py;

static uint32_t cb_now(void *u) { (void)u; return g_now; }
static int cb_minutes(void *u)
{
    (void)u;
    NSDateComponents *c = [[NSCalendar currentCalendar] components:NSCalendarUnitHour | NSCalendarUnitMinute fromDate:[NSDate date]];
    return (int)(c.hour * 60 + c.minute);
}
static void cb_work(void *u, TmRect *o) { (void)u; o->left = 0; o->top = 0; o->right = g_work_w; o->bottom = g_work_h; }
static int cb_pointer(void *u, int32_t *x, int32_t *y) { (void)u; if (!g_pressed) return 0; *x = g_px; *y = g_py; return 1; }
static int cb_unpack(void *u, const void *src, size_t n, void *dst, size_t dn, size_t *written)
{
    uLongf got = (uLongf)dn;
    (void)u;
    int ok = uncompress((Bytef *)dst, &got, (const Bytef *)src, (uLong)n) == Z_OK && got == dn;
    *written = got;
    return ok;
}

@class AimonPet;
@interface PetView : NSView
@property (nonatomic, weak) AimonPet *pet;
@property (nonatomic) CGImageRef image;
@end

@interface PetWindow : NSWindow
@end
@implementation PetWindow
- (BOOL)canBecomeKeyWindow { return NO; }
- (BOOL)canBecomeMainWindow { return NO; }
@end

@interface AimonPet () {
    TmCore *_core;
    NSData *_pack, *_clips;           // the core keeps the pack's pointer: held until the core is replaced
    NSData *_nextPack, *_nextClips;   // waiting for the old form's teleport out
    NSString *_nextForm;
    int _spriteW, _spriteH;
    CGFloat _scale;
    uint32_t *_pix;
    CGContextRef _ctx;
    PetWindow *_window;
    PetView *_view;
    TmFrame _frame;
    int _painted, _paintedMirror;
    BOOL _dragging, _wantArrive, _shown;
    NSString *_arriveState;
}
- (void)mouseDown:(NSEvent *)e;
- (void)mouseDragged:(NSEvent *)e;
- (void)mouseUp:(NSEvent *)e;
- (BOOL)alphaAtScreenPoint:(NSPoint)p;
@end

@implementation PetView
- (BOOL)isFlipped { return NO; }
- (BOOL)acceptsFirstMouse:(NSEvent *)e { return YES; }
- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    CGContextRef c = [[NSGraphicsContext currentContext] CGContext];
    CGContextClearRect(c, self.bounds);
    if (_image) CGContextDrawImage(c, self.bounds, _image);
}
- (void)mouseDown:(NSEvent *)e { [self.pet mouseDown:e]; }
- (void)mouseDragged:(NSEvent *)e { [self.pet mouseDragged:e]; }
- (void)mouseUp:(NSEvent *)e { [self.pet mouseUp:e]; }
- (void)rightMouseDown:(NSEvent *)e { if (self.pet.onMenuRequest) self.pet.onMenuRequest(e, self); }
- (void)dealloc { if (_image) CGImageRelease(_image); }
@end

@implementation AimonPet
@synthesize form = _formName;

- (instancetype)init
{
    if ((self = [super init])) {
        _painted = -1; _paintedMirror = -1;
        [self screenChanged];
        _view = [[PetView alloc] initWithFrame:NSZeroRect];
        _view.pet = self;
        _window = [[PetWindow alloc] initWithContentRect:NSMakeRect(0, 0, 64, 64) styleMask:NSWindowStyleMaskBorderless
                                                 backing:NSBackingStoreBuffered defer:NO];
        _window.opaque = NO;
        _window.backgroundColor = [NSColor clearColor];
        _window.hasShadow = NO;
        _window.level = NSStatusWindowLevel;
        _window.ignoresMouseEvents = YES;
        _window.releasedWhenClosed = NO;
        _window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary |
                                     NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorIgnoresCycle;
        _window.contentView = _view;
    }
    return self;
}

- (NSRect)workFrame
{
    NSScreen *s = [NSScreen screens].firstObject ?: [NSScreen mainScreen];
    return s.visibleFrame;
}

- (void)screenChanged
{
    NSScreen *s = [NSScreen screens].firstObject ?: [NSScreen mainScreen];
    _scale = s.backingScaleFactor > 0 ? s.backingScaleFactor : 1;
    g_work_w = (int)(s.visibleFrame.size.width * _scale);
    g_work_h = (int)(s.visibleFrame.size.height * _scale);
}

- (NSString *)form { return _nextForm ?: _formName; }
- (BOOL)hasPack { return _core != NULL; }
- (BOOL)visible { return _shown; }

- (void)destroyCore
{
    if (_core) { tm_core_destroy(_core); free(_core); _core = NULL; }
    free(_pix); _pix = NULL;
    if (_ctx) { CGContextRelease(_ctx); _ctx = NULL; }
    _painted = -1;
}

- (BOOL)openCoreWithPack:(NSData *)pack clips:(NSData *)clips
{
    NSString *text = [[NSString alloc] initWithData:clips encoding:NSUTF8StringEncoding];
    if (!text) return NO;
    NSScanner *sc = [NSScanner scannerWithString:text];
    int cw = 0, ch = 0;
    [sc scanUpToString:@"canvas " intoString:NULL];
    if (![sc scanString:@"canvas " intoString:NULL] || ![sc scanInt:&cw] || ![sc scanInt:&ch] || cw <= 0 || ch <= 0) return NO;
    int h = (int)(PET_POINTS * _scale), w = cw * h / ch;
    TmPlatform p;
    memset(&p, 0, sizeof(p));
    p.now_ms = cb_now; p.local_minutes = cb_minutes; p.work_area = cb_work; p.pointer = cb_pointer; p.decompress = cb_unpack;
    TmCore *core = tm_core_create(&p);
    if (!core) return NO;
    tm_core_set_flags(core, 1, 1, 1, 1, 1, 1);
    tm_core_set_art(core, (1u << TM_ART_SLOTS) - 1u, (1u << TM_ART_SLOTS) - 1u, 1);
    tm_core_set_metrics(core, w, h, (int)(96 * _scale), 16667);
    if (!tm_core_load_motion(core, pack.bytes, pack.length, w, h, cb_unpack, NULL) ||
        !tm_core_load_species(core, (const char *)clips.bytes, clips.length)) {
        tm_core_destroy(core); free(core);
        return NO;
    }
    [self destroyCore];
    _core = core; _pack = pack; _clips = clips;
    _spriteW = w; _spriteH = h;
    _pix = (uint32_t *)calloc((size_t)w * h, 4);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    _ctx = CGBitmapContextCreate(_pix, w, h, 8, (size_t)w * 4, cs, kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGColorSpaceRelease(cs);
    tm_core_set_seed(_core, (uint32_t)arc4random());
    tm_core_start(_core, g_now, (g_work_w - w) / 2, g_work_h - h);
    tm_core_vanish(_core);   // not shown until the presence says so
    _shown = NO;
    [_window setContentSize:NSMakeSize(w / _scale, h / _scale)];
    return YES;
}

- (BOOL)setPack:(NSData *)pack clips:(NSData *)clips form:(NSString *)form
{
    if (_core && _shown) {   // the old form teleports out, then the new one in
        _nextPack = pack; _nextClips = clips; _nextForm = form;
        tm_core_morph_out(_core);
        return YES;
    }
    if (![self openCoreWithPack:pack clips:clips]) return NO;
    _formName = [form copy];
    if (_wantArrive) { _wantArrive = NO; [self arriveWithState:_arriveState]; }
    return YES;
}

- (void)arriveWithState:(NSString *)stateJSON
{
    if (!_core) { _wantArrive = YES; _arriveState = [stateJSON copy]; return; }
    _wantArrive = NO;
    if (stateJSON.length) tm_core_load_state(_core, stateJSON.UTF8String);
    tm_core_arrive(_core, -1);
    _shown = YES;
}
- (void)resume { if (_core) { tm_core_resume_here(_core); _shown = YES; } else _wantArrive = NO; }
- (void)leave { _wantArrive = NO; if (_core) tm_core_leave(_core); }
- (void)vanish { _wantArrive = NO; if (_core) { tm_core_vanish(_core); } _shown = NO; [_window orderOut:nil]; }
- (void)recall
{
    if (!_core) return;
    tm_core_set_position(_core, (g_work_w - _spriteW) / 2, g_work_h - _spriteH);
    tm_core_resume_here(_core);
    _shown = YES;
}
- (NSString *)saveState
{
    char buf[TM_STATE_MAX + 1];
    if (!_core || !_shown || tm_core_save_state(_core, buf, sizeof(buf)) < 3) return nil;
    return [NSString stringWithUTF8String:buf];
}

- (void)tick:(uint32_t)ms
{
    g_now = ms;
    if (!_core) return;
    TmFrame f;
    memset(&f, 0, sizeof(f));
    tm_core_tick(_core, &f);
    // a form switch: the old form is out, load the new pack and teleport it in
    if (_nextPack && tm_core_morphing(_core) && tm_core_morph_ready(_core)) {
        NSData *pack = _nextPack, *clips = _nextClips;
        NSString *form = _nextForm;
        _nextPack = nil; _nextClips = nil; _nextForm = nil;
        if (tm_core_load_motion(_core, pack.bytes, pack.length, _spriteW, _spriteH, cb_unpack, NULL) &&
            tm_core_load_species(_core, (const char *)clips.bytes, clips.length)) {
            _pack = pack; _clips = clips; _formName = [form copy];
            tm_core_morph_in(_core);
        } else {
            tm_core_morph_in(_core);   // keep the old form's drawings: the new pack was refused
        }
        _painted = -1;
        tm_core_tick(_core, &f);
    }
    _frame = f;
    if (f.visible) tm_core_set_pet_at(_core, f.walk_at_x, f.walk_at_y);
    if (!f.visible) {
        if (_shown && !tm_core_morphing(_core)) _shown = NO;   // the teleport out ended
        if (_window.visible) [_window orderOut:nil];
        return;
    }
    _shown = YES;
    if (f.frame != (unsigned)_painted || f.mirrored != _paintedMirror) {
        if (tm_motion_paint(_core, f.frame, f.mirrored, _pix, _spriteW, _spriteH)) {
            CGImageRef img = CGBitmapContextCreateImage(_ctx);
            if (_view.image) CGImageRelease(_view.image);
            _view.image = img;
            _painted = (int)f.frame; _paintedMirror = f.mirrored;
            [_view setNeedsDisplay:YES];
        }
    }
    NSRect vf = [self workFrame];
    CGFloat x = vf.origin.x + f.walk_at_x / _scale;
    CGFloat y = vf.origin.y + (g_work_h - (f.walk_at_y + _spriteH)) / _scale;
    [_window setFrameOrigin:NSMakePoint(x, y)];
    _window.alphaValue = f.opacity / 255.0;
    if (!_window.visible) [_window orderFrontRegardless];
}

// ---- the mouse: the window ignores the mouse except while it is over her body (or she is being dragged)

- (BOOL)alphaAtScreenPoint:(NSPoint)p
{
    if (!_pix || !_window.visible) return NO;
    NSRect fr = _window.frame;
    if (!NSPointInRect(p, fr)) return NO;
    int x = (int)((p.x - fr.origin.x) * _scale), y = _spriteH - 1 - (int)((p.y - fr.origin.y) * _scale);
    if (x < 0 || y < 0 || x >= _spriteW || y >= _spriteH) return NO;
    return (_pix[(size_t)y * _spriteW + x] >> 24) > 24;
}

- (void)updateHitTest
{
    if (_dragging) return;
    BOOL over = [self alphaAtScreenPoint:[NSEvent mouseLocation]];
    if (_window.ignoresMouseEvents == over) _window.ignoresMouseEvents = !over;
}

- (void)coreMouse:(NSEvent *)e
{
    NSRect vf = [self workFrame];
    NSPoint p = [NSEvent mouseLocation];
    g_px = (int)((p.x - vf.origin.x) * _scale);
    g_py = (int)((vf.origin.y + vf.size.height - p.y) * _scale);
    (void)e;
}

- (void)mouseDown:(NSEvent *)e
{
    if (!_core) return;
    if (e.modifierFlags & NSEventModifierFlagControl) { if (self.onMenuRequest) self.onMenuRequest(e, _view); return; }
    [self coreMouse:e];
    _dragging = YES; g_pressed = 1;
    tm_core_press(_core, g_px, g_py, 0);
}
- (void)mouseDragged:(NSEvent *)e { if (_core && _dragging) { [self coreMouse:e]; tm_core_drag(_core, g_px, g_py); } }
- (void)mouseUp:(NSEvent *)e
{
    if (!_core || !_dragging) return;
    [self coreMouse:e];
    tm_core_release(_core, g_px, g_py);
    _dragging = NO; g_pressed = 0;
}

- (void)dealloc { [self destroyCore]; }
@end
