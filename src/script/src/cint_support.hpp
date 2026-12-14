#pragma once
// Internal: the only header of src/script that includes CINT. Used by the host and by
// the generated dictionary (legacy_api_dict.cpp); never by engine code.

// First, so that std::snprintf is declared before CINT's macro below can rename it.
#include <cstdio>

#include "G__ci.h"
#include "Api.h"

// CINT's header renames snprintf to _snprintf on Windows (for old MSVC). That would
// also rename the script API's own snprintf; the C runtime has a real one.
#if defined(_WIN32) && defined(snprintf)
#undef snprintf
#endif

#include <string>

namespace oe::script::detail {

// Registers the legacy API with CINT (generated, legacy_api_dict.cpp).
void setup_legacy_api_dictionary();

// An interface stub found a null `this`: reports a script error, returns no value.
int null_object_error(G__value* result, const char* function);
// A script copies a compiled object from a null pointer.
int null_source_error(G__value* result, const char* type);

// printf-style formatting from CINT's typed argument list: each conversion of `format`
// takes the next argument from libp->para[first...]. The C varargs ABI is never used.
std::string format_cint_args(const char* format, const G__param* libp, int first);

} // namespace oe::script::detail
