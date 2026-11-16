/* Test only: choose 32-bit paging without changing the team's os-cfg.h. */
#ifndef PAGING_BASIC_CONFIG32_H
#define PAGING_BASIC_CONFIG32_H
#include "os-cfg.h"
#undef MM64
#endif
