// AimonNet.h - this Mac's identity on the Aimon server and its calls (the port of aimon_net.c; docs/SERVER.md).
#import <Foundation/Foundation.h>

extern NSString *const kAimonAPI;       // the API (server/Code.js A.API_URL; common.h AIMON_HOST + AIMON_PATH)
extern NSString *const kAimonWebPage;   // the web page (common.h AIMON_WEB_PAGE)

@interface AimonIdentity : NSObject
@property (nonatomic, copy) NSString *key, *device, *account, *email;
@end

@interface AimonNet : NSObject
// the language of the texts: ko, en or ja (the system's first language, else English)
+ (NSString *)language;
+ (NSString *)appVersion;

// ~/Library/Application Support/Aimon/device (four lines like the PC's: key, device id, account, address; mode 0600)
+ (AimonIdentity *)identity;
+ (BOOL)writeIdentityKey:(NSString *)key device:(NSString *)device account:(NSString *)account email:(NSString *)email;
+ (void)dropIdentity;

// One call of the API (blocking, never on the main thread). Returns the answer's `v` (a dictionary, array, string or
// number), or nil with *why. An "auth:" error drops the identity. `key` nil = the stored identity's.
+ (id)call:(NSString *)fn args:(NSArray *)args timeout:(NSTimeInterval)timeout why:(NSString **)why;

// A file on the web (blocking), at most `max` bytes, https only (redirects too); nil with *why.
+ (NSData *)download:(NSString *)url max:(NSUInteger)max timeout:(NSTimeInterval)timeout why:(NSString **)why;

// Google sign-in: loginStart, the sign-in page in the default browser, loginPoll until it is done (15 minutes at most).
// Blocking; YES when the identity was written.
+ (BOOL)loginBlocking:(NSString **)why;

// A link that opens the web page signed in (webCode), or the plain page when that fails.
+ (NSURL *)webPageURL;
@end
