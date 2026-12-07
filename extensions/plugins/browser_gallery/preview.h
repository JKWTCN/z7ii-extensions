/* SPDX-License-Identifier: MIT */
#ifndef Z72_BROWSER_GALLERY_PREVIEW_H
#define Z72_BROWSER_GALLERY_PREVIEW_H

#include "z72.h"

struct gallery_image { z72_u32 offset,length; };
int gallery_seek(z72_u32 *file,z72_u32 offset);
struct gallery_image gallery_embedded(z72_u32 *file,int raw,int large);

#endif
