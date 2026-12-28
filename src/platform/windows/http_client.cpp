#include "platform/http_client.h"

#include "platform/text.h"

#include <Windows.h>
#include <winhttp.h>

#include <limits>

#pragma comment(lib, "Winhttp.lib")

static std::string QueryWinHttpHeaderString(HINTERNET request, DWORD headerQuery) {
    DWORD bufferSize = 0;
    if (WinHttpQueryHeaders(request, headerQuery, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &bufferSize,
                            WINHTTP_NO_HEADER_INDEX)) {
        return std::string();
    }

    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bufferSize == 0) {
        return std::string();
    }

    std::wstring buffer(bufferSize / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, headerQuery, WINHTTP_HEADER_NAME_BY_INDEX, buffer.data(), &bufferSize,
                             WINHTTP_NO_HEADER_INDEX)) {
        return std::string();
    }

    if (!buffer.empty() && buffer.back() == L'\0') {
        buffer.pop_back();
    }
    return WideToUtf8(buffer);
}

namespace platform {

bool SendHttpRequest(const HttpRequest& request, HttpResponse& outResponse, std::string& outError) {
    outResponse = {};
    const std::wstring url = Utf8ToWide(request.url);
    URL_COMPONENTS urlComp{};
    urlComp.dwStructSize = sizeof(urlComp);
    urlComp.dwSchemeLength = static_cast<DWORD>(-1);
    urlComp.dwHostNameLength = static_cast<DWORD>(-1);
    urlComp.dwUrlPathLength = static_cast<DWORD>(-1);
    urlComp.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &urlComp)) {
        outError = "WinHttpCrackUrl failed";
        return false;
    }
    if (!urlComp.lpszHostName || urlComp.dwHostNameLength == 0 ||
        (urlComp.nScheme != INTERNET_SCHEME_HTTP && urlComp.nScheme != INTERNET_SCHEME_HTTPS)) {
        outError = "URL must contain an HTTP or HTTPS host";
        return false;
    }

    const std::wstring host(urlComp.lpszHostName, urlComp.dwHostNameLength);
    std::wstring path(urlComp.lpszUrlPath ? std::wstring(urlComp.lpszUrlPath, urlComp.dwUrlPathLength) : L"/");
    if (urlComp.lpszExtraInfo && urlComp.dwExtraInfoLength > 0) {
        path.append(urlComp.lpszExtraInfo, urlComp.dwExtraInfoLength);
    }

    HINTERNET hSession = WinHttpOpen(L"Toolscreen/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        outError = "WinHttpOpen failed";
        return false;
    }

    WinHttpSetTimeouts(hSession, 5000, 5000, 10000, 10000);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), urlComp.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        outError = "WinHttpConnect failed";
        return false;
    }

    DWORD requestFlags = 0;
    if (urlComp.nScheme == INTERNET_SCHEME_HTTPS) {
        requestFlags |= WINHTTP_FLAG_SECURE;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, Utf8ToWide(request.method).c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, requestFlags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        outError = "WinHttpOpenRequest failed";
        return false;
    }

    std::wstring requestHeaders;
    for (const auto& [name, value] : request.headers) { requestHeaders += Utf8ToWide(name + ": " + value + "\r\n"); }

    bool ok = false;
    do {
        if (request.body.size() > std::numeric_limits<DWORD>::max()) {
            outError = "HTTP request body is too large";
            break;
        }
        const DWORD requestSize = static_cast<DWORD>(request.body.size());
        if (!WinHttpSendRequest(hRequest, requestHeaders.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : requestHeaders.c_str(),
                                requestHeaders.empty() ? 0 : static_cast<DWORD>(-1L),
                                request.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(request.body.data()), requestSize,
                                requestSize, 0)) {
            outError = "WinHttpSendRequest failed";
            break;
        }

        if (!WinHttpReceiveResponse(hRequest, nullptr)) {
            outError = "WinHttpReceiveResponse failed";
            break;
        }

        DWORD statusCode = 0;
        DWORD statusCodeSize = sizeof(statusCode);
        if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                 &statusCode, &statusCodeSize, WINHTTP_NO_HEADER_INDEX)) {
            outError = "WinHttpQueryHeaders(status) failed";
            break;
        }

        outResponse.statusCode = statusCode;
        outResponse.contentType = QueryWinHttpHeaderString(hRequest, WINHTTP_QUERY_CONTENT_TYPE);

        const size_t maxBytes = request.maxResponseBytes != 0 ? request.maxResponseBytes : std::numeric_limits<size_t>::max();
        while (true) {
            DWORD bytesAvailable = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &bytesAvailable)) {
                outError = "WinHttpQueryDataAvailable failed";
                break;
            }
            if (bytesAvailable == 0) {
                ok = true;
                break;
            }
            if (outResponse.body.size() > maxBytes ||
                bytesAvailable > maxBytes - outResponse.body.size()) {
                // The log has always had a text of its own for downloads and for uploads.
                outError = request.method == "GET" ? "HTTP response exceeded the allowed size of " + std::to_string(maxBytes) + " bytes"
                                                   : "HTTP response exceeded the size limit";
                break;
            }

            std::string chunk;
            chunk.resize(bytesAvailable);
            DWORD bytesRead = 0;
            if (!WinHttpReadData(hRequest, chunk.data(), bytesAvailable, &bytesRead)) {
                outError = "WinHttpReadData failed";
                break;
            }

            chunk.resize(bytesRead);
            outResponse.body += chunk;
        }
    } while (false);

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

} // namespace platform
