/* SPDX-License-Identifier: MIT */
#ifndef Z72_PEOPLE_AF_H
#define Z72_PEOPLE_AF_H
#include "z72.h"

#ifdef Z72_PEOPLE_RIDGE
/* Low bits of the captured epoch hold the PEOPLEAF.CFG selection. */
enum { PEOPLE_RIDGE=2u, PEOPLE_RIDGE_ONLY=3u };
#ifdef Z72_PEOPLE_SEARCH
enum { PEOPLE_SEARCH=4u, PEOPLE_FACE_FALLBACK=5u, PEOPLE_LAST=PEOPLE_FACE_FALLBACK, PEOPLE_MODE_MASK=7u };
#else
enum { PEOPLE_LAST=PEOPLE_RIDGE_ONLY, PEOPLE_MODE_MASK=3u };
#endif
/* Match a displayed eye centre in the AF report's coordinate system. */
int people_af_ridge_eye(z72_u32 area,z72_u32 now,int x,int y,int width,int height);
#endif

z72_u32 people_af_enabled_epoch(void);
int people_af_ready(void);
void people_af_install(void);
extern const struct z72_diagnostics_source people_af_diagnostics;

#endif
