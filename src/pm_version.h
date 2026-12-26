/**
 * @file        pm_version.h
 * @brief       The version of pm, written by libNIMA from libnima.yml.
 *
 * Change version: in libnima.yml, not this file. libNIMA writes it again on every
 * install, and its editor whenever it saves libnima.yml.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PM_VERSION_H
#define PM_VERSION_H

#define PM_VERSION_MAJOR      2
#define PM_VERSION_MINOR      0
#define PM_VERSION_PATCH      0

/** The version as one number, for #if PM_VERSION >= PM_VERSION_OF(1, 2, 0). */
#define PM_VERSION_OF(major, minor, patch)  ((major) * 65536UL + (minor) * 256UL + (patch))
#define PM_VERSION            PM_VERSION_OF(PM_VERSION_MAJOR, PM_VERSION_MINOR, PM_VERSION_PATCH)

/** The version as text, such as "1.2.0", made from the three numbers. */
#define PM_VERSION_STRING     PM_VERSION_TEXT(PM_VERSION_MAJOR) "." \
                              PM_VERSION_TEXT(PM_VERSION_MINOR) "." \
                              PM_VERSION_TEXT(PM_VERSION_PATCH)
#define PM_VERSION_TEXT(x)    PM_VERSION_TEXT_(x)
#define PM_VERSION_TEXT_(x)   #x

#endif /* PM_VERSION_H */
