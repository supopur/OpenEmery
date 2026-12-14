// Portable printf-style formatting from CINT's typed argument list (no C varargs ABI involved).
#ifndef SPIKE_VAFMT_H
#define SPIKE_VAFMT_H
#include "G__ci.h"
#include <cstdio>
#include <string>

// Formats libp->para[first..] according to fmt. Each conversion consumes one CINT value,
// converted by the conversion letter, so the C ABI for varargs is never used.
inline std::string FormatFromCintArgs(const char* fmt, G__param* libp, int first)
{
	std::string out;
	int arg = first;
	for (const char* p = fmt; *p; ++p) {
		if (*p != '%') { out += *p; continue; }
		if (p[1] == '%') { out += '%'; ++p; continue; }
		std::string spec = "%";
		++p;
		while (*p && std::string("-+ #0123456789.*").find(*p) != std::string::npos) spec += *p++;
		bool isLong = false;
		while (*p == 'l' || *p == 'h' || *p == 'z') { if (*p == 'l') isLong = true; ++p; }
		if (!*p) break;
		char conv = *p;
		char buf[512];
		if (arg >= libp->paran) { out += "<missing>"; continue; }
		G__value& v = libp->para[arg++];
		switch (conv) {
		case 'd': case 'i':
			std::snprintf(buf, sizeof buf, (spec + "ld").c_str(), (long)G__int(v)); break;
		case 'u': case 'x': case 'X': case 'o':
			std::snprintf(buf, sizeof buf, (spec + "l" + conv).c_str(), (unsigned long)G__int(v)); break;
		case 'c':
			std::snprintf(buf, sizeof buf, (spec + "c").c_str(), (int)G__int(v)); break;
		case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
			std::snprintf(buf, sizeof buf, (spec + conv).c_str(), G__double(v)); break;
		case 's': {
			const char* s = (const char*)G__int(v);
			std::snprintf(buf, sizeof buf, (spec + "s").c_str(), s ? s : "(null)"); break;
		}
		case 'p':
			std::snprintf(buf, sizeof buf, "%p", (void*)G__int(v)); break;
		default:
			buf[0] = 0;
		}
		(void)isLong;
		out += buf;
	}
	return out;
}
#endif
