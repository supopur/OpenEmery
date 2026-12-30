// WinHTTP: it knows the system's certificates and proxies.
#include "record.hpp"

#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

namespace oe::crash {
namespace {

struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET handle) : h(handle) {}
    ~Handle() {
        if (h) {
            WinHttpCloseHandle(h);
        }
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

// URLs and versions: ASCII.
std::wstring wide(const std::string& s) {
    return {s.begin(), s.end()};
}

} // namespace

int post(const std::string& url, const std::string& agent, const std::string& body) {
    const std::wstring address = wide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = parts.dwUrlPathLength = static_cast<DWORD>(-1); // point into `address`
    if (!WinHttpCrackUrl(address.c_str(), 0, 0, &parts)) {
        return 0;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    const Handle session(WinHttpOpen(wide(agent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h || !WinHttpSetTimeouts(session.h, 10'000, 10'000, 20'000, 20'000)) {
        return 0;
    }
    const Handle connection(WinHttpConnect(session.h, host.c_str(), parts.nPort, 0));
    if (!connection.h) {
        return 0;
    }
    const Handle request(WinHttpOpenRequest(connection.h, L"POST", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0));
    if (!request.h) {
        return 0;
    }
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never);
    const auto size = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(request.h, L"Content-Type: application/json", static_cast<DWORD>(-1),
                            const_cast<char*>(body.data()), size, size, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        return 0;
    }
    DWORD status = 0, length = sizeof status;
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX)) {
        return 0;
    }
    return static_cast<int>(status);
}

} // namespace oe::crash
