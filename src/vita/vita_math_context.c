#include "vita_math_context.h"
/* Rendering and simulation run on the same game thread. Audio never changes
 * this scope. Nesting handles draw callbacks without leaking native math into
 * the following mode_tick/pool_tick. */
unsigned smbita_render_math_depth;
void smbita_render_math_begin(void) { ++smbita_render_math_depth; }
void smbita_render_math_end(void) {
    if (smbita_render_math_depth) --smbita_render_math_depth;
}
