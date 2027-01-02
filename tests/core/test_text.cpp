#include "oe/core/archive_names.hpp"
#include "oe/core/text.hpp"
#include "oe/core/uri.hpp"

#include <doctest/doctest.h>

using namespace oe::text;

namespace {
oe::Bytes bytes(std::initializer_list<int> v) {
    oe::Bytes b;
    for (int x : v) {
        b.push_back(static_cast<std::uint8_t>(x));
    }
    return b;
}
oe::ByteView view(const std::string& s) { return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()}; }
} // namespace

TEST_CASE("UTF-16LE round trip with Czech, German and Japanese text") {
    const std::string s = "Žluťoučký kůň, Straße, 消防車 🚒";
    const oe::Bytes u16 = utf8_to_utf16le(s);
    CHECK(utf16le_to_utf8(u16) == s);
}

TEST_CASE("UTF-16 broken input becomes U+FFFD") {
    CHECK(utf16le_to_utf8(bytes({0x00, 0xD8, 0x41, 0x00})) == "\xEF\xBF\xBD" "A"); // lone high surrogate
    CHECK(utf16le_to_utf8(bytes({0x41, 0x00, 0x42})) == "A\xEF\xBF\xBD");          // odd byte
}

TEST_CASE("Windows-1252 decoding") {
    CHECK(windows1252_to_utf8("Stra\xDF" "e \x80 \x9A") == "Straße € š");
}

TEST_CASE("archive names: raw DOS and Mac Central European extractions match unambiguously") {
    const std::string_view dos[] = {"M\x81ller", "B\x84r", "H\x94he", "Stra\xe1" "e"};
    const std::string_view mac[] = {"MĀller", "BĄr", "HĒhe", "StraŠe"};
    const std::string_view decomposed[] = {"MA\u0304ller", "BA\u0328r", "HE\u0304he", "StraS\u030ce"};
    const std::vector<std::string> expected = {"Müller", "Bär", "Höhe", "Straße"};
    CHECK(decode_german_archive_names(dos) == expected);
    CHECK(decode_german_archive_names(mac) == expected);
    CHECK(decode_german_archive_names(decomposed) == expected);
    const std::string_view ordinary[] = {"Škoda", "číslo"};
    const std::string_view partial[] = {"MĀller", "BĄr", "StraŠe"};
    const std::string_view mixed[] = {"MĀller", "BĄr", "HĒhe", "StraŠe", "Straße"};
    CHECK(decode_german_archive_names(ordinary).empty());
    CHECK(decode_german_archive_names(partial).empty());
    CHECK(decode_german_archive_names(mixed).empty());
    const std::string_view dos_extra[] = {"M\x81ller", "B\x84r", "H\x94he", "Stra\xe1" "e", "45\xf8.v3o", "\xd2LW.v3o"};
    const std::vector<std::string> expected_extra = {"Müller", "Bär", "Höhe", "Straße", "45°.v3o", "ÊLW.v3o"};
    CHECK(decode_german_archive_names(dos_extra) == expected_extra);
    const std::string_view dos_mixed[] = {"M\x81ller", "B\x84r", "H\x94he", "Stra\xe1" "e", "Straße"};
    CHECK(decode_german_archive_names(dos_mixed).empty());
}

TEST_CASE("Encoding detection") {
    CHECK(detect_encoding(bytes({0xFF, 0xFE, 0x41, 0x00})) == Encoding::Utf16Le);
    CHECK(detect_encoding(bytes({0xEF, 0xBB, 0xBF, 0x41})) == Encoding::Utf8Bom);
    CHECK(detect_encoding(view("plain ascii")) == Encoding::Utf8);
    CHECK(detect_encoding(view("č")) == Encoding::Utf8);
    CHECK(detect_encoding(view("Schulte \xE4")) == Encoding::Windows1252);
    CHECK(decode_legacy_text(bytes({0xFF, 0xFE, 0x0D, 0x01})) == "č");
    CHECK(decode_legacy_text(view("Gr\xFC\xDF" "e")) == "Grüße");
}

TEST_CASE("UTF-8 validation rejects overlong and surrogate encodings") {
    CHECK(is_valid_utf8("\xEF\xBF\xBD"));
    CHECK_FALSE(is_valid_utf8("\xC0\xAF"));
    CHECK_FALSE(is_valid_utf8("\xED\xA0\x80"));
    CHECK_FALSE(is_valid_utf8("\xE2\x82"));
}

TEST_CASE("Windows-1252 single bytes to code points") {
    CHECK(windows1252_to_unicode(0x41) == U'A');
    CHECK(windows1252_to_unicode(0x80) == U'€');
    CHECK(windows1252_to_unicode(0x9A) == U'š');
    CHECK(windows1252_to_unicode(0x81) == U'\u0081');
    CHECK(windows1252_to_unicode(0xDF) == U'ß');
}

TEST_CASE("UTF-8 to Windows-1252") {
    CHECK(utf8_to_windows1252("abc") == std::optional<std::string>("abc"));
    CHECK(utf8_to_windows1252("\xE2\x82\xAC\xC3\xA9") == std::optional<std::string>("\x80\xE9"));
    CHECK(utf8_to_windows1252("\xC2\x81") == std::optional<std::string>("\x81"));
    CHECK_FALSE(utf8_to_windows1252("\xC4\x8D").has_value()); // U+010D is not in Windows-1252
    CHECK_FALSE(utf8_to_windows1252("\xC3").has_value());     // truncated sequence
    std::string all;
    for (int b = 1; b < 256; ++b) {
        all += static_cast<char>(b);
    }
    CHECK(utf8_to_windows1252(windows1252_to_utf8(all)) == std::optional<std::string>(all));
}

TEST_CASE("URI paths preserve directories and encode UTF-8 and reserved characters") {
    CHECK(uri_path("textures/blue #1%.png") == "textures/blue%20%231%25.png");
    CHECK(file_uri("/tmp/Říjen/a?.png") == "file:///tmp/%C5%98%C3%ADjen/a%3F.png");
    CHECK(file_uri("C:/My maps/map.png") == "file:///C:/My%20maps/map.png");
    CHECK(file_uri("//server/share/map.png") == "file://server/share/map.png");
}
