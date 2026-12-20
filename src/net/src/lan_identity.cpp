#include "lan_identity.hpp"

#include <openssl/ec.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>

#include <array>
#include <cstdio>
#include <fstream>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace oe::net::lan {
namespace {
template <class T, auto Free> using Handle = std::unique_ptr<T, decltype(Free)>;

std::string hex(const unsigned char* data, std::size_t count) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < count; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}

// Exclusive creation: never overwrite an existing identity, even with two simultaneous launches.
bool save(const std::filesystem::path& file, std::string_view contents) {
#ifdef _WIN32
    FILE* out = _wfopen(file.c_str(), L"wbx");
#else
    const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        return false;
    }
    FILE* out = fdopen(fd, "wb");
    if (!out) {
        ::close(fd);
    }
#endif
    if (!out) {
        return false;
    }
    const auto written = std::fwrite(contents.data(), 1, contents.size(), out);
    return std::fclose(out) == 0 && written == contents.size();
}

bool generate(SSL_CTX* context, const std::filesystem::path& file) {
    Handle<EVP_PKEY_CTX, EVP_PKEY_CTX_free> gen(EVP_PKEY_CTX_new_id(EVP_PKEY_EC, nullptr), EVP_PKEY_CTX_free);
    EVP_PKEY* raw = nullptr;
    if (!gen || EVP_PKEY_keygen_init(gen.get()) <= 0 ||
        EVP_PKEY_CTX_set_ec_paramgen_curve_nid(gen.get(), NID_X9_62_prime256v1) <= 0 ||
        EVP_PKEY_keygen(gen.get(), &raw) <= 0) {
        return false;
    }
    Handle<EVP_PKEY, EVP_PKEY_free> key(raw, EVP_PKEY_free);
    Handle<X509, X509_free> cert(X509_new(), X509_free);
    Handle<X509_NAME, X509_NAME_free> name(X509_NAME_new(), X509_NAME_free);
    X509* x = cert.get();
    if (!x || !name || !ASN1_INTEGER_set(X509_get_serialNumber(x), 1) ||
        !X509_gmtime_adj(X509_getm_notBefore(x), -86400) ||
        !X509_gmtime_adj(X509_getm_notAfter(x), 10L * 365 * 86400) ||
        !X509_NAME_add_entry_by_txt(name.get(), "CN", MBSTRING_ASC,
                                    reinterpret_cast<const unsigned char*>("OpenEmery"), -1, -1, 0) ||
        !X509_set_subject_name(x, name.get()) || !X509_set_issuer_name(x, name.get()) ||
        !X509_set_pubkey(x, key.get()) || !X509_sign(x, key.get(), EVP_sha256()) ||
        !SSL_CTX_use_certificate(context, x) || !SSL_CTX_use_PrivateKey(context, key.get())) {
        return false;
    }
    if (file.empty()) {
        return true;
    }
    Handle<BIO, BIO_free> pem(BIO_new(BIO_s_mem()), BIO_free);
    char* data = nullptr;
    if (!pem || !PEM_write_bio_X509(pem.get(), x) ||
        !PEM_write_bio_PrivateKey(pem.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr)) {
        return false;
    }
    const long length = BIO_get_mem_data(pem.get(), &data);
    return length > 0 && save(file, {data, static_cast<std::size_t>(length)});
}

bool load(SSL_CTX* context, const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<char, 8192> buffer{};
    in.read(buffer.data(), buffer.size());
    Handle<BIO, BIO_free> pem(BIO_new_mem_buf(buffer.data(), static_cast<int>(in.gcount())), BIO_free);
    if (!pem) {
        return false;
    }
    Handle<X509, X509_free> cert(PEM_read_bio_X509(pem.get(), nullptr, nullptr, nullptr), X509_free);
    Handle<EVP_PKEY, EVP_PKEY_free> key(
        PEM_read_bio_PrivateKey(
            pem.get(), nullptr, [](char*, int, int, void*) { return 0; }, nullptr),
        EVP_PKEY_free);
    return cert && key && SSL_CTX_use_certificate(context, cert.get()) &&
           SSL_CTX_use_PrivateKey(context, key.get()) && SSL_CTX_check_private_key(context);
}
} // namespace

std::string fingerprint(X509* cert) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    return cert && X509_digest(cert, EVP_sha256(), digest, &length) ? hex(digest, length) : "";
}

Result<std::string> identity(SSL_CTX* context, const std::filesystem::path& profile) {
    std::error_code ec;
    std::filesystem::path file;
    if (!profile.empty()) {
        std::filesystem::create_directories(profile, ec);
        file = profile / "identity.pem";
    }
    if (ec || !(std::filesystem::exists(file, ec) ? load(context, file) : generate(context, file))) {
        return make_error("could not load or create the LAN identity");
    }
    if (!SSL_CTX_set_min_proto_version(context, TLS1_2_VERSION)) {
        return make_error("cannot set TLS minimum version");
    }
    // TLS proves possession of each self-signed identity. Authorize the actual leaf by pin below.
    SSL_CTX_set_verify(
        context, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, [](int ok, X509_STORE_CTX* chain) -> int {
            return X509_STORE_CTX_get_error_depth(chain) == 0 &&
                   (ok || X509_STORE_CTX_get_error(chain) == X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT);
        });
    auto id = fingerprint(SSL_CTX_get0_certificate(context));
    if (id.empty()) {
        return make_error("could not fingerprint LAN identity");
    }
    return id;
}

Result<void> check_pin(const std::filesystem::path& profile, const std::string& endpoint,
                       const std::string& actual, const std::string& expected) {
    if (actual.empty() || (!expected.empty() && actual != expected)) {
        return make_error("host fingerprint mismatch");
    }
    if (profile.empty()) {
        return {};
    }
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if (!EVP_Digest(endpoint.data(), endpoint.size(), digest, &length, EVP_sha256(), nullptr)) {
        return make_error("could not identify endpoint");
    }
    const auto file = profile / (hex(digest, length) + ".pin");
    std::ifstream in(file);
    if (in) {
        std::string known;
        if (!(in >> known) || known != actual) {
            return make_error("host identity changed, verify fingerprint before removing " +
                              hex(digest, length) + ".pin");
        }
    } else if (!save(file, actual)) {
        return make_error("could not save host fingerprint");
    }
    return {};
}
} // namespace oe::net::lan
