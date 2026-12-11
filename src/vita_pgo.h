#ifndef SMBITA_VITA_PGO_H
#define SMBITA_VITA_PGO_H

#ifdef SMBITA_PGO_GENERATE
void smbita_pgo_checkpoint(unsigned stage);
#else
static inline void smbita_pgo_checkpoint(unsigned stage) { (void)stage; }
#endif

#endif
