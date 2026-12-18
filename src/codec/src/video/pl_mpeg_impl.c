/* pl_mpeg compiled on its own, as C and without our warning flags (third-party code, D-137). */
#define PL_MPEG_IMPLEMENTATION
#define PLM_NO_STDIO /* clips are read through the VFS into memory */
#include <pl_mpeg.h>
