// Math and Vector: pure functions with an obvious meaning. Single precision, like the
// original's float interface.
#include "legacy_api.hpp"
#include "oe/script/legacy_host.hpp"

#include <cmath>
#include <cstdlib>

namespace oe::legacy_api {

Vector::Vector() = default;
Vector::Vector(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}

void Vector::Set(float x_, float y_, float z_)
{
    x = x_;
    y = y_;
    z = z_;
}

float Vector::GetLen() { return std::sqrt(x * x + y * y + z * z); }

Vector Vector::GetNormal()
{
    const float len = GetLen();
    if (len <= 0.0f) return Vector(0.0f, 0.0f, 0.0f);
    return Vector(x / len, y / len, z / len);
}

Vector Vector::operator+(const Vector& o) const { return Vector(x + o.x, y + o.y, z + o.z); }
Vector Vector::operator-(const Vector& o) const { return Vector(x - o.x, y - o.y, z - o.z); }
Vector Vector::operator*(float f) const { return Vector(x * f, y * f, z * f); }
Vector Vector::operator/(float f) const { return f != 0.0f ? Vector(x / f, y / f, z / f) : Vector(0.0f, 0.0f, 0.0f); }
Vector Vector::operator-() const { return Vector(-x, -y, -z); }

Vector& Vector::operator+=(const Vector& o)
{
    *this = *this + o;
    return *this;
}

Vector& Vector::operator-=(const Vector& o)
{
    *this = *this - o;
    return *this;
}

Vector& Vector::operator*=(float f)
{
    *this = *this * f;
    return *this;
}

Vector& Vector::operator/=(float f)
{
    *this = *this / f;
    return *this;
}

bool Vector::operator==(const Vector& o) const { return x == o.x && y == o.y && z == o.z; }
bool Vector::operator!=(const Vector& o) const { return !(*this == o); }

Vector operator*(float f, const Vector& v) { return v * f; }

namespace Math {

namespace {
// The Microsoft C runtime's rand(): the original's scripts see this sequence shape
// (0..32767). Starts like the C runtime (1) until seed_script_random().
unsigned int g_rand_state = 1;
int previous_result = -1;
} // namespace

float sqrt(float v) { return std::sqrt(v); }
int sqrti(int v) { return v <= 0 ? 0 : static_cast<int>(std::sqrt(static_cast<double>(v))); }
float sqr(float v) { return v * v; }
float VectorLen(float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); }

void NormalizeVector(float& x, float& y, float& z)
{
    const float len = std::sqrt(x * x + y * y + z * z);
    if (len <= 0.0f) return;
    x /= len;
    y /= len;
    z /= len;
}

int rand()
{
    g_rand_state = g_rand_state * 214013u + 2531011u;
    return static_cast<int>((g_rand_state >> 16) & 0x7FFFu);
}

int abs(int v) { return v < 0 ? -v : v; }
float acos(float v) { return std::acos(v); }
float asin(float v) { return std::asin(v); }
float atan(float v) { return std::atan(v); }
float atan2(float y, float x) { return std::atan2(y, x); }
float cos(float v) { return std::cos(v); }
float cosh(float v) { return std::cosh(v); }
float exp(float v) { return std::exp(v); }
float fabs(float v) { return std::fabs(v); }
float fmod(float a, float b) { return std::fmod(a, b); }
float log(float v) { return std::log(v); }
float log10(float v) { return std::log10(v); }
float pow(float a, float b) { return std::pow(a, b); }
float sin(float v) { return std::sin(v); }
float sinh(float v) { return std::sinh(v); }
float tan(float v) { return std::tan(v); }
float tanh(float v) { return std::tanh(v); }
float atof(const char* s) { return s != nullptr ? static_cast<float>(std::atof(s)) : 0.0f; }
int atoi(const char* s) { return s != nullptr ? std::atoi(s) : 0; }
float ceil(float v) { return std::ceil(v); }
float floor(float v) { return std::floor(v); }

float dist2(float x1, float y1, float x2, float y2)
{
    const float dx = x2 - x1;
    const float dy = y2 - y1;
    return dx * dx + dy * dy;
}

float dist(float x1, float y1, float x2, float y2) { return std::sqrt(dist2(x1, y1, x2, y2)); }

float dist2(float x1, float y1, float z1, float x2, float y2, float z2)
{
    const float dx = x2 - x1;
    const float dy = y2 - y1;
    const float dz = z2 - z1;
    return dx * dx + dy * dy + dz * dz;
}

float dist(float x1, float y1, float z1, float x2, float y2, float z2)
{
    return std::sqrt(dist2(x1, y1, z1, x2, y2, z2));
}

} // namespace Math

const char* Mission::GetDefaultCommentForEfficiency(float efficiency) {
    static constexpr const char* comments[] = {
        "SUPERV_RES01A", "SUPERV_RES01B", "SUPERV_RES02A", "SUPERV_RES02B", "SUPERV_RES03A",
        "SUPERV_RES03B", "SUPERV_RES04A", "SUPERV_RES04B", "SUPERV_RES05A", "SUPERV_RES05B"};
    int band = 0;
    for (float threshold : {0.9f, 0.7f, 0.5f, 0.3f}) {
        if (efficiency >= threshold) break;
        ++band;
    }
    int index = 2 * band + (Math::rand() & 1);
    if (index == Math::previous_result) index ^= 1;
    Math::previous_result = index;
    return comments[index];
}

} // namespace oe::legacy_api

namespace oe::script {

void seed_script_random(std::uint32_t seed)
{
    oe::legacy_api::Math::g_rand_state = seed;
    oe::legacy_api::Math::previous_result = -1;
    std::srand(seed); // CINT's own rand() is the C library's
}

} // namespace oe::script
