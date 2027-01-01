/* SPDX-License-Identifier: MIT */
#if __STDC_HOSTED__
#include_next <stdlib.h>
#else
/* Only netif_find() needs atoi. The ARM build discards that function. */
int atoi(const char *);
#endif
