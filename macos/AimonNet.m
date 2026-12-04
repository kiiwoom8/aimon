// AimonNet.m - see AimonNet.h. Network and files only; no UI except opening the browser.
#import "AimonNet.h"
#import <AppKit/AppKit.h>

NSString *const kAimonAPI = @"https://aimon-132-145-120-208.sslip.io/api";
NSString *const kAimonWebPage = @"https://aimon-132-145-120-208.sslip.io/";

@implementation AimonIdentity
@end

// Apps Script answers a POST with a redirect to its result, which must be fetched with GET (no body); only https.
@interface AimonRedirect : NSObject <NSURLSessionTaskDelegate>
@end
@implementation AimonRedirect
- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task willPerformHTTPRedirection:(NSHTTPURLResponse *)response
        newRequest:(NSURLRequest *)request completionHandler:(void (^)(NSURLRequest *))completionHandler
{
    if (![request.URL.scheme isEqualToString:@"https"]) { completionHandler(nil); return; }
    NSMutableURLRequest *get = [NSMutableURLRequest requestWithURL:request.URL];
    get.timeoutInterval = task.originalRequest.timeoutInterval;
    completionHandler(get);
}
@end

static NSURLSession *Session(void)
{
    static NSURLSession *s;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSURLSessionConfiguration *c = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        c.HTTPShouldSetCookies = NO;
        c.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
        c.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
        c.URLCache = nil;
        s = [NSURLSession sessionWithConfiguration:c delegate:[AimonRedirect new] delegateQueue:nil];
    });
    return s;
}

static NSData *Fetch(NSMutableURLRequest *r, NSTimeInterval timeout, NSUInteger max, NSString **why)
{
    __block NSData *out = nil;
    __block NSError *err = nil;
    __block NSInteger code = 0;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    r.timeoutInterval = timeout;
    [r setValue:[NSString stringWithFormat:@"Aimon/%@ (macOS)", [AimonNet appVersion]] forHTTPHeaderField:@"User-Agent"];
    [[Session() dataTaskWithRequest:r completionHandler:^(NSData *d, NSURLResponse *resp, NSError *e) {
        out = d; err = e;
        code = [resp isKindOfClass:[NSHTTPURLResponse class]] ? [(NSHTTPURLResponse *)resp statusCode] : 0;
        dispatch_semaphore_signal(sem);
    }] resume];
    dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
    if (err || !out) { if (why) *why = err ? err.localizedDescription : @"no answer"; return nil; }
    if (code != 200) { if (why) *why = [NSString stringWithFormat:@"HTTP %ld", (long)code]; return nil; }
    if (max && out.length > max) { if (why) *why = @"answer too large"; return nil; }
    return out;
}

@implementation AimonNet

+ (NSString *)language
{
    NSString *l = [[NSLocale preferredLanguages] firstObject] ?: @"en";
    if ([l hasPrefix:@"ko"]) return @"ko";
    if ([l hasPrefix:@"ja"]) return @"ja";
    return @"en";
}

+ (NSString *)appVersion
{
    return [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"1";
}

+ (NSString *)idPath
{
    NSArray *dirs = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
    return [[[dirs firstObject] stringByAppendingPathComponent:@"Aimon"] stringByAppendingPathComponent:@"device"];
}

static BOOL Printable(NSString *s)
{
    if (!s.length) return NO;
    const char *c = s.UTF8String;
    for (; *c; ++c) if ((unsigned char)*c <= ' ' || (unsigned char)*c >= 0x7F || *c == '"' || *c == '\\') return NO;
    return YES;
}

+ (AimonIdentity *)identity
{
    NSString *text = [NSString stringWithContentsOfFile:[self idPath] encoding:NSUTF8StringEncoding error:nil];
    if (!text) return nil;
    NSArray *lines = [text componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]];
    if (lines.count < 3) return nil;
    NSString *key = lines[0], *dev = lines[1], *acct = lines[2], *mail = lines.count > 3 ? lines[3] : @"";
    if (![key hasPrefix:@"ak1."] || key.length > 90 || !Printable(key) || ![dev hasPrefix:@"pc:"] || !Printable(dev) || !Printable(acct)) return nil;
    if (mail.length && (!Printable(mail) || [mail rangeOfString:@"@"].location == NSNotFound)) return nil;
    AimonIdentity *i = [AimonIdentity new];
    i.key = key; i.device = dev; i.account = acct; i.email = mail;
    return i;
}

+ (BOOL)writeIdentityKey:(NSString *)key device:(NSString *)device account:(NSString *)account email:(NSString *)email
{
    NSString *path = [self idPath], *dir = [path stringByDeletingLastPathComponent];
    NSFileManager *fm = [NSFileManager defaultManager];
    [fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions: @0700} error:nil];
    NSString *text = [NSString stringWithFormat:@"%@\n%@\n%@\n%@\n", key, device, account, email ?: @""];
    NSString *tmp = [path stringByAppendingString:@".tmp"];
    if (![fm createFileAtPath:tmp contents:[text dataUsingEncoding:NSUTF8StringEncoding] attributes:@{NSFilePosixPermissions: @0600}]) return NO;
    NSError *e = nil;
    BOOL ok;
    if ([fm fileExistsAtPath:path])
        ok = [fm replaceItemAtURL:[NSURL fileURLWithPath:path] withItemAtURL:[NSURL fileURLWithPath:tmp] backupItemName:nil
                          options:0 resultingItemURL:nil error:&e];
    else
        ok = [fm moveItemAtPath:tmp toPath:path error:&e];
    if (!ok) { [fm removeItemAtPath:tmp error:nil]; return NO; }
    return YES;
}

+ (void)dropIdentity { [[NSFileManager defaultManager] removeItemAtPath:[self idPath] error:nil]; }

+ (id)call:(NSString *)fn args:(NSArray *)args timeout:(NSTimeInterval)timeout why:(NSString **)why
{
    AimonIdentity *me = [self identity];
    NSMutableDictionary *body = [@{@"fn": fn, @"args": args ?: @[], @"l": [self language]} mutableCopy];
    if (me) body[@"t"] = me.key;
    NSData *json = [NSJSONSerialization dataWithJSONObject:body options:0 error:nil];
    NSMutableURLRequest *r = [NSMutableURLRequest requestWithURL:[NSURL URLWithString:kAimonAPI]];
    r.HTTPMethod = @"POST";
    [r setValue:@"text/plain;charset=utf-8" forHTTPHeaderField:@"Content-Type"];
    r.HTTPBody = json;
    NSString *w = nil;
    NSData *data = Fetch(r, timeout, 1 << 20, &w);
    if (!data) { if (why) *why = w; return nil; }
    id obj = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    if (![obj isKindOfClass:[NSDictionary class]]) { if (why) *why = @"unexpected answer"; return nil; }
    if ([obj[@"ok"] boolValue]) return obj[@"v"] ?: [NSNull null];
    NSString *e = [obj[@"error"] isKindOfClass:[NSString class]] ? obj[@"error"] : @"unexpected answer";
    if (why) *why = [@"aimon: " stringByAppendingString:e];
    if ([e hasPrefix:@"auth:"] && me) [self dropIdentity];   // the server no longer knows this Mac: it signs in again
    return nil;
}

+ (NSData *)download:(NSString *)url max:(NSUInteger)max timeout:(NSTimeInterval)timeout why:(NSString **)why
{
    NSURL *u = [NSURL URLWithString:url];
    if (![u.scheme isEqualToString:@"https"]) { if (why) *why = @"not https"; return nil; }
    return Fetch([NSMutableURLRequest requestWithURL:u], timeout, max, why);
}

+ (BOOL)loginBlocking:(NSString **)why
{
    AimonIdentity *have = [self identity];
    NSString *name = [[NSHost currentHost] localizedName] ?: @"Mac";
    NSString *w = nil;
    id start = [self call:@"loginStart" args:@[@"pc", [name stringByAppendingString:@" (Mac)"]] timeout:30 why:&w];
    NSString *nonce = [start isKindOfClass:[NSDictionary class]] ? start[@"nonce"] : nil, *url = [start isKindOfClass:[NSDictionary class]] ? start[@"url"] : nil;
    // the VM's login.html once the server has a Google client id (2026-12-05), else the Apps Script page
    BOOL page = [url isKindOfClass:[NSString class]] && ([url hasPrefix:[kAimonWebPage stringByAppendingString:@"login.html?"]] ||
                                                         [url hasPrefix:@"https://script.google.com/"]);
    if (!nonce || !page || !Printable(nonce)) {
        if (why) *why = w ?: @"bad answer";
        return NO;
    }
    dispatch_async(dispatch_get_main_queue(), ^{ [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:url]]; });
    NSDate *begin = [NSDate date];
    while ([[NSDate date] timeIntervalSinceDate:begin] < 15 * 60) {
        NSString *pw = nil;
        id v = [self call:@"loginPoll" args:@[nonce, @20000] timeout:35 why:&pw];
        if (!v) {
            if (pw && [pw hasPrefix:@"aimon:"]) { if (why) *why = pw; return NO; }   // refused: stop; offline: keep waiting
            [NSThread sleepForTimeInterval:3];
            continue;
        }
        if (![v isKindOfClass:[NSDictionary class]]) continue;
        NSDictionary *d = v;
        if ([d[@"pending"] boolValue]) continue;
        NSString *mail = [d[@"email"] isKindOfClass:[NSString class]] ? d[@"email"] : @"";
        if ([d[@"already"] boolValue]) {   // this device's account became the Google account's
            AimonIdentity *cur = have ?: [self identity];
            if (cur && [self writeIdentityKey:cur.key device:cur.device account:cur.account email:mail]) return YES;
            if (why) *why = @"bad answer";
            return NO;
        }
        NSString *key = d[@"key"], *dev = d[@"device"], *acct = d[@"account"];
        if ([key hasPrefix:@"ak1."] && [dev hasPrefix:@"pc:"] && Printable(key) && Printable(dev) && Printable(acct) &&
            [self writeIdentityKey:key device:dev account:acct email:mail]) return YES;
        if (why) *why = @"bad answer";
        return NO;
    }
    if (why) *why = @"the sign-in was not finished in 15 minutes";
    return NO;
}

+ (NSURL *)webPageURL
{
    NSString *w = nil;
    id v = [self call:@"webCode" args:@[] timeout:20 why:&w];
    NSString *link = [v isKindOfClass:[NSDictionary class]] ? v[@"web"] : nil;
    if ([link hasPrefix:kAimonWebPage]) return [NSURL URLWithString:link];
    return [NSURL URLWithString:kAimonWebPage];
}
@end
