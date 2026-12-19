/* storage.h - the SD card (SD2SP2 or SD Gecko), SurroundCube's folder
 * (settings.ini lives beside the .dol, usually sd:/apps/surroundcube) and file
 * helpers. From Flashcube. */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define LEGACY_DATA_DIR "sd:/surroundcube"   /* a .dol at the root of the card keeps its files here */
#define APP_DIR "sd:/apps/surroundcube"     /* where launchers install SurroundCube */
#define RESTART_NOTE "sd:/surroundcube-restart.txt"   /* (unused here; kept for the shared storage code) */
/* Everything SurroundCube uses lives in its own folder: test files in dts/,
 * music in music/, the speaker test in speakers/ (see storage_dir). */
#define WAV_SUBDIR "dts"
#define SPEAKER_SUBDIR "speakers"
#define MUSIC_SUBDIR "music"   /* DTS CD rips and .dts files */

void storage_set_program(const char *argv0);   /* before storage_init: argv[0] from the loader */
bool storage_init(void);
const char *storage_program_file(void);         /* the .dol we were started from, or NULL if unknown */
bool storage_ok(void);
const char *storage_device_name(void);
const char *storage_dir(void);
void storage_path(char *out, size_t cap, const char *name);   /* the data folder "/" name */

char *storage_read(const char *path, size_t *len_out);   /* malloc'd, NUL-terminated; up to 8 MB */
bool storage_write_atomic(const char *path, const void *data, size_t len);
bool storage_is_dir(const char *path);
bool storage_is_file(const char *path);
void storage_mkdirs(const char *path);   /* creates every missing folder along the path */
