/* G__long.h: the integer type CINT keeps pointers and C `long` values in.
   Added for OpenEmery; see third_party/cint/README.md and tools/cint_llp64.py.

   CINT was written for platforms where `long` can hold a pointer. On 64-bit
   Windows (LLP64) it cannot, so there every `long` of CINT is `long long`.
   Elsewhere G__long is plain `long`, and the code is the same as upstream.
   OE_CINT_LLP64 forces the Windows variant on any platform, to compile-check it. */
#ifndef G__LONG_H
#define G__LONG_H

#include <limits.h>
#include <stdlib.h>

#if defined(_WIN64) || defined(OE_CINT_LLP64)
typedef long long G__long;
typedef unsigned long long G__ulong;
#define G__LFMT "ll"
#define G__LONG_IS_INT64 1 /* G__long and G__int64 are one type: skip duplicate overloads */
#define G__LONG_MAX LLONG_MAX
#define G__LONG_MIN LLONG_MIN
#define G__ULONG_MAX ULLONG_MAX
#define G__strtol strtoll
#define G__strtoul strtoull
#define G__atol atoll
#define G__labs llabs
#else
typedef long G__long;
typedef unsigned long G__ulong;
#define G__LFMT "l"
#define G__LONG_MAX LONG_MAX
#define G__LONG_MIN LONG_MIN
#define G__ULONG_MAX ULONG_MAX
#define G__strtol strtol
#define G__strtoul strtoul
#define G__atol atol
#define G__labs labs
#endif

#endif /* G__LONG_H */
