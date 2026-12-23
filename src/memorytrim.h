/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef MEMORY_TRIM_H
#define MEMORY_TRIM_H

#include <cstdlib>

#ifdef __GLIBC__
#include <malloc.h>
#endif

/**
 * Gives memory freed in the heap back to the system. glibc keeps it for
 * later, which after closing a large document means hundreds of megabytes.
 */
inline void trimMemory()
{
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

#endif
