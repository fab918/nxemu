// MSVC stand-in for <dlfcn.h>: what upstream/rt/shim/shim_r5.cpp uses to load a package's native module.
// Packages ship native modules for Android and Linux only, so on Windows a module never loads; this keeps
// the file building unchanged.
#pragma once

#define RTLD_NOW 2
#define RTLD_LOCAL 0

#ifdef __cplusplus
extern "C" {
#endif
void * dlopen(const char * filename, int flags);
void * dlsym(void * handle, const char * name);
int dlclose(void * handle);
const char * dlerror(void);
#ifdef __cplusplus
}
#endif
