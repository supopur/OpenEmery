#pragma once

#include "oe/net/lan.hpp"

#include <openssl/ssl.h>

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
