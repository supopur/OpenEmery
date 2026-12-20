#pragma once

#include "oe/net/lan.hpp"

// Only opaque types here. LibreSSL's ssl.h pulls in Windows macros such as near and far
// that would corrupt the simulation headers in the discovery and transport units.
#include <openssl/ossl_typ.h>

namespace oe::net::lan {
Result<std::string> identity(SSL_CTX* context, const std::filesystem::path& profile);
std::string fingerprint(X509* cert);
Result<void> check_pin(const std::filesystem::path& profile, const std::string& endpoint,
                       const std::string& actual, const std::string& expected);

struct Advertisement {
    virtual ~Advertisement() = default;
};
Result<std::unique_ptr<Advertisement>> advertise(std::uint16_t port, std::string map);
} // namespace oe::net::lan
