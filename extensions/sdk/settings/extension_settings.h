/* SPDX-License-Identifier: MIT */
#ifndef Z72_EXTENSION_SETTINGS_H
#define Z72_EXTENSION_SETTINGS_H

#include "z72.h"

/* Each word on disk is followed by its complement. */
struct extension_settings_file {
    char path[sizeof("B:\\EXTENSIONS\\12345678.CFG")];
    char temp[sizeof("B:\\EXTENSIONS\\12345678.TMP")];
    char backup[sizeof("B:\\EXTENSIONS\\12345678.BAK")];
    z72_u32 magic;
    int (*valid)(z72_u32 value);
};

#define Z72_EXTENSION_SETTINGS(stem, magic, validator) \
    {"?:\\EXTENSIONS\\" stem ".CFG", "?:\\EXTENSIONS\\" stem ".TMP", \
     "?:\\EXTENSIONS\\" stem ".BAK", magic, validator}

/* The validator accepts supported record lengths, including older versions.
 * Read returns the validated length, or zero. Save verifies the whole record. */
typedef int (*extension_record_valid)(const z72_u32 *words,z72_u32 count);
z72_u32 extension_settings_load_record(struct extension_settings_file *settings,z72_u32 *words,
                                       z72_u32 capacity,extension_record_valid valid);
int extension_settings_save_record(const struct extension_settings_file *settings,const z72_u32 *words,
                                   z72_u32 count,extension_record_valid valid);
void extension_settings_init(void);
void extension_settings_finish_startup(void);
z72_u32 extension_settings_startup_ms(void);
char extension_settings_module_drive(void);
int extension_settings_select(struct extension_settings_file *settings);
int extension_settings_save(const struct extension_settings_file *settings,z72_u32 value);
int extension_settings_directory_ready(char drive);

#endif
