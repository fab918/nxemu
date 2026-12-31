// MSVC stand-in for <unistd.h>: the two calls upstream/rt/peanuts_helper.cpp and peanuts_patches.cpp make.
#pragma once

#define _SC_PAGESIZE 30

#ifdef __cplusplus
extern "C" {
#endif
long sysconf(int name);
int usleep(unsigned int usec);
#ifdef __cplusplus
}
#endif
