// main.m - Aimon for macOS: the menu-bar app around the pet (AimonPet.m), the account (AimonNet.m) and the presence
// (aimon_logic.c, the rules of tailmon_presence.c). Scope (README "macOS"): the pet, Google sign-in, one screen at a
// time with summon and send; no Vim module, no recorder, no parcels, no shortcut bubble.
//
// Threads: the main thread owns the pet and the presence state; every server call runs on the serial queue `_net` (one
// at a time, like the PC's command worker) or on the long-poll thread, and answers come back through the main queue.
#import <Cocoa/Cocoa.h>
#import <CommonCrypto/CommonDigest.h>
#import "AimonNet.h"
#import "AimonPet.h"
#include "aimon_logic.h"

// ---------------------------------------------------------------------------
// texts (ko, en, ja)

enum { S_SUMMON, S_SEND, S_MENU, S_SIGNIN, S_QUIT, S_ST_OUT, S_ST_HERE, S_ST_ELSE, S_ST_LOAD, S_ST_PARKED,
       S_ASK_TITLE, S_ASK_TEXT, S_ASK_OK, S_ASK_LATER, S_FAIL, S_NO_PHONE, S_COUNT };
static NSString *const kText[S_COUNT][3] = {
    [S_SUMMON] = {@"이 Mac으로 소환", @"Summon to this Mac", @"このMacに召喚"},
    [S_SEND] = {@"폰으로 보내기", @"Send to phone", @"スマホへ送る"},
    [S_MENU] = {@"아이몬 메뉴 열기", @"Open Aimon menu", @"アイモンのメニューを開く"},
    [S_SIGNIN] = {@"Google 계정으로 로그인...", @"Sign in with Google...", @"Googleアカウントでログイン..."},
    [S_QUIT] = {@"종료", @"Quit", @"終了"},
    [S_ST_OUT] = {@"로그인이 필요해요", @"Sign-in needed", @"ログインが必要です"},
    [S_ST_HERE] = {@"여기 있어요", @"She is here", @"ここにいます"},
    [S_ST_ELSE] = {@"다른 기기에 있어요", @"She is on another device", @"ほかの端末にいます"},
    [S_ST_LOAD] = {@"모습을 받는 중...", @"Fetching her look...", @"姿を取得中..."},
    [S_ST_PARKED] = {@"쉬고 있어요", @"Resting", @"休んでいます"},
    [S_ASK_TITLE] = {@"아이몬", @"Aimon", @"アイモン"},
    [S_ASK_TEXT] = {@"아이몬은 Google 계정으로 로그인해야 나타나요. 지금 로그인할까요?",
                    @"Aimon appears only when you are signed in with a Google account. Sign in now?",
                    @"アイモンはGoogleアカウントでログインすると現れます。今ログインしますか?"},
    [S_ASK_OK] = {@"로그인", @"Sign in", @"ログイン"},
    [S_ASK_LATER] = {@"나중에", @"Later", @"あとで"},
    [S_FAIL] = {@"로그인하지 못했어요: ", @"Could not sign in: ", @"ログインできませんでした: "},
    [S_NO_PHONE] = {@"보낼 폰이 없어요.", @"There is no phone to send her to.", @"送れるスマホがありません。"},
};
static NSString *T(int which)
{
    NSString *l = [AimonNet language];
    return kText[which][[l isEqualToString:@"ko"] ? 0 : [l isEqualToString:@"ja"] ? 2 : 1];
}

static uint32_t Tick(void) { return (uint32_t)([[NSProcessInfo processInfo] systemUptime] * 1000.0); }

static BOOL InUse(void)
{
    return CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateCombinedSessionState, kCGAnyInputEventType) < 60;
}

static NSString *Hex(const unsigned char *d, int n)
{
    NSMutableString *s = [NSMutableString string];
    for (int i = 0; i < n; ++i) [s appendFormat:@"%02x", d[i]];
    return s;
}

// ---------------------------------------------------------------------------

@interface AppDelegate : NSObject <NSApplicationDelegate, NSMenuDelegate> {
    AimonPet *_pet;
    NSStatusItem *_item;
    NSMenu *_menu;
    NSMenuItem *_statusLine, *_summonItem, *_sendItem, *_signInItem;
    MpState _mp;
    dispatch_queue_t _net;
    NSTimer *_frameTimer, *_secTimer, *_hitTimer;
    NSInteger _generation;          // bumps when the identity changes: stale answers and the old long poll end
    BOOL _loggingIn, _loadingForm, _wasIdle;
    NSString *_wantForm;
    NSTimeInterval _lastForm;
    uint32_t _lastWake, _lastWaitOk;
    double _shownMs;
}
@end

@implementation AppDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)n
{
    (void)n;
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    _net = dispatch_queue_create("aimon.net", DISPATCH_QUEUE_SERIAL);
    _pet = [AimonPet new];
    AppDelegate *me = self;
    _pet.onMenuRequest = ^(NSEvent *e, NSView *v) { [NSMenu popUpContextMenu:me->_menu withEvent:e forView:v]; };

    _menu = [NSMenu new];
    _menu.delegate = self;
    _menu.autoenablesItems = NO;
    _statusLine = [_menu addItemWithTitle:@"" action:nil keyEquivalent:@""];
    _statusLine.enabled = NO;
    [_menu addItem:[NSMenuItem separatorItem]];
    _summonItem = [self itemWithTitle:T(S_SUMMON) action:@selector(summon:)];
    _sendItem = [self itemWithTitle:T(S_SEND) action:@selector(sendToPhone:)];
    [self itemWithTitle:T(S_MENU) action:@selector(openMenu:)];
    _signInItem = [self itemWithTitle:T(S_SIGNIN) action:@selector(signIn:)];
    [_menu addItem:[NSMenuItem separatorItem]];
    [self itemWithTitle:T(S_QUIT) action:@selector(quit:)];

    _item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
    NSImage *icon = [[NSApp applicationIconImage] copy];
    icon.size = NSMakeSize(18, 18);
    _item.button.image = icon;
    _item.button.toolTip = @"Aimon";
    _item.menu = _menu;

    _frameTimer = [NSTimer timerWithTimeInterval:1.0 / 60 repeats:YES block:^(NSTimer *t) { (void)t; [me->_pet tick:Tick()]; }];
    _secTimer = [NSTimer timerWithTimeInterval:1.0 repeats:YES block:^(NSTimer *t) { (void)t; [me second]; }];
    _hitTimer = [NSTimer timerWithTimeInterval:1.0 / 30 repeats:YES block:^(NSTimer *t) { (void)t; [me->_pet updateHitTest]; }];
    for (NSTimer *t in @[_frameTimer, _secTimer, _hitTimer]) [[NSRunLoop mainRunLoop] addTimer:t forMode:NSRunLoopCommonModes];

    NSNotificationCenter *wc = [[NSWorkspace sharedWorkspace] notificationCenter];
    [wc addObserver:self selector:@selector(willSleep:) name:NSWorkspaceWillSleepNotification object:nil];
    [wc addObserver:self selector:@selector(didWake:) name:NSWorkspaceDidWakeNotification object:nil];
    [wc addObserver:self selector:@selector(screensSleep:) name:NSWorkspaceScreensDidSleepNotification object:nil];
    [wc addObserver:self selector:@selector(didWake:) name:NSWorkspaceScreensDidWakeNotification object:nil];
    NSDistributedNotificationCenter *dc = [NSDistributedNotificationCenter defaultCenter];
    [dc addObserver:self selector:@selector(screensSleep:) name:@"com.apple.screenIsLocked" object:nil];
    [dc addObserver:self selector:@selector(didWake:) name:@"com.apple.screenIsUnlocked" object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(screenChanged:)
                                                 name:NSApplicationDidChangeScreenParametersNotification object:nil];

    if ([AimonNet identity]) [self startAccount];
    else [self askSignIn];
}

- (NSMenuItem *)itemWithTitle:(NSString *)title action:(SEL)a
{
    NSMenuItem *i = [_menu addItemWithTitle:title action:a keyEquivalent:@""];
    i.target = self;
    return i;
}

- (void)screenChanged:(NSNotification *)n { (void)n; [_pet screenChanged]; [_pet recall]; }

// ---------------------------------------------------------------------------
// the menu

- (void)menuNeedsUpdate:(NSMenu *)menu
{
    (void)menu;
    BOOL signed_in = [AimonNet identity] != nil;
    NSString *st = !signed_in ? T(S_ST_OUT) : (_mp.owner && _mp.parked) ? T(S_ST_PARKED) : (_mp.owner && _pet.visible) ? T(S_ST_HERE) :
                   (_wantForm && !_pet.hasPack) ? T(S_ST_LOAD) : T(S_ST_ELSE);
    _statusLine.title = st;
    _summonItem.enabled = signed_in;
    _sendItem.enabled = signed_in && _mp.owner && !_mp.hidden && !_mp.parked;
    _signInItem.hidden = signed_in;
    _signInItem.enabled = !_loggingIn;
}

- (void)quit:(id)s
{
    (void)s;
    [self park];
    [NSApp terminate:nil];
}

- (void)openMenu:(id)s
{
    (void)s;
    dispatch_async(_net, ^{
        NSURL *u = [AimonNet webPageURL];   // a link that opens the page signed in; the plain page without it
        dispatch_async(dispatch_get_main_queue(), ^{ [[NSWorkspace sharedWorkspace] openURL:u]; });
    });
}

- (void)signIn:(id)s { (void)s; [self startLogin]; }

- (void)askSignIn
{
    [NSApp activateIgnoringOtherApps:YES];
    NSAlert *a = [NSAlert new];
    a.messageText = T(S_ASK_TITLE);
    a.informativeText = T(S_ASK_TEXT);
    [a addButtonWithTitle:T(S_ASK_OK)];
    [a addButtonWithTitle:T(S_ASK_LATER)];
    if ([a runModal] == NSAlertFirstButtonReturn) [self startLogin];
}

- (void)startLogin
{
    if (_loggingIn) return;
    _loggingIn = YES;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSString *why = nil;
        BOOL ok = [AimonNet loginBlocking:&why];
        dispatch_async(dispatch_get_main_queue(), ^{
            self->_loggingIn = NO;
            if (ok) { [self startAccount]; return; }
            NSAlert *a = [NSAlert new];
            a.messageText = T(S_ASK_TITLE);
            a.informativeText = [T(S_FAIL) stringByAppendingString:why ?: @""];
            [NSApp activateIgnoringOtherApps:YES];
            [a runModal];
        });
    });
}

// ---------------------------------------------------------------------------
// the account: presence, long poll, form

- (void)startAccount
{
    AimonIdentity *id_ = [AimonNet identity];
    if (!id_) return;
    ++_generation;
    mp_init(&_mp, id_.device.UTF8String);
    _shownMs = 0;
    _lastForm = 0;
    _lastWaitOk = Tick();
    [self enqueueGet];
    [self refreshForm];
    [self startWaitThread];
}

- (void)stopAccount { ++_generation; [_pet vanish]; _mp.active = 0; }

- (void)parseDoc:(NSDictionary *)v into:(MpDoc *)d
{
    memset(d, 0, sizeof(*d));
    id o = v[@"owner"];
    if ([o isKindOfClass:[NSString class]] && [o length] && [o length] < MP_OWNER_MAX) { d->has_owner = 1; snprintf(d->owner, sizeof(d->owner), "%s", [o UTF8String]); }
    id f = v[@"from"];
    if ([f isKindOfClass:[NSString class]] && [f length] && [f length] < MP_OWNER_MAX) { d->has_from = 1; snprintf(d->from, sizeof(d->from), "%s", [f UTF8String]); }
    d->clear = [v[@"clear"] boolValue]; d->parked = [v[@"parked"] boolValue]; d->released = [v[@"released"] boolValue];
    d->seq = [v[@"seq"] longLongValue]; d->lease = [v[@"lease"] longLongValue]; d->now = [v[@"now"] longLongValue];
    id st = v[@"state"];
    NSString *text = nil;
    if ([st isKindOfClass:[NSString class]]) text = st;
    else if ([st isKindOfClass:[NSDictionary class]]) {
        NSData *j = [NSJSONSerialization dataWithJSONObject:st options:0 error:nil];
        text = j ? [[NSString alloc] initWithData:j encoding:NSUTF8StringEncoding] : nil;
    }
    if (text.length && text.length < MP_STATE_MAX && [text hasPrefix:@"{"]) { d->has_state = 1; snprintf(d->state, sizeof(d->state), "%s", text.UTF8String); }
}

- (void)run:(MpOut)o doc:(const MpDoc *)d
{
    if (o.act & MP_ARRIVE) [_pet arriveWithState:d && d->has_state ? [NSString stringWithUTF8String:d->state] : nil];
    if (o.act & MP_RESUME) [_pet resume];
    if (o.act & MP_LEAVE) [_pet leave];
    if (o.act & MP_VANISH) [_pet vanish];
    if (o.act & MP_CLAIM) [self enqueueClaim:o.reason ? @(o.reason) : @"input"];
    if (o.act & MP_RELEASE) [self enqueue:@"release" args:@[] kind:MP_KIND_OTHER renew:NO];
    if (o.act & MP_RENEW) [self enqueueRenew];
    if (o.act & MP_GET) [self enqueueGet];
}

// one call on the serial queue; the answer (a presence document) goes to the state machine on the main thread
- (void)enqueue:(NSString *)fn args:(NSArray *)args kind:(int)kind renew:(BOOL)renew
{
    NSInteger gen = _generation;
    uint32_t sent = Tick();
    dispatch_async(_net, ^{
        NSString *why = nil;
        id v = [AimonNet call:fn args:args timeout:20 why:&why];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (gen != self->_generation) return;
            if (renew) mp_renew_done(&self->_mp, v != nil, Tick());
            if (![v isKindOfClass:[NSDictionary class]]) {
                if (why && [why hasPrefix:@"aimon: auth:"]) { [self stopAccount]; [self askSignIn]; }
                return;   // a failed call changes nothing: the fail-closed timer hides her when the lease runs out
            }
            MpDoc d;
            [self parseDoc:v into:&d];
            MpOut o = mp_apply(&self->_mp, &d, kind, sent, Tick(), InUse());
            [self run:o doc:&d];
        });
    });
}

- (void)enqueueGet { [self enqueue:@"presence" args:@[] kind:MP_KIND_OTHER renew:NO]; }

- (void)enqueueClaim:(NSString *)reason { [self enqueue:@"claim" args:@[reason, @""] kind:MP_KIND_CLAIM renew:NO]; }

- (void)enqueueRenew
{
    NSString *state = [_pet saveState] ?: @"";
    long long shown = (long long)_shownMs;
    _shownMs = 0;
    [self enqueue:@"renew" args:@[@(_mp.seq), state, @(shown)] kind:MP_KIND_OTHER renew:YES];
}

- (void)summon:(id)s
{
    (void)s;
    switch (mp_summon(&_mp)) {
    case MP_SUMMON_CLAIM: [self enqueueClaim:@"summon"]; break;
    case MP_SUMMON_HERE: [_pet recall]; break;
    default: [self enqueue:@"summon" args:@[@""] kind:MP_KIND_OTHER renew:NO]; break;
    }
}

- (void)sendToPhone:(id)s
{
    (void)s;
    if (!_mp.owner || _mp.hidden || _mp.parked) return;
    NSString *state = [_pet saveState] ?: @"";
    long long shown = (long long)_shownMs;
    _shownMs = 0;
    [self enqueue:@"send" args:@[@"android", state, @(shown)] kind:MP_KIND_OTHER renew:NO];
}

// park: the Mac is going away (sleep, lock, quit): the call is made now and waited for a moment, so another device takes her
// at once instead of at the lease's end
- (void)park
{
    if (!_mp.active || !mp_park(&_mp, Tick())) return;
    NSString *state = [_pet saveState] ?: @"";
    NSArray *args = @[state, @((long long)_shownMs)];
    _shownMs = 0;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    dispatch_async(_net, ^{ NSString *w = nil; [AimonNet call:@"park" args:args timeout:4 why:&w]; dispatch_semaphore_signal(sem); });
    dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
}

- (void)willSleep:(NSNotification *)n
{
    (void)n;
    [self park];
    if (_mp.parked) { [_pet vanish]; _mp.hidden = 1; }   // asleep she cannot hear another device take her
}

- (void)screensSleep:(NSNotification *)n
{
    (void)n;
    [self park];   // she stays drawn on the dark screen; another device may take her at once
}

- (void)didWake:(NSNotification *)n
{
    (void)n;
    uint32_t now = Tick();
    if (now - _lastWake < 2000) return;
    _lastWake = now;
    MpOut o = mp_wake(&_mp, "resume");
    [self run:o doc:NULL];
    [self enqueueGet];
}

// every second: the state machine's timer, the idle check, exp time
- (void)second
{
    if (!_mp.active) return;
    uint32_t now = Tick();
    MpOut o = mp_timer(&_mp, now);
    [self run:o doc:NULL];
    if (_mp.owner && !_mp.parked && !_mp.hidden && _pet.visible) _shownMs += 1000;
    // parked and drawn on a dark screen, but no word from the account for 35 s: she cannot hear another device take her
    if (_mp.owner && _mp.parked && !_mp.hidden && now - _lastWaitOk > 35000) { [_pet vanish]; _mp.hidden = 1; }
    double idle = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateCombinedSessionState, kCGAnyInputEventType);
    if (idle >= 300) _wasIdle = YES;
    if (idle < 2 && _wasIdle) { _wasIdle = NO; [self run:mp_wake(&_mp, "input") doc:NULL]; }
    else if (idle < 2 && _mp.takeable && now - _lastWake > 3000) { _lastWake = now; [self run:mp_wake(&_mp, "wake") doc:NULL]; }
    if ([NSDate timeIntervalSinceReferenceDate] - _lastForm > 300) [self refreshForm];
}

// the long poll: `wait` answers when the presence or a document of the account changes
- (void)startWaitThread
{
    NSInteger gen = _generation;
    [NSThread detachNewThreadWithBlock:^{
        long long since = 0;
        BOOL hadError = NO;
        while (gen == self->_generation) {
            BOOL boot = since == 0;
            uint32_t sent = Tick();
            NSString *why = nil;
            id v = [AimonNet call:@"wait" args:@[@(since), @(boot ? 0 : 25000)] timeout:boot ? 20 : 35 why:&why];
            if (gen != self->_generation) break;
            if (![v isKindOfClass:[NSDictionary class]]) {
                hadError = YES;
                since = 0;
                [NSThread sleepForTimeInterval:15];
                continue;
            }
            NSDictionary *d = v;
            long long seq = [d[@"seq"] longLongValue];
            id pres = d[@"presence"], docs = d[@"docs"];
            BOOL formChanged = !boot && [docs isKindOfClass:[NSDictionary class]] && docs[@"aimons"] != nil;
            BOOL again = hadError;
            hadError = NO;
            dispatch_async(dispatch_get_main_queue(), ^{
                if (gen != self->_generation) return;
                self->_lastWaitOk = Tick();
                if (!boot && [pres isKindOfClass:[NSDictionary class]]) {
                    MpDoc doc;
                    [self parseDoc:pres into:&doc];
                    MpOut o = mp_apply(&self->_mp, &doc, MP_KIND_OTHER, sent, Tick(), InUse());
                    [self run:o doc:&doc];
                } else if (again) [self enqueueGet];
                if (formChanged) [self refreshForm];
            });
            since = seq > 0 ? seq : (boot ? 1 : since);
        }
    }];
}

// ---------------------------------------------------------------------------
// the active Aimon's form and its pack (docs/SPECIES.md 8; the phone's AimonPacks.java)

static NSString *CacheDir(void)
{
    NSString *base = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
    NSString *dir = [[base stringByAppendingPathComponent:@"Aimon"] stringByAppendingPathComponent:@"packs"];
    [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    return dir;
}

static NSData *Release(NSString *name, NSUInteger max, NSString **why)
{
    NSArray *bases = @[@"https://github.com/kiiwoom8/aimon-releases/releases/latest/download/",
                       @"https://github.com/kiiwoom8/aimon/releases/latest/download/"];
    for (NSString *b in bases) {
        NSData *d = [AimonNet download:[b stringByAppendingString:name] max:max timeout:120 why:why];
        if (d) return d;
    }
    return nil;
}

// a release file verified against its sha256 (cached on disk; a cached copy with the right hash is not downloaded again)
static NSData *Verified(NSString *name, NSString *sha, NSUInteger max, NSString **why)
{
    NSString *path = [CacheDir() stringByAppendingPathComponent:name];
    NSData *have = [NSData dataWithContentsOfFile:path];
    unsigned char h[CC_SHA256_DIGEST_LENGTH];
    if (have) {
        CC_SHA256(have.bytes, (CC_LONG)have.length, h);
        if ([[Hex(h, CC_SHA256_DIGEST_LENGTH) lowercaseString] isEqualToString:sha.lowercaseString]) return have;
    }
    NSData *d = Release(name, max, why);
    if (!d) return nil;
    CC_SHA256(d.bytes, (CC_LONG)d.length, h);
    if (![[Hex(h, CC_SHA256_DIGEST_LENGTH) lowercaseString] isEqualToString:sha.lowercaseString]) { if (why) *why = [name stringByAppendingString:@" sha256 mismatch"]; return nil; }
    [d writeToFile:path atomically:YES];
    return d;
}

- (void)refreshForm
{
    if (_loadingForm || !_mp.active) return;
    _loadingForm = YES;
    _lastForm = [NSDate timeIntervalSinceReferenceDate];
    NSInteger gen = _generation;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSString *why = nil;
        NSData *packData = nil, *clipsData = nil;
        NSString *form = nil;
        id who = [AimonNet call:@"whoami" args:@[] timeout:20 why:&why];
        NSDictionary *aimon = [who isKindOfClass:[NSDictionary class]] ? who[@"aimon"] : nil;
        NSString *want = [aimon[@"form"] isKindOfClass:[NSString class]] ? aimon[@"form"] : @"nyamo";
        NSString *line = [aimon[@"line"] isKindOfClass:[NSString class]] ? aimon[@"line"] : @"nyamo";
        __block BOOL same = NO;
        dispatch_sync(dispatch_get_main_queue(), ^{ same = [self->_pet.form isEqualToString:want] || [self->_wantForm isEqualToString:want]; });
        if (who && !same) {
            NSData *manData = Release(@"packs.json", 2u << 20, &why);
            id man = manData ? [NSJSONSerialization JSONObjectWithData:manData options:0 error:nil] : nil;
            if ([man isKindOfClass:[NSDictionary class]]) {
                NSArray *keys = [man allKeys];
                NSInteger n = keys.count;
                MpPack *packs = (MpPack *)calloc((size_t)n + 1, sizeof(MpPack));
                for (NSInteger i = 0; i < n; ++i) {
                    NSDictionary *e = man[keys[(NSUInteger)i]];
                    if (![e isKindOfClass:[NSDictionary class]]) e = @{};
                    packs[i].form = [keys[(NSUInteger)i] UTF8String];
                    packs[i].line = [e[@"line"] isKindOfClass:[NSString class]] ? [e[@"line"] UTF8String] : "";
                    packs[i].stage = [e[@"stage"] respondsToSelector:@selector(intValue)] ? [e[@"stage"] intValue] : 2;
                }
                int at = mp_pick_pack(packs, (int)n, want.UTF8String, line.UTF8String);
                if (at < 0) at = mp_pick_pack(packs, (int)n, "nyamo", "nyamo");   // no pack of hers: the first form
                if (at >= 0) {
                    NSString *f = keys[(NSUInteger)at];
                    NSDictionary *e = [man[f] isKindOfClass:[NSDictionary class]] ? man[f] : @{};
                    NSString *z = [e[@"z"] isKindOfClass:[NSString class]] ? e[@"z"] : @"", *c = [e[@"clips"] isKindOfClass:[NSString class]] ? e[@"clips"] : @"";
                    if (z.length && c.length) {
                        packData = Verified([f stringByAppendingString:@"-z.vtm"], z, 96u << 20, &why);
                        clipsData = Verified([f stringByAppendingString:@".clips"], c, 1u << 20, &why);
                        form = f;
                    }
                }
                free(packs);
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            self->_loadingForm = NO;
            if (gen != self->_generation) return;
            if (packData && clipsData && form) {
                if ([self->_pet setPack:packData clips:clipsData form:form]) self->_wantForm = want;
            } else if (!who || (!same && !packData)) {
                self->_lastForm = [NSDate timeIntervalSinceReferenceDate] - 240;   // tried again in a minute
            }
        });
    });
}

@end

int main(int argc, const char *argv[])
{
    (void)argc; (void)argv;
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        AppDelegate *d = [AppDelegate new];
        app.delegate = d;
        [app run];
    }
    return 0;
}
