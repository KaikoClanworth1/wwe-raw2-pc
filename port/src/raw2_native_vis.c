/**
 * Visibility tests (D3DDevice_BeginVisibilityTest / End / GetResult): how many
 * pixels of what is drawn between the two are really seen. The game asks it
 * about its lights, for their flares.
 *
 * The GPU counts (an occlusion query) and answers some frames later. The game
 * is ready for that: told "not yet" (D3DERR_TESTINCOMPLETE) it keeps the last
 * answer and does not start that test again before it has the new one
 * (sub_0018D1D0), so nothing ever waits. Counts are given in the pixels of the
 * game's own 512x512 picture, whatever it is really drawn at.
 */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "gpu.h"
#include "raw2.h"
#include "raw2_native.h"

#define TESTS 512                      /* the game numbers its tests 0..511 (sub_0018D140) */
#define TESTINCOMPLETE 0x88760828u

typedef struct {
    GpuQuery *q;
    float per;                         /* the game's pixels a counted sample is worth */
    uint32_t count;
    int state;                         /* 0 never made, 1 asked, 2 answered */
    unsigned long at;                  /* the frame it was asked in */
} Test;
static Test s_test[TESTS];
static GpuQuery *s_spare[64];          /* queries whose test has been answered */
static int s_spares;
static GpuQuery *s_open;

static GpuQuery *query(void)
{
    return s_spares ? s_spare[--s_spares] : gpu_query_create(GPU_QUERY_OCCLUSION);
}

static void query_done(GpuQuery *q)
{
    if (!q)
        return;
    if (s_spares < 64)
        s_spare[s_spares++] = q;
    else
        gpu_query_release(q);
}

/* HRESULT BeginVisibilityTest(void) */
void D3DDevice_BeginVisibilityTest_001A4560(void)
{
    if (s_open) {                      /* (a second begin: the first is forgotten, as on the console) */
        gpu_query_end(s_open);
        query_done(s_open);
    }
    if ((s_open = query()) != NULL)
        gpu_query_begin(s_open);
    g_eax = 0;
    g_esp += 4;
}

/* HRESULT EndVisibilityTest(DWORD Index) */
void D3DDevice_EndVisibilityTest_001A4600(void)
{
    uint32_t i = MEM32(g_esp + 4);
    if (s_open)
        gpu_query_end(s_open);
    if (i < TESTS) {
        Test *t = &s_test[i];
        query_done(t->q);              /* (asked again before it was answered) */
        t->q = s_open;
        t->per = raw2_native_pixel_worth();
        t->state = 1;
        t->at = raw2_frame_count();
    } else
        query_done(s_open);
    s_open = NULL;
    g_eax = 0;
    g_esp += 8;
}

/* HRESULT GetVisibilityTestResult(DWORD Index, UINT *pResult, ULONGLONG *pTimeStamp) */
void D3DDevice_GetVisibilityTestResult_001A3D50(void)
{
    static int log = -1;
    uint32_t i = MEM32(g_esp + 4), p = MEM32(g_esp + 8), ts = MEM32(g_esp + 12);
    if (log < 0)
        log = getenv("RAW2_VIS_LOG") != NULL;
    g_eax = 0;
    if (i < TESTS && s_test[i].state == 1) {
        Test *t = &s_test[i];
        uint64_t n[2] = { 0, 0 };
        /* (the count is asked for until it is there; a query lost for a second counts as "seen") */
        if (!t->q || gpu_query_get(t->q, n) || raw2_frame_count() - t->at > 60) {
            t->count = t->q ? (uint32_t)((double)n[0] * t->per + 0.999) : 4096;
            t->state = 2;
            query_done(t->q);
            t->q = NULL;
            if (log)
                fprintf(stderr, "[VIS] %.2f test %u: %llu samples, %u pixels, after %lu frames\n", raw2_frame_seconds(), i,
                        (unsigned long long)n[0], t->count, raw2_frame_count() - t->at);
        } else
            g_eax = TESTINCOMPLETE;
    }
    if (!g_eax) {
        if (p) MEM32(p) = i < TESTS ? s_test[i].count : 0;
        if (ts) { MEM32(ts) = 0; MEM32(ts + 4) = 0; }
    }
    g_esp += 16;
}
