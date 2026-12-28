#import <Foundation/Foundation.h>

#include "platform/http_client.h"

#include <cstdint>
#include <utility>

namespace {

constexpr NSTimeInterval kIdleTimeoutSeconds = 10.0;
// For a slow upload or download that keeps going
constexpr NSTimeInterval kTotalTimeoutSeconds = 60.0;

std::string ToUtf8(NSString* text) {
    const char* const utf8 = text.UTF8String;
    return utf8 != nullptr ? utf8 : "";
}

NSString* ToNSString(const std::string& utf8) {
    return [[NSString alloc] initWithBytes:utf8.data() length:utf8.size() encoding:NSUTF8StringEncoding];
}

bool IsWebUrl(NSURL* url) {
    NSString* const scheme = url.scheme.lowercaseString;
    return url.host.length > 0 && ([scheme isEqualToString:@"https"] || [scheme isEqualToString:@"http"]);
}

} // namespace

@interface ToolscreenHttpExchange : NSObject <NSURLSessionDataDelegate>
@end

@implementation ToolscreenHttpExchange {
  @public
    std::size_t _maxBytes;
    dispatch_semaphore_t _finished;
    platform::HttpResponse _response;
    std::string _error;
    BOOL _answered;
}

- (void)URLSession:(NSURLSession*)session
              dataTask:(NSURLSessionDataTask*)dataTask
    didReceiveResponse:(NSURLResponse*)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
    if ([response isKindOfClass:[NSHTTPURLResponse class]]) {
        NSHTTPURLResponse* const http = (NSHTTPURLResponse*)response;
        _answered = YES;
        _response.statusCode = static_cast<unsigned int>(http.statusCode);
        _response.contentType = ToUtf8([http valueForHTTPHeaderField:@"Content-Type"]);
    }
    completionHandler(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession*)session dataTask:(NSURLSessionDataTask*)dataTask didReceiveData:(NSData*)data {
    if (!_error.empty()) { return; }
    if (_maxBytes > 0 && data.length > _maxBytes - _response.body.size()) {
        _error = "HTTP response exceeded the size limit";
        [dataTask cancel];
        return;
    }
    if (data.length > 0) { _response.body.append(static_cast<const char*>(data.bytes), data.length); }
}

- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))completionHandler {
    // Like WinHTTP, do not leave HTTPS.
    const bool wasSecure = [response.URL.scheme.lowercaseString isEqualToString:@"https"];
    const bool isSecure = [request.URL.scheme.lowercaseString isEqualToString:@"https"];
    completionHandler(wasSecure && !isSecure ? nil : request);
}

- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)error {
    if (error != nil && _error.empty()) {
        _error = ToUtf8(error.localizedDescription) + " (" + ToUtf8(error.domain) + " " + std::to_string(error.code) + ")";
    }
    dispatch_semaphore_signal(_finished);
}

@end

namespace platform {

bool SendHttpRequest(const HttpRequest& request, HttpResponse& response, std::string& error) {
    response = {};
    error.clear();
    @autoreleasepool {
        NSString* const address = ToNSString(request.url);
        NSURL* const url = address != nil ? [NSURL URLWithString:address] : nil;
        if (url == nil || !IsWebUrl(url)) {
            error = "URL must contain an HTTP or HTTPS host";
            return false;
        }

        NSMutableURLRequest* const message = [NSMutableURLRequest requestWithURL:url];
        message.HTTPMethod = ToNSString(request.method);
        [message setValue:@"Toolscreen/1.0" forHTTPHeaderField:@"User-Agent"];
        for (const auto& [name, value] : request.headers) {
            NSString* const field = ToNSString(name);
            if (field != nil) { [message setValue:ToNSString(value) forHTTPHeaderField:field]; }
        }
        if (!request.body.empty()) { message.HTTPBody = [NSData dataWithBytes:request.body.data() length:request.body.size()]; }

        NSURLSessionConfiguration* const configuration = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        configuration.timeoutIntervalForRequest = kIdleTimeoutSeconds;
        configuration.timeoutIntervalForResource = kTotalTimeoutSeconds;
        configuration.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
        configuration.URLCache = nil;

        ToolscreenHttpExchange* const exchange = [[ToolscreenHttpExchange alloc] init];
        exchange->_maxBytes = request.maxResponseBytes;
        exchange->_finished = dispatch_semaphore_create(0);
        NSURLSession* const session = [NSURLSession sessionWithConfiguration:configuration delegate:exchange delegateQueue:nil];
        [[session dataTaskWithRequest:message] resume];

        const auto limit = static_cast<std::int64_t>((kTotalTimeoutSeconds + 5.0) * NSEC_PER_SEC);
        const bool finished = dispatch_semaphore_wait(exchange->_finished, dispatch_time(DISPATCH_TIME_NOW, limit)) == 0;
        // Also releases the delegate.
        [session invalidateAndCancel];
        if (!finished) {
            error = "The request did not finish in time";
            return false;
        }

        response = std::move(exchange->_response);
        error = std::move(exchange->_error);
        if (error.empty() && !exchange->_answered) { error = "The server sent no HTTP response"; }
        return error.empty();
    }
}

} // namespace platform
