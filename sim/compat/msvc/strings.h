// strings.h, which Windows' C library doesn't have: the part the plugin uses.
#ifndef SIM_COMPAT_STRINGS_H
#define SIM_COMPAT_STRINGS_H
#include <string.h>
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#endif
