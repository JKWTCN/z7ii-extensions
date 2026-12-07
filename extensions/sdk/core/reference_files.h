/* SPDX-License-Identifier: MIT */
#ifndef Z72_REFERENCE_FILES_H
#define Z72_REFERENCE_FILES_H

#include "composition_reference_format.h"
#include "z72.h"

/* Slot indices are zero-based. Reference files belong to the module card. */
int z72_reference_open(z72_u32 *file,z72_u32 slot);
z72_u32 z72_reference_revision(z72_u32 slot);
int z72_reference_save(z72_u32 slot,const void *image,int (*active)(void *),void *context);

#endif
