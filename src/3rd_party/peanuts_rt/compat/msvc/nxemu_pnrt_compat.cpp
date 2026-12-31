// Win32 bodies for the POSIX calls of compat/msvc, and defaults for the host functions upstream/
// declares weak (MSVC has no weak symbols: /alternatename gives each a default the host may replace).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "dlfcn.h"
#include "sys/mman.h"
#include "unistd.h"

extern "C" {

void * dlopen(const char * filename, int)
{
    return LoadLibraryA(filename);
}

void * dlsym(void * handle, const char * name)
{
    return reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(handle), name));
}

int dlclose(void * handle)
{
    return FreeLibrary(static_cast<HMODULE>(handle)) ? 0 : -1;
}

const char * dlerror(void)
{
    return "the library could not be loaded";
}

int mprotect(void * addr, size_t len, int prot)
{
    DWORD protect = PAGE_NOACCESS;
    if (prot & PROT_EXEC)
    {
        protect = (prot & PROT_WRITE) ? PAGE_EXECUTE_READWRITE : (prot & PROT_READ) ? PAGE_EXECUTE_READ : PAGE_EXECUTE;
    }
    else if (prot & PROT_WRITE)
    {
        protect = PAGE_READWRITE;
    }
    else if (prot & PROT_READ)
    {
        protect = PAGE_READONLY;
    }
    DWORD old = 0;
    return VirtualProtect(addr, len, protect, &old) ? 0 : -1;
}

long sysconf(int name)
{
    if (name != _SC_PAGESIZE)
    {
        return -1;
    }
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return static_cast<long>(info.dwPageSize);
}

int usleep(unsigned int usec)
{
    Sleep((usec + 999) / 1000);
    return 0;
}

void nxemu_pnrt_clear_cache(void * begin, void * end)
{
    FlushInstructionCache(GetCurrentProcess(), begin, static_cast<char *>(end) - static_cast<char *>(begin));
}

// The weak host functions of upstream/peanuts/rt/shim: no texture readback, no battery, no frame counts and
// no add-on content from the host, as when they are absent from a Peanuts build.
int nxemu_pnrt_no_readback(void) { return 0; }
int nxemu_pnrt_no_readback_submit(const void *) { return 0; }
int nxemu_pnrt_no_power(int *, int *) { return 0; }
void nxemu_pnrt_no_perf_totals(unsigned long long * game_frames, unsigned long long * system_frames, long long * frametime_ns)
{
    *game_frames = 0;
    *system_frames = 0;
    *frametime_ns = 0;
}
int nxemu_pnrt_no_aoc(const char *, int, void *, char * why, size_t why_size)
{
    if (why != nullptr && why_size > 0)
    {
        why[0] = '\0';
    }
    return 0;
}

} // extern "C"

#pragma comment(linker, "/alternatename:vka_rb_available=nxemu_pnrt_no_readback")
#pragma comment(linker, "/alternatename:vka_rb_submit=nxemu_pnrt_no_readback_submit")
#pragma comment(linker, "/alternatename:pn_host_power=nxemu_pnrt_no_power")
#pragma comment(linker, "/alternatename:pn_host_perf_totals=nxemu_pnrt_no_perf_totals")
#pragma comment(linker, "/alternatename:pn_host_aoc_open=nxemu_pnrt_no_aoc")
