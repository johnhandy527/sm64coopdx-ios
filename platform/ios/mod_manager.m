#import <UIKit/UIKit.h>
#import <WebKit/WebKit.h>

#include "pc/platform.h"
#include "mod_package.h"
#include "lua.h"
#include "lauxlib.h"

static NSString *const catalogURL = @"https://mods.sm64coopdx.com/mods/";
static NSString *const searchURL = @"https://mods.sm64coopdx.com/search/?type=resource";
typedef void (*ModInstalledCallback)(void);

static BOOL is_catalog_url(NSURL *url) {
    return [url.scheme.lowercaseString isEqualToString:@"https"] &&
           [url.host.lowercaseString isEqualToString:@"mods.sm64coopdx.com"] &&
           (!url.port || url.port.integerValue == 443) && !url.user && !url.password;
}

static BOOL is_mod_filename(NSString *name) {
    NSString *extension = name.pathExtension.lowercaseString;
    return [extension isEqualToString:@"lua"] || [extension isEqualToString:@"zip"];
}

static NSString *install_name(NSString *filename) {
    NSString *stem = filename.stringByDeletingPathExtension;
    NSCharacterSet *allowed = [NSCharacterSet characterSetWithCharactersInString:
                               @"abcdefghijklmnopqrstuvwxyz0123456789_-"];
    NSArray *parts = [stem.lowercaseString componentsSeparatedByCharactersInSet:allowed.invertedSet];
    NSMutableArray *words = [NSMutableArray array];
    for (NSString *part in parts) {
        if (part.length) { [words addObject:part]; }
    }
    NSString *name = [words componentsJoinedByString:@"-"];
    if (!name.length) { return nil; }
    return [@"site-" stringByAppendingString:[name substringToIndex:MIN(name.length, 100)]];
}

static BOOL valid_main_script(NSURL *url) {
    NSNumber *size = nil;
    if (![url getResourceValue:&size forKey:NSURLFileSizeKey error:nil] ||
        size.unsignedLongLongValue == 0 || size.unsignedLongLongValue > 16 * 1024 * 1024) {
        return NO;
    }

    // Check Lua source syntax in a separate state without loading libraries or running it.
    lua_State *lua = luaL_newstate();
    if (!lua) { return NO; }
    BOOL valid = luaL_loadfilex(lua, url.fileSystemRepresentation, "t") == LUA_OK;
    lua_close(lua);
    return valid;
}

@interface SM64ModManager : UIViewController <WKNavigationDelegate, WKUIDelegate, WKDownloadDelegate>
@property(nonatomic, strong) WKWebView *webView;
@property(nonatomic, strong) UILabel *status;
@property(nonatomic, strong) UIBarButtonItem *doneButton;
@property(nonatomic, strong) WKDownload *download;
@property(nonatomic, strong) NSTimer *progressTimer;
@property(nonatomic, strong) NSURL *directory;
@property(nonatomic, strong) NSURL *staging;
@property(nonatomic, strong) NSURL *downloadFile;
@property(nonatomic, copy) NSString *filename;
@property(nonatomic, assign) BOOL installed;
@property(nonatomic, assign) BOOL busy;
@property(nonatomic, assign) ModInstalledCallback onInstalled;
@end

static SM64ModManager *sManager;

@implementation SM64ModManager

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Mod Manager";
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.doneButton = [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                                                                   target:self action:@selector(close)];
    self.navigationItem.rightBarButtonItems = @[
        self.doneButton,
        [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemSearch
                                                     target:self action:@selector(search)]
    ];
    self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc] initWithTitle:@"Back"
        style:UIBarButtonItemStylePlain target:self action:@selector(back)];

    self.webView = [[WKWebView alloc] initWithFrame:CGRectZero configuration:[[WKWebViewConfiguration alloc] init]];
    self.webView.navigationDelegate = self;
    self.webView.UIDelegate = self;
    self.webView.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:self.webView];

    self.status = [[UILabel alloc] init];
    self.status.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    self.status.numberOfLines = 0;
    self.status.textAlignment = NSTextAlignmentCenter;
    self.status.translatesAutoresizingMaskIntoConstraints = NO;
    self.status.text = @"Choose Download on a mod page to install a Lua or ZIP mod.";
    [self.view addSubview:self.status];

    UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [self.webView.topAnchor constraintEqualToAnchor:safe.topAnchor],
        [self.webView.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
        [self.webView.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
        [self.webView.bottomAnchor constraintEqualToAnchor:self.status.topAnchor constant:-6],
        [self.status.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:8],
        [self.status.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-8],
        [self.status.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-6]
    ]];
    [self openPage:catalogURL];
}

- (void)openPage:(NSString *)address {
    [self.webView loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:address]]];
}

- (void)search {
    [self openPage:searchURL];
}

- (void)back {
    if (self.webView.canGoBack) {
        [self.webView goBack];
    } else {
        [self openPage:catalogURL];
    }
}

- (void)close {
    if (self.busy && !self.download) { return; }
    self.doneButton.enabled = NO;
    [self.webView stopLoading];
    if (self.download) { [self cancelDownload:@"Download canceled."]; }
    [self dismissViewControllerAnimated:YES completion:^{
        if (self.installed && self.onInstalled) { self.onInstalled(); }
        sManager = nil;
    }];
}

- (WKWebView *)webView:(WKWebView *)webView createWebViewWithConfiguration:(WKWebViewConfiguration *)configuration
   forNavigationAction:(WKNavigationAction *)action windowFeatures:(WKWindowFeatures *)features {
    if (!action.targetFrame && is_catalog_url(action.request.URL)) { [webView loadRequest:action.request]; }
    return nil;
}

- (void)webView:(WKWebView *)webView decidePolicyForNavigationAction:(WKNavigationAction *)action
decisionHandler:(void (^)(WKNavigationActionPolicy))decisionHandler {
    if (!is_catalog_url(action.request.URL)) {
        if (!action.targetFrame || action.targetFrame.isMainFrame) {
            self.status.text = @"This manager supports downloads hosted on Coop DX Mods.";
        }
        decisionHandler(WKNavigationActionPolicyCancel);
    } else if (action.shouldPerformDownload || is_mod_filename(action.request.URL.lastPathComponent)) {
        decisionHandler(WKNavigationActionPolicyDownload);
    } else if (!action.targetFrame) {
        // Catalog Download buttons open another tab on desktop.
        decisionHandler(WKNavigationActionPolicyCancel);
        [webView loadRequest:action.request];
    } else {
        decisionHandler(WKNavigationActionPolicyAllow);
    }
}

- (void)webView:(WKWebView *)webView decidePolicyForNavigationResponse:(WKNavigationResponse *)navigation
decisionHandler:(void (^)(WKNavigationResponsePolicy))decisionHandler {
    NSHTTPURLResponse *response = (NSHTTPURLResponse *)navigation.response;
    if (!is_catalog_url(response.URL)) {
        decisionHandler(WKNavigationResponsePolicyCancel);
        return;
    }

    NSString *disposition = [response valueForHTTPHeaderField:@"Content-Disposition"];
    if (navigation.isForMainFrame && response.statusCode >= 200 && response.statusCode < 300 &&
        (is_mod_filename(response.suggestedFilename) || [disposition.lowercaseString hasPrefix:@"attachment"] ||
         !navigation.canShowMIMEType)) {
        decisionHandler(WKNavigationResponsePolicyDownload);
    } else {
        decisionHandler(WKNavigationResponsePolicyAllow);
    }
}

- (void)webView:(WKWebView *)webView navigationAction:(WKNavigationAction *)action didBecomeDownload:(WKDownload *)download {
    [self acceptDownload:download];
}

- (void)webView:(WKWebView *)webView navigationResponse:(WKNavigationResponse *)response didBecomeDownload:(WKDownload *)download {
    [self acceptDownload:download];
}

- (void)acceptDownload:(WKDownload *)download {
    if (self.busy || !is_catalog_url(download.originalRequest.URL)) {
        [download cancel:nil];
        if (!self.busy) { self.status.text = @"This download is not hosted on Coop DX Mods."; }
        return;
    }
    self.busy = YES;
    self.download = download;
    self.download.delegate = self;
    self.status.text = @"Preparing download…";
}

- (void)download:(WKDownload *)download willPerformHTTPRedirection:(NSHTTPURLResponse *)response
      newRequest:(NSURLRequest *)request decisionHandler:(void (^)(WKDownloadRedirectPolicy))decisionHandler {
    BOOL allowed = is_catalog_url(request.URL);
    if (!allowed) { self.status.text = @"This download redirects outside Coop DX Mods."; }
    decisionHandler(allowed ? WKDownloadRedirectPolicyAllow : WKDownloadRedirectPolicyCancel);
    if (!allowed && self.download == download) { [self cleanup]; }
}

- (void)download:(WKDownload *)download decideDestinationUsingResponse:(NSURLResponse *)response
suggestedFilename:(NSString *)suggestedFilename completionHandler:(void (^)(NSURL *))completionHandler {
    if (self.download != download) { completionHandler(nil); return; }

    NSString *filename = suggestedFilename.lastPathComponent;
    NSHTTPURLResponse *http = (NSHTTPURLResponse *)response;
    if (!is_catalog_url(response.URL) || http.statusCode < 200 || http.statusCode >= 300 ||
        !is_mod_filename(filename) || !install_name(filename) ||
        [response.MIMEType.lowercaseString isEqualToString:@"text/html"]) {
        [self rejectDownload:@"Choose a hosted .lua file or a .zip containing a Lua mod." completion:completionHandler];
        return;
    }
    if (response.expectedContentLength > IOS_MOD_MAX_DOWNLOAD) {
        [self rejectDownload:@"That download exceeds the 64 MB limit." completion:completionHandler];
        return;
    }

    NSURL *temporary = [NSURL fileURLWithPath:NSTemporaryDirectory() isDirectory:YES];
    self.staging = [temporary URLByAppendingPathComponent:NSUUID.UUID.UUIDString isDirectory:YES];
    if (![[NSFileManager defaultManager] createDirectoryAtURL:self.staging
        withIntermediateDirectories:NO attributes:nil error:nil]) {
        [self rejectDownload:@"Couldn't prepare the download folder." completion:completionHandler];
        return;
    }

    self.filename = filename;
    self.downloadFile = [self.staging URLByAppendingPathComponent:@"download"];
    self.progressTimer = [NSTimer timerWithTimeInterval:0.2 target:self
        selector:@selector(updateProgress) userInfo:nil repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:self.progressTimer forMode:NSRunLoopCommonModes];
    self.status.text = @"Downloading…";
    completionHandler(self.downloadFile);
}

- (void)rejectDownload:(NSString *)message completion:(void (^)(NSURL *))completion {
    [self cleanup];
    self.status.text = message;
    completion(nil);
}

- (void)updateProgress {
    NSProgress *progress = self.download.progress;
    if (progress.completedUnitCount > IOS_MOD_MAX_DOWNLOAD || progress.totalUnitCount > IOS_MOD_MAX_DOWNLOAD) {
        [self cancelDownload:@"That download exceeds the 64 MB limit."];
    } else if (progress.totalUnitCount > 0) {
        self.status.text = [NSString stringWithFormat:@"Downloading… %.0f%%", progress.fractionCompleted * 100];
    }
}

- (void)cancelDownload:(NSString *)message {
    [self.progressTimer invalidate];
    self.progressTimer = nil;
    WKDownload *download = self.download;
    self.download = nil;
    [download cancel:^(NSData *resumeData) { [self cleanup]; }];
    self.status.text = message;
}

- (void)cleanup {
    [self.progressTimer invalidate];
    self.progressTimer = nil;
    self.download = nil;
    if (self.staging) {
        [[NSFileManager defaultManager] removeItemAtURL:self.staging error:nil];
    }
    self.staging = nil;
    self.downloadFile = nil;
    self.filename = nil;
    self.doneButton.enabled = YES;
    self.busy = NO;
}

- (void)download:(WKDownload *)download didFailWithError:(NSError *)error resumeData:(NSData *)resumeData {
    if (self.download != download) { return; }
    [self cleanup];
    self.status.text = @"Download failed. Try again from the mod page.";
}

- (void)downloadDidFinish:(WKDownload *)download {
    if (self.download != download) { return; }
    [self.progressTimer invalidate];
    self.progressTimer = nil;
    self.download = nil;
    self.doneButton.enabled = NO;
    self.status.text = @"Installing…";

    NSURL *archive = self.downloadFile;
    NSURL *payload = [self.staging URLByAppendingPathComponent:@"mod" isDirectory:YES];
    NSURL *destination = [self.directory URLByAppendingPathComponent:install_name(self.filename) isDirectory:YES];
    BOOL isZip = [self.filename.pathExtension.lowercaseString isEqualToString:@"zip"];

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSFileManager *files = [[NSFileManager alloc] init];
        NSString *message;
        NSNumber *size = nil;
        if (![archive getResourceValue:&size forKey:NSURLFileSizeKey error:nil] ||
            size.unsignedLongLongValue == 0 || size.unsignedLongLongValue > IOS_MOD_MAX_DOWNLOAD) {
            message = @"The downloaded file is empty or exceeds 64 MB.";
        } else if ([files fileExistsAtPath:destination.path]) {
            message = @"A mod with this filename is already installed.";
        } else if (![files createDirectoryAtURL:payload withIntermediateDirectories:NO attributes:nil error:nil]) {
            message = @"Couldn't prepare the mod folder.";
        } else {
            NSURL *mainScript = [payload URLByAppendingPathComponent:@"main.lua"];
            BOOL extracted = isZip ? ios_mod_extract_zip(archive.fileSystemRepresentation, payload.fileSystemRepresentation)
                                   : [files moveItemAtURL:archive toURL:mainScript error:nil];
            if (!extracted || !valid_main_script(mainScript)) {
                message = @"Couldn't install this file. Use a Lua mod or a ZIP containing one Lua mod.";
            } else if (![files createDirectoryAtURL:self.directory withIntermediateDirectories:YES attributes:nil error:nil] ||
                       ![files moveItemAtURL:payload toURL:destination error:nil]) {
                message = @"Couldn't save the mod to the Mods folder.";
            } else {
                message = nil;
            }
        }

        dispatch_async(dispatch_get_main_queue(), ^{
            [self cleanup];
            if (!message) { self.installed = YES; }
            self.status.text = message ?: @"Installed. Tap Done, then enable it in the Mods list.";
        });
    });
}

- (void)webView:(WKWebView *)webView didFailProvisionalNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    if (!self.busy && error.code != NSURLErrorCancelled && error.code != 102) {
        self.status.text = @"Couldn't load Coop DX Mods. Check your connection and try Search again.";
    }
}
@end

void platform_ios_open_mod_manager(const char *directory, void (*onInstalled)(void)) {
    if (sManager || !directory) { return; }
    UIWindow *window = UIApplication.sharedApplication.keyWindow;
    UIViewController *root = window.rootViewController;
    if (!root || root.presentedViewController) { return; }

    sManager = [[SM64ModManager alloc] init];
    sManager.directory = [NSURL fileURLWithPath:[NSString stringWithUTF8String:directory] isDirectory:YES];
    sManager.onInstalled = onInstalled;
    UINavigationController *navigation = [[UINavigationController alloc] initWithRootViewController:sManager];
    navigation.modalPresentationStyle = UIModalPresentationFullScreen;
    [root presentViewController:navigation animated:YES completion:nil];
}

bool platform_ios_mod_manager_active(void) {
    return sManager != nil;
}
