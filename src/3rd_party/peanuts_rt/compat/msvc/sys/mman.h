// MSVC stand-in for <sys/mman.h>: upstream/rt/peanuts_helper.cpp and peanuts_patches.cpp change page
// protections for a load plan or a manifest patch. NXEmu gives the runtime no code access (PnRtConfig::helper
// stays zero), so both refuse before they reach these; they are here so the files build unchanged.
#pragma once

#include <cstddef>

#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4

#ifdef __cplusplus
extern "C" {
#endif
int mprotect(void * addr, size_t len, int prot);
#ifdef __cplusplus
}
#endif
