#pragma once

// What the browser of an overlay is doing. Unknown until the browser thread has picked the overlay up.
enum class BrowserOverlayStatus {
    Unknown,
    Starting,
    Loading,
    Loaded,
    InvalidAddress,
    AddressNotFound,
    CannotConnect,
    TimedOut,
    BadCertificate,
    HttpError,
    LoadFailed,
    WebViewFailed,
    BrowserExited,
};

struct BrowserOverlayStatusInfo {
    BrowserOverlayStatus status = BrowserOverlayStatus::Unknown;
    int code = 0; // The HTTP status for HttpError, the system's or the browser's error for the other failures
};
