#ifndef SMBITA_RENDER_MATH_H
#define SMBITA_RENDER_MATH_H
/* Rendering TUs use native libm, but share the game's deterministic RNG and
 * sorting contracts. Do not send render-time rand calls to a different CRT. */
#include <math.h>
#include <stdlib.h>
int pc_rand(void);
void pc_srand(unsigned int);
void pc_qsort();
double pc_atof(const char *);
#define rand pc_rand
#define srand pc_srand
#define qsort pc_qsort
#define atof pc_atof
#endif
