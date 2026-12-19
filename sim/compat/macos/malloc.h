// macOS has no <malloc.h> (its malloc is in <stdlib.h>), and some emulator
// cores include it: this stands in for it there.
#pragma once
#include <stdlib.h>
