#include <float.h>
#include <stdint.h>
#include "vita_config.h"

enum SmbitaAbiEnum { SMBITA_ABI_ZERO, SMBITA_ABI_ONE };
_Static_assert(sizeof(void *) == 4, "The Vita game port requires 32-bit pointers");
_Static_assert(sizeof(enum SmbitaAbiEnum) == 4, "Keep GameCube enum layout");
_Static_assert(sizeof(float) == 4 && sizeof(double) == 8, "Keep GameCube float widths");
_Static_assert(FLT_EVAL_METHOD == 0, "Do not retain excess arithmetic precision");
_Static_assert(SMBITA_ENABLE_PARTY_GAMES == 0 && SMBITA_ENABLE_EXTRAS == 0,
    "This target contains Main Game only");
#ifdef __FAST_MATH__
#error "Game physics must not use fast math"
#endif
