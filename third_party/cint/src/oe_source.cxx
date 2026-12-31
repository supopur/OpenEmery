// OpenEmery: read-only cursors for the source hook. CINT saves FILE* and
// fpos_t throughout the dictionary. Keep those identities and dispatch real
// streams (macro expansion, console, etc.) to stdio unchanged.
#include <stdio.h>
#include <string.h>
#include <map>

struct G__oe_source_cursor {
   const char* data;
   size_t size;
   size_t pos;
};

// Like CINT itself, the source hook has a single owner. Most reads are of
// the same stream, including when rewinding a loop.
FILE* G__oe_last_file = 0;
G__oe_source_cursor* G__oe_last_cursor = 0;

namespace {
typedef std::map<FILE*, G__oe_source_cursor> Sources;
Sources sources;
}

G__oe_source_cursor* G__oe_get_cursor(FILE* fp) {
   if (fp != G__oe_last_file) {
      Sources::iterator i = sources.find(fp);
      G__oe_last_cursor = i == sources.end() ? 0 : &i->second;
      G__oe_last_file = fp;
   }
   return G__oe_last_cursor;
}

static inline G__oe_source_cursor* cursor(FILE* fp) {
   return fp == G__oe_last_file ? G__oe_last_cursor : G__oe_get_cursor(fp);
}

extern "C" FILE* G__oe_open_memory(const char* data, size_t size) {
#ifdef _WIN32
   // Only an identity for CINT. No source bytes are written to this handle.
   FILE* fp = fopen("NUL", "rb");
#else
   FILE* fp = fmemopen(const_cast<char*>(data), size, "r");
#endif
   if (!fp) return 0;
   G__oe_source_cursor c = {data, size, 0};
   sources[fp] = c;
   G__oe_last_file = 0;
   G__oe_last_cursor = 0;
   return fp;
}

int G__oe_close(FILE* fp) {
   G__oe_last_file = 0;
   G__oe_last_cursor = 0;
   sources.erase(fp);
   return fclose(fp);
}

int G__oe_getc(FILE* fp) {
   G__oe_source_cursor* c = cursor(fp);
   if (!c) {
#ifdef _WIN32
      return _getc_nolock(fp);
#else
      return getc_unlocked(fp);
#endif
   }
   return c->pos < c->size ? (unsigned char)c->data[c->pos++] : EOF;
}

char* G__oe_gets(char* dst, int n, FILE* fp) {
   G__oe_source_cursor* c = cursor(fp);
   if (!c) return fgets(dst, n, fp);
   if (n <= 0 || c->pos >= c->size) return 0;
   int i = 0;
   while (i < n - 1 && c->pos < c->size) {
      dst[i++] = c->data[c->pos++];
      if (dst[i-1] == '\n') break;
   }
   dst[i] = 0;
   return dst;
}

// fpos_t can be an opaque structure. Only our own saved positions are
// decoded here. Never mix a CRT position with a source offset.
typedef char PositionFits[sizeof(fpos_t) >= sizeof(size_t) ? 1 : -1];
int G__oe_getpos(FILE* fp, fpos_t* p) {
   G__oe_source_cursor* c = cursor(fp);
   if (!c) return fgetpos(fp, p);
   memset(p, 0, sizeof(*p));
   memcpy(p, &c->pos, sizeof(c->pos));
   return 0;
}

int G__oe_setpos(FILE* fp, const fpos_t* p) {
   G__oe_source_cursor* c = cursor(fp);
   if (!c) return fsetpos(fp, p);
   size_t pos;
   memcpy(&pos, p, sizeof(pos));
   if (pos > c->size) return -1;
   c->pos = pos;
   return 0;
}

int G__oe_seek(FILE* fp, long delta, int origin) {
   G__oe_source_cursor* c = cursor(fp);
   if (!c) return fseek(fp, delta, origin);
   if (origin != SEEK_CUR && origin != SEEK_SET && origin != SEEK_END) return -1;
   size_t base = origin == SEEK_CUR ? c->pos : origin == SEEK_END ? c->size : 0;
   if (delta < 0) {
      size_t back = (size_t)(-(delta + 1)) + 1;
      if (back > base) return -1;
      c->pos = base - back;
   } else {
      if ((size_t)delta > c->size - base) return -1;
      c->pos = base + (size_t)delta;
   }
   return 0;
}
