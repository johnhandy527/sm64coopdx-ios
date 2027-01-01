#ifdef TARGET_IOS

#import <Foundation/Foundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform_http.h"

static void ios_http_set_error(char *error, size_t errorSize, NSString *message) {
    if (error != NULL && errorSize > 0) {
        const char *text = message != nil ? [message UTF8String] : "Network request failed";
        snprintf(error, errorSize, "%s", text != NULL ? text : "Network request failed");
    }
}

static bool ios_http_url_is_valid(NSURL *url) {
    NSString *scheme = [url scheme];
    return url != nil && scheme != nil && [scheme caseInsensitiveCompare:@"https"] == NSOrderedSame;
}

static bool ios_http_response_is_valid(NSURLResponse *response, NSError **error) {
    if (![response isKindOfClass:[NSHTTPURLResponse class]]) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:@"SM64CoopDXHTTP" code:1
                                     userInfo:@{NSLocalizedDescriptionKey: @"Invalid HTTP response"}];
        }
        return false;
    }
    NSHTTPURLResponse *httpResponse = (NSHTTPURLResponse *)response;
    if (!ios_http_url_is_valid([response URL])) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:@"SM64CoopDXHTTP" code:2
                                     userInfo:@{NSLocalizedDescriptionKey: @"The download redirected to an insecure URL"}];
        }
        return false;
    }
    NSInteger status = [httpResponse statusCode];
    if (status < 200 || status >= 300) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:@"SM64CoopDXHTTP" code:status
                                     userInfo:@{NSLocalizedDescriptionKey:
                                                [NSString stringWithFormat:@"Website returned HTTP %ld", (long)status]}];
        }
        return false;
    }
    return true;
}

bool platform_http_get(const char *url, char **data, size_t *size, char *error, size_t errorSize) {
    if (error != NULL && errorSize > 0) {
        error[0] = '\0';
    }
    if (data == NULL || size == NULL || url == NULL || url[0] == '\0') {
        ios_http_set_error(error, errorSize, @"Invalid HTTP request");
        return false;
    }
    *data = NULL;
    *size = 0;

    @autoreleasepool {
        NSString *urlString = [NSString stringWithUTF8String:url];
        NSURL *requestURL = urlString != nil ? [NSURL URLWithString:urlString] : nil;
        if (!ios_http_url_is_valid(requestURL)) {
            ios_http_set_error(error, errorSize, @"Only HTTPS URLs are supported");
            return false;
        }

        NSURLSessionConfiguration *configuration = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        configuration.timeoutIntervalForRequest = 45.0;
        configuration.timeoutIntervalForResource = 60.0;
        NSURLSession *session = [NSURLSession sessionWithConfiguration:configuration];
        dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
        __block NSData *responseData = nil;
        __block NSURLResponse *response = nil;
        __block NSError *responseError = nil;

        NSURLSessionDataTask *task = [session dataTaskWithURL:requestURL
                                            completionHandler:^(NSData *data, NSURLResponse *taskResponse, NSError *taskError) {
            responseData = data;
            response = taskResponse;
            responseError = taskError;
            dispatch_semaphore_signal(semaphore);
        }];
        [task resume];

        long waitResult = dispatch_semaphore_wait(semaphore,
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)(60 * NSEC_PER_SEC)));
        if (waitResult != 0) {
            [task cancel];
            [session invalidateAndCancel];
            ios_http_set_error(error, errorSize, @"The website request timed out");
            return false;
        }
        [session finishTasksAndInvalidate];

        if (responseError != nil) {
            ios_http_set_error(error, errorSize, [responseError localizedDescription]);
            return false;
        }
        NSError *validationError = nil;
        if (!ios_http_response_is_valid(response, &validationError)) {
            ios_http_set_error(error, errorSize, [validationError localizedDescription]);
            return false;
        }
        if (responseData == nil) {
            responseData = [NSData data];
        }
        if ([responseData length] > (16U * 1024U * 1024U)) {
            ios_http_set_error(error, errorSize, @"The website response was too large");
            return false;
        }

        char *buffer = (char *)malloc([responseData length] + 1);
        if (buffer == NULL) {
            ios_http_set_error(error, errorSize, @"Out of memory");
            return false;
        }
        if ([responseData length] > 0) {
            memcpy(buffer, [responseData bytes], [responseData length]);
        }
        buffer[[responseData length]] = '\0';
        *data = buffer;
        *size = [responseData length];
        return true;
    }
}

@interface SM64HTTPDownloadDelegate : NSObject <NSURLSessionDownloadDelegate> {
@public
    PlatformHttpProgressCallback _progressCallback;
    void *_progressUserdata;
    NSString *_destinationPath;
    dispatch_semaphore_t _semaphore;
    NSError *_error;
    BOOL _saved;
}
- (id)initWithDestination:(NSString *)destinationPath
                 callback:(PlatformHttpProgressCallback)callback
                 userdata:(void *)userdata
              semaphore:(dispatch_semaphore_t)semaphore;
@end

@implementation SM64HTTPDownloadDelegate

- (id)initWithDestination:(NSString *)destinationPath
                 callback:(PlatformHttpProgressCallback)callback
                 userdata:(void *)userdata
              semaphore:(dispatch_semaphore_t)semaphore {
    self = [super init];
    if (self != nil) {
        _destinationPath = [destinationPath copy];
        _progressCallback = callback;
        _progressUserdata = userdata;
        _semaphore = semaphore;
    }
    return self;
}

- (void)URLSession:(NSURLSession *)session
              task:(NSURLSessionTask *)task
didReceiveChallenge:(NSURLAuthenticationChallenge *)challenge
 completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))completionHandler {
    (void)session;
    (void)task;
    (void)challenge;
    completionHandler(NSURLSessionAuthChallengePerformDefaultHandling, nil);
}

- (void)URLSession:(NSURLSession *)session
          downloadTask:(NSURLSessionDownloadTask *)downloadTask
         didReceiveResponse:(NSURLResponse *)response
         completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
    (void)session;
    (void)downloadTask;
    NSError *validationError = nil;
    BOOL shouldCancel = NO;
    @synchronized (self) {
        if (!ios_http_response_is_valid(response, &validationError)) {
            _error = validationError;
            shouldCancel = YES;
        }
    }
    completionHandler(shouldCancel ? NSURLSessionResponseCancel : NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession *)session
          downloadTask:(NSURLSessionDownloadTask *)downloadTask
            didWriteData:(int64_t)bytesWritten
       totalBytesWritten:(int64_t)totalBytesWritten
       totalBytesExpectedToWrite:(int64_t)totalBytesExpectedToWrite {
    (void)session;
    (void)downloadTask;
    (void)bytesWritten;
    @synchronized (self) {
        if (_progressCallback != NULL && _error == nil) {
            _progressCallback(_progressUserdata,
                              totalBytesWritten > 0 ? (uint64_t)totalBytesWritten : 0,
                              totalBytesExpectedToWrite > 0 ? (uint64_t)totalBytesExpectedToWrite : 0);
        }
    }
}

- (void)URLSession:(NSURLSession *)session
          downloadTask:(NSURLSessionDownloadTask *)downloadTask
 didFinishDownloadingToURL:(NSURL *)location {
    (void)session;
    (void)downloadTask;
    @synchronized (self) {
        if (_error != nil || _destinationPath == nil) {
            return;
        }

        NSURL *destination = [NSURL fileURLWithPath:_destinationPath];
        NSFileManager *manager = [NSFileManager defaultManager];
        NSError *moveError = nil;
        if ([manager fileExistsAtPath:_destinationPath]) {
            [manager removeItemAtURL:destination error:NULL];
        }
        if (![manager moveItemAtURL:location toURL:destination error:&moveError]) {
            if (![manager copyItemAtURL:location toURL:destination error:&moveError]) {
                _error = moveError;
                return;
            }
        }
        _saved = YES;
    }
}

- (void)URLSession:(NSURLSession *)session
              task:(NSURLSessionTask *)task
didCompleteWithError:(NSError *)error {
    (void)session;
    (void)task;
    @synchronized (self) {
        if (error != nil && _error == nil) {
            _error = error;
        }
        if (!_saved && _error == nil) {
            _error = [NSError errorWithDomain:@"SM64CoopDXHTTP" code:3
                                     userInfo:@{NSLocalizedDescriptionKey: @"The download did not complete"}];
        }
        dispatch_semaphore_signal(_semaphore);
    }
}

@end

bool platform_http_download(const char *url, const char *path, PlatformHttpProgressCallback callback,
                            void *userdata, char *error, size_t errorSize) {
    if (error != NULL && errorSize > 0) {
        error[0] = '\0';
    }
    if (url == NULL || path == NULL || url[0] == '\0' || path[0] == '\0') {
        ios_http_set_error(error, errorSize, @"Invalid download request");
        return false;
    }

    @autoreleasepool {
        NSString *urlString = [NSString stringWithUTF8String:url];
        NSString *destinationPath = [NSString stringWithUTF8String:path];
        NSURL *requestURL = urlString != nil ? [NSURL URLWithString:urlString] : nil;
        if (!ios_http_url_is_valid(requestURL) || destinationPath == nil) {
            ios_http_set_error(error, errorSize, @"Only HTTPS URLs are supported");
            return false;
        }

        dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
        SM64HTTPDownloadDelegate *delegate = [[SM64HTTPDownloadDelegate alloc]
            initWithDestination:destinationPath callback:callback userdata:userdata semaphore:semaphore];
        NSURLSessionConfiguration *configuration = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        configuration.timeoutIntervalForRequest = 60.0;
        configuration.timeoutIntervalForResource = 360.0;
        NSURLSession *session = [NSURLSession sessionWithConfiguration:configuration
                                                              delegate:delegate
                                                         delegateQueue:nil];
        NSURLSessionDownloadTask *task = [session downloadTaskWithURL:requestURL];
        [task resume];

        long waitResult = dispatch_semaphore_wait(semaphore,
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)(370 * NSEC_PER_SEC)));
        if (waitResult != 0) {
            NSError *timeoutError = [NSError errorWithDomain:@"SM64CoopDXHTTP" code:4
                                                  userInfo:@{NSLocalizedDescriptionKey: @"The download timed out"}];
            @synchronized (delegate) {
                if (delegate->_error == nil) {
                    delegate->_error = timeoutError;
                }
            }
            [task cancel];
            [session invalidateAndCancel];
            remove(path);
            ios_http_set_error(error, errorSize, [timeoutError localizedDescription]);
            return false;
        }
        [session finishTasksAndInvalidate];

        NSError *downloadError = nil;
        BOOL saved = NO;
        @synchronized (delegate) {
            downloadError = delegate->_error;
            saved = delegate->_saved;
        }
        if (downloadError != nil || !saved) {
            NSString *message = downloadError != nil ? [downloadError localizedDescription]
                                                     : @"The download did not complete";
            ios_http_set_error(error, errorSize, message);
            remove(path);
            return false;
        }
        if (callback != NULL) {
            NSDictionary *attributes = [[NSFileManager defaultManager] attributesOfItemAtPath:destinationPath error:NULL];
            uint64_t bytes = [attributes fileSize];
            callback(userdata, bytes, bytes);
        }
        return true;
    }
}

#endif /* TARGET_IOS */
