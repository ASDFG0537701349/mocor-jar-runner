#ifndef JR_HOST_H
#define JR_HOST_H
#include <stddef.h>
#include <stdint.h>
typedef struct {
    size_t heap_cur, heap_peak, heap_limit, max_alloc, big_allocs; /* big = >= 64 KB */
    uint64_t allocs, frees, alloc_fail, file_reads;
    uint32_t vclock, real_base;
    int virtual_time, quiet;
} HostStats;
extern HostStats g_host;
void host_set_clock(uint32_t vms);
#endif
