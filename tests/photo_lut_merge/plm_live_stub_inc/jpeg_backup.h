/* SPDX-License-Identifier: MIT */
#ifndef Z72_JPEG_BACKUP_H
#define Z72_JPEG_BACKUP_H
#include <stdint.h>
#include <stdlib.h>
typedef unsigned char *z72_jpeg_backup;
extern int plm_backup_fail;
extern unsigned plm_backup_allocs;
extern unsigned plm_backup_frees;
static inline unsigned char *z72_jpeg_backup_acquire(z72_jpeg_backup *backup, uint32_t bytes)
{
    if (!backup || plm_backup_fail) return 0;
    unsigned char *p = (unsigned char *)calloc(1u, bytes);
    if (!p) return 0;
    *backup = p;
    ++plm_backup_allocs;
    return p;
}
static inline void z72_jpeg_backup_release(z72_jpeg_backup *backup)
{
    if (backup && *backup) {
        free(*backup);
        *backup = 0;
        ++plm_backup_frees;
    }
}
#endif
