/* Lifecycle check for the Solo protocol plugin: load it as Solo does, init and
 * destroy it twice, and unload it.
 *
 * Solo's host dlclose()s a protocol plugin when it is done with it.  Any thread
 * of Mercury's still running then runs in unmapped code and the process dies
 * with SIGSEGV (seen in Solo's rig_service and tci tests, 2026-12-03: the ARQ
 * event loop, still in pthread_cond_wait, because mercury_shutdown() never
 * called arq_shutdown()).  So after each destroy every thread the plugin
 * started must be gone, and a second init in the same process must work (a
 * Solo station can be stopped and started again).
 *
 * Usage: test_unload path/to/libmercury_protocol.so   (make -C solo_plugin check)
 * Exit 0 on success; 1 on a failed check.  A thread left running after the
 * unload kills the process instead (SIGSEGV), which also fails the check. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "solo/protocol_plugin.h"

#if defined(_WIN32)
#include <windows.h>
#include <tlhelp32.h>
/* As Solo's loader does on Windows (core/solo/dynlib.cpp): the plugin's own
 * directory first for the DLLs it needs.  The path must then be absolute. */
static void *dl_open(const char *path)
{
    char full[MAX_PATH];
    if (!GetFullPathNameA(path, sizeof(full), full, NULL))
        return NULL;
    return (void *)LoadLibraryExA(full, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
}
static void *dl_symbol(void *lib, const char *name) { return (void *)GetProcAddress((HMODULE)lib, name); }
static void dl_close(void *lib) { FreeLibrary((HMODULE)lib); }
static const char *dl_error(void)
{
    static char text[64];
    snprintf(text, sizeof(text), "Windows error %lu", (unsigned long)GetLastError());
    return text;
}
static int thread_count(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return -1;
    THREADENTRY32 e = { .dwSize = sizeof(e) };
    int n = 0;
    for (BOOL more = Thread32First(snap, &e); more; more = Thread32Next(snap, &e))
        if (e.th32OwnerProcessID == GetCurrentProcessId())
            n++;
    CloseHandle(snap);
    return n;
}
#else
#include <dlfcn.h>
static void *dl_open(const char *path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
static void *dl_symbol(void *lib, const char *name) { return dlsym(lib, name); }
static void dl_close(void *lib) { dlclose(lib); }
static const char *dl_error(void) { return dlerror(); }
#ifdef __APPLE__
#include <mach/mach.h>
static int thread_count(void)
{
    thread_act_array_t list;
    mach_msg_type_number_t n = 0;
    if (task_threads(mach_task_self(), &list, &n) != KERN_SUCCESS)
        return -1;
    for (mach_msg_type_number_t i = 0; i < n; i++)
        mach_port_deallocate(mach_task_self(), list[i]);
    vm_deallocate(mach_task_self(), (vm_address_t)list, n * sizeof(list[0]));
    return (int)n;
}
#else
#include <dirent.h>
static int thread_count(void)
{
    DIR *d = opendir("/proc/self/task");
    if (!d)
        return -1;
    int n = 0;
    for (struct dirent *e; (e = readdir(d)) != NULL;)
        if (e->d_name[0] != '.')
            n++;
    closedir(d);
    return n;
}
#endif
#endif

/* Threads may take a moment to finish after being joined or told to stop. */
#define SETTLE_US 300000
/* Long enough for a leftover thread's timed wait (the ARQ loop's is 100 ms) to
 * come back into unmapped code after the unload. */
#define AFTER_UNLOAD_US 1000000

static int failures = 0;

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        fprintf(stderr, "usage: %s libmercury_protocol.so\n", argv[0]);
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);  /* a crash must not swallow the lines before it */
    const int before = thread_count();

    void *lib = dl_open(argv[1]);
    if (!lib)
    {
        fprintf(stderr, "cannot load %s: %s\n", argv[1], dl_error());
        return 2;
    }
    SoloProtocolRegisterFn reg = (SoloProtocolRegisterFn)dl_symbol(lib, "solo_protocol_register");
    const SoloProtocolVTable *vt = reg ? reg(SOLO_PROTOCOL_ABI_VERSION) : NULL;
    if (!vt)
    {
        fprintf(stderr, "solo_protocol_register missing or refused ABI v%u\n", SOLO_PROTOCOL_ABI_VERSION);
        return 2;
    }

    const size_t size = vt->state_size();
    SoloProtocolHost host;
    memset(&host, 0, sizeof(host));

    for (int cycle = 1; cycle <= 2; cycle++)
    {
        void *state = calloc(1, size);
        char what[96];
        snprintf(what, sizeof(what), "init, cycle %d", cycle);
        const int rc = vt->init(state, size, &host);
        check(rc == 0, what);
        if (rc == 0)
        {
            /* A second instance in the same process is refused (Mercury's
             * engine is a process singleton); the refusal must leave the first
             * one running and start nothing. */
            void *other = calloc(1, size);
            check(vt->init(other, size, &host) != 0, "a second instance at once is refused");
            free(other);
            vt->destroy(state);
        }
        free(state);
        usleep(SETTLE_US);
        const int after = thread_count();
        snprintf(what, sizeof(what), "no thread left after destroy, cycle %d (%d before, %d after)",
                 cycle, before, after);
        check(after == before, what);
    }

    dl_close(lib);
    usleep(AFTER_UNLOAD_US);
    check(1, "process still alive after unload");
    return failures ? 1 : 0;
}
