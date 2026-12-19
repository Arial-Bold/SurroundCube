/* dolstub.c - leaving for the launcher does nothing on a PC. */
#include "dolload.h"
#include <stdio.h>
bool dol_check(const char *p, char *e, size_t n) { (void)p; snprintf(e, n, "PC"); return false; }
bool dol_launch(const char *p, char *e, size_t n) { (void)p; snprintf(e, n, "PC"); return false; }
void system_restart(void) {}
int dol_find(const char *r, char (*o)[256], int m) { (void)r; (void)o; (void)m; return 0; }
