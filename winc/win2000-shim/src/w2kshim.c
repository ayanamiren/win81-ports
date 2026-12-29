/* w2kshim.dll — Windows 2000 (NT 5.0) compatibility shim for modern Rust std.
 *
 * Phase 1+2 of the Winc-on-Win2000 port: phase 1 covers the ~31 functions a minimal
 * Rust program imports that Win2000 lacks (SRWLock / ConditionVariable /
 * Fls / InitOnce are the std synchronisation foundation and are really
 * implemented; the rest are equivalent implementations or clean degradations).
 *
 * Delivery: the exe's import table is patched per-function to resolve these
 * names from this DLL instead of kernel32/advapi32/ws2_32/msvcrt
 * (kernel32 is a KnownDLL, so a same-named DLL beside the exe cannot
 * intercept it; see patch_imports.py). Only the import table changes.
 *
 * This DLL itself must only import Win2000 APIs. Build with
 * -D_WIN32_WINNT=0x0500 and audit the imports afterwards.
 */
#define _WIN32_WINNT 0x0500
#define WINVER 0x0500
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <wincrypt.h>
#include <string.h>
#include <stdlib.h>

#define EXPORT __declspec(dllexport)

/* Types the 0x0500 headers do not declare yet. */
typedef int FILE_INFO_BY_HANDLE_CLASS_X;
#define FileBasicInfo 0
#define FileStandardInfo 1
typedef struct {
    LARGE_INTEGER CreationTime, LastAccessTime, LastWriteTime, ChangeTime;
    DWORD FileAttributes;
} FILE_BASIC_INFO_X;
typedef struct {
    LARGE_INTEGER AllocationSize, EndOfFile;
    DWORD NumberOfLinks;
    BOOLEAN DeletePending, Directory;
} FILE_STANDARD_INFO_X;
int __cdecl _snwprintf(wchar_t *, size_t, const wchar_t *, ...);

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static volatile LONG g_init_state = 0; /* 0=none 1=doing 2=done */
static CRITICAL_SECTION g_reg_lock;    /* guards SRW + condvar registries */
static CRITICAL_SECTION g_fls_lock;
static CRITICAL_SECTION g_sub_lock;    /* guards subclass registry (phase 2) */
static DWORD g_fls_tls = TLS_OUT_OF_INDEXES;
static DWORD g_sub_tls = TLS_OUT_OF_INDEXES; /* subclass dispatch frames */

static void shim_init(void)
{
    if (InterlockedCompareExchange(&g_init_state, 1, 0) == 0) {
        InitializeCriticalSection(&g_reg_lock);
        InitializeCriticalSection(&g_fls_lock);
        InitializeCriticalSection(&g_sub_lock);
        g_fls_tls = TlsAlloc();
        g_sub_tls = TlsAlloc();
        InterlockedExchange(&g_init_state, 2);
    } else {
        while (InterlockedCompareExchange(&g_init_state, 2, 2) != 2)
            SwitchToThread();
    }
}

/* ================================================================== */
/* SRWLock                                                             */
/*                                                                     */
/* SRWLOCK is one pointer-sized word, zero-initialised. We keep the   */
/* real state in a registry keyed by the lock's address. Entries are  */
/* reference-counted by threads currently inside an operation and     */
/* freed only when idle (unlocked, no waiters, no refs), so an        */
/* address reused for a new lock never sees stale state.              */
/* Waiters sleep on a manual-reset event and re-check under the       */
/* entry lock; every release broadcasts. Writer preference for        */
/* shared acquisition avoids writer starvation. SRW locks are not     */
/* recursive; neither is this implementation.                         */
/* ================================================================== */

typedef struct SrwEntry {
    void *addr;
    CRITICAL_SECTION cs;
    HANDLE event;          /* manual-reset broadcast */
    DWORD owner;           /* exclusive owner tid, 0 = none */
    int exclusive;
    int shared;
    int writers_waiting;
    int readers_waiting;
    long ref;
    struct SrwEntry *next;
} SrwEntry;

static SrwEntry *g_srw_list = NULL;

static SrwEntry *srw_get(void *addr)
{
    shim_init();
    EnterCriticalSection(&g_reg_lock);
    SrwEntry *e = g_srw_list;
    while (e && e->addr != addr)
        e = e->next;
    if (!e) {
        e = (SrwEntry *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*e));
        e->addr = addr;
        InitializeCriticalSection(&e->cs);
        e->event = CreateEventW(NULL, TRUE, FALSE, NULL);
        e->next = g_srw_list;
        g_srw_list = e;
    }
    e->ref++;
    LeaveCriticalSection(&g_reg_lock);
    return e;
}

static void srw_put(SrwEntry *e)
{
    EnterCriticalSection(&g_reg_lock);
    e->ref--;
    if (e->ref == 0) {
        /* Only free when fully idle; a held lock keeps its entry even
           with no thread inside an operation, so Release finds it. */
        EnterCriticalSection(&e->cs);
        int idle = !e->exclusive && e->shared == 0 &&
                   e->writers_waiting == 0 && e->readers_waiting == 0;
        LeaveCriticalSection(&e->cs);
        if (idle) {
            SrwEntry **link = &g_srw_list;
            while (*link && *link != e)
                link = &(*link)->next;
            if (*link)
                *link = e->next;
            CloseHandle(e->event);
            DeleteCriticalSection(&e->cs);
            HeapFree(GetProcessHeap(), 0, e);
        }
    }
    LeaveCriticalSection(&g_reg_lock);
}

EXPORT VOID WINAPI InitializeSRWLock(PSRWLOCK lock)
{
    if (lock)
        lock->Ptr = NULL;
}

EXPORT VOID WINAPI AcquireSRWLockExclusive(PSRWLOCK lock)
{
    SrwEntry *e = srw_get(lock);
    EnterCriticalSection(&e->cs);
    while (e->exclusive || e->shared > 0) {
        e->writers_waiting++;
        ResetEvent(e->event);
        LeaveCriticalSection(&e->cs);
        WaitForSingleObject(e->event, INFINITE);
        EnterCriticalSection(&e->cs);
        e->writers_waiting--;
    }
    e->exclusive = 1;
    e->owner = GetCurrentThreadId();
    LeaveCriticalSection(&e->cs);
    srw_put(e);
}

EXPORT BOOLEAN WINAPI TryAcquireSRWLockExclusive(PSRWLOCK lock)
{
    SrwEntry *e = srw_get(lock);
    EnterCriticalSection(&e->cs);
    BOOLEAN ok = FALSE;
    if (!e->exclusive && e->shared == 0) {
        e->exclusive = 1;
        e->owner = GetCurrentThreadId();
        ok = TRUE;
    }
    LeaveCriticalSection(&e->cs);
    srw_put(e);
    return ok;
}

EXPORT VOID WINAPI ReleaseSRWLockExclusive(PSRWLOCK lock)
{
    SrwEntry *e = srw_get(lock);
    EnterCriticalSection(&e->cs);
    e->exclusive = 0;
    e->owner = 0;
    SetEvent(e->event);
    LeaveCriticalSection(&e->cs);
    srw_put(e);
}

EXPORT VOID WINAPI AcquireSRWLockShared(PSRWLOCK lock)
{
    SrwEntry *e = srw_get(lock);
    EnterCriticalSection(&e->cs);
    while (e->exclusive || e->writers_waiting > 0) {
        e->readers_waiting++;
        ResetEvent(e->event);
        LeaveCriticalSection(&e->cs);
        WaitForSingleObject(e->event, INFINITE);
        EnterCriticalSection(&e->cs);
        e->readers_waiting--;
    }
    e->shared++;
    LeaveCriticalSection(&e->cs);
    srw_put(e);
}

EXPORT BOOLEAN WINAPI TryAcquireSRWLockShared(PSRWLOCK lock)
{
    SrwEntry *e = srw_get(lock);
    EnterCriticalSection(&e->cs);
    BOOLEAN ok = FALSE;
    if (!e->exclusive) {
        e->shared++;
        ok = TRUE;
    }
    LeaveCriticalSection(&e->cs);
    srw_put(e);
    return ok;
}

EXPORT VOID WINAPI ReleaseSRWLockShared(PSRWLOCK lock)
{
    SrwEntry *e = srw_get(lock);
    EnterCriticalSection(&e->cs);
    if (e->shared > 0)
        e->shared--;
    if (e->shared == 0)
        SetEvent(e->event);
    LeaveCriticalSection(&e->cs);
    srw_put(e);
}

/* ================================================================== */
/* ConditionVariable                                                   */
/*                                                                     */
/* Waiters queue FIFO, each on its own manual-reset event. Sleep      */
/* enqueues *before* releasing the lock, and Wake dequeues under      */
/* the same registry entry lock, so no wakeup can be lost between    */
/* enqueue and wait. Spurious wakeups do not happen (std tolerates    */
/* them anyway). Timeout: the waiter removes itself if still queued; */
/* if a waker already dequeued it, the event is set and the wait      */
/* returns as woken. The lock is always re-acquired before return.   */
/* ================================================================== */

typedef struct CvWaiter {
    HANDLE event;
    int woken;
    struct CvWaiter *next;
} CvWaiter;

typedef struct CvEntry {
    void *addr;
    CvWaiter *head;
    CvWaiter *tail;
    long ref;
    struct CvEntry *next;
} CvEntry;

static CvEntry *g_cv_list = NULL;

static CvEntry *cv_get(void *addr)
{
    shim_init();
    EnterCriticalSection(&g_reg_lock);
    CvEntry *e = g_cv_list;
    while (e && e->addr != addr)
        e = e->next;
    if (!e) {
        e = (CvEntry *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*e));
        e->addr = addr;
        e->next = g_cv_list;
        g_cv_list = e;
    }
    e->ref++;
    LeaveCriticalSection(&g_reg_lock);
    return e;
}

static void cv_put(CvEntry *e)
{
    EnterCriticalSection(&g_reg_lock);
    e->ref--;
    if (e->ref == 0 && !e->head) {
        CvEntry **link = &g_cv_list;
        while (*link && *link != e)
            link = &(*link)->next;
        if (*link)
            *link = e->next;
        HeapFree(GetProcessHeap(), 0, e);
    }
    LeaveCriticalSection(&g_reg_lock);
}

EXPORT VOID WINAPI InitializeConditionVariable(PCONDITION_VARIABLE cv)
{
    if (cv)
        cv->Ptr = NULL;
}

/* Enqueue and return the waiter node; caller then releases its lock. */
static CvWaiter *cv_enqueue(CvEntry *e)
{
    CvWaiter *w = (CvWaiter *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*w));
    w->event = CreateEventW(NULL, TRUE, FALSE, NULL);
    EnterCriticalSection(&g_reg_lock);
    if (e->tail)
        e->tail->next = w;
    else
        e->head = w;
    e->tail = w;
    LeaveCriticalSection(&g_reg_lock);
    return w;
}

/* Wait for wake/timeout; returns TRUE if woken. Node is freed here. */
static BOOL cv_wait(CvEntry *e, CvWaiter *w, DWORD ms)
{
    DWORD r = WaitForSingleObject(w->event, ms);
    EnterCriticalSection(&g_reg_lock);
    if (!w->woken) {
        /* Still queued (timeout): unlink so no waker touches it. */
        CvWaiter **link = &e->head;
        CvWaiter *prev = NULL;
        while (*link && *link != w) {
            prev = *link;
            link = &(*link)->next;
        }
        if (*link) {
            *link = w->next;
            if (e->tail == w)
                e->tail = prev;
        }
    }
    int woken = w->woken;
    LeaveCriticalSection(&g_reg_lock);
    CloseHandle(w->event);
    HeapFree(GetProcessHeap(), 0, w);
    if (woken || r == WAIT_OBJECT_0)
        return TRUE;
    SetLastError(ERROR_TIMEOUT);
    return FALSE;
}

EXPORT BOOL WINAPI SleepConditionVariableSRW(PCONDITION_VARIABLE cv,
                                             PSRWLOCK lock, DWORD ms, ULONG flags)
{
    CvEntry *e = cv_get(cv);
    CvWaiter *w = cv_enqueue(e);
    if (flags & CONDITION_VARIABLE_LOCKMODE_SHARED)
        ReleaseSRWLockShared(lock);
    else
        ReleaseSRWLockExclusive(lock);
    BOOL ok = cv_wait(e, w, ms);
    DWORD err = GetLastError();
    if (flags & CONDITION_VARIABLE_LOCKMODE_SHARED)
        AcquireSRWLockShared(lock);
    else
        AcquireSRWLockExclusive(lock);
    cv_put(e);
    if (!ok)
        SetLastError(err);
    return ok;
}

EXPORT BOOL WINAPI SleepConditionVariableCS(PCONDITION_VARIABLE cv,
                                            PCRITICAL_SECTION cs, DWORD ms)
{
    CvEntry *e = cv_get(cv);
    CvWaiter *w = cv_enqueue(e);
    LeaveCriticalSection(cs);
    BOOL ok = cv_wait(e, w, ms);
    DWORD err = GetLastError();
    EnterCriticalSection(cs);
    cv_put(e);
    if (!ok)
        SetLastError(err);
    return ok;
}

static void cv_wake(void *addr, int all)
{
    CvEntry *e = cv_get(addr);
    EnterCriticalSection(&g_reg_lock);
    while (e->head) {
        CvWaiter *w = e->head;
        e->head = w->next;
        if (!e->head)
            e->tail = NULL;
        w->woken = 1;
        /* Set under the lock: waiter closes the event only after
           re-acquiring it, so the handle stays valid. */
        SetEvent(w->event);
        if (!all)
            break;
    }
    LeaveCriticalSection(&g_reg_lock);
    cv_put(e);
}

EXPORT VOID WINAPI WakeConditionVariable(PCONDITION_VARIABLE cv)
{
    cv_wake(cv, 0);
}

EXPORT VOID WINAPI WakeAllConditionVariable(PCONDITION_VARIABLE cv)
{
    cv_wake(cv, 1);
}

/* ================================================================== */
/* WaitOnAddress / WakeByAddress* (Win8; same bucket design as the   */
/* win7 synch shim, included for newer std parking-lot paths)         */
/* ================================================================== */

#define WA_BUCKETS 64
typedef struct WaWaiter {
    const void *address;
    HANDLE event;
    int woken;
    struct WaWaiter *next;
} WaWaiter;
static CRITICAL_SECTION g_wa_locks[WA_BUCKETS];
static WaWaiter *g_wa_waiters[WA_BUCKETS];
static volatile LONG g_wa_ready = 0;

static void wa_init(void)
{
    if (InterlockedCompareExchange(&g_wa_ready, 1, 0) == 0) {
        for (int i = 0; i < WA_BUCKETS; i++)
            InitializeCriticalSection(&g_wa_locks[i]);
        InterlockedExchange(&g_wa_ready, 2);
    } else {
        while (InterlockedCompareExchange(&g_wa_ready, 2, 2) != 2)
            SwitchToThread();
    }
}

static unsigned wa_bucket(const void *address)
{
    ULONG_PTR v = (ULONG_PTR)address >> 4;
    v ^= v >> 16;
    return (unsigned)(v & (WA_BUCKETS - 1));
}

EXPORT BOOL WINAPI WaitOnAddress(volatile VOID *address, PVOID compare,
                                 SIZE_T size, DWORD ms)
{
    if (!address || !compare || (size != 1 && size != 2 && size != 4 && size != 8)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    wa_init();
    unsigned b = wa_bucket(address);
    EnterCriticalSection(&g_wa_locks[b]);
    if (memcmp((const void *)address, compare, size) != 0) {
        LeaveCriticalSection(&g_wa_locks[b]);
        return TRUE;
    }
    if (ms == 0) {
        LeaveCriticalSection(&g_wa_locks[b]);
        SetLastError(ERROR_TIMEOUT);
        return FALSE;
    }
    WaWaiter waiter;
    waiter.address = address;
    waiter.woken = 0;
    waiter.event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!waiter.event) {
        LeaveCriticalSection(&g_wa_locks[b]);
        return FALSE;
    }
    waiter.next = g_wa_waiters[b];
    g_wa_waiters[b] = &waiter;
    LeaveCriticalSection(&g_wa_locks[b]);
    DWORD r = WaitForSingleObject(waiter.event, ms);
    EnterCriticalSection(&g_wa_locks[b]);
    if (!waiter.woken) {
        WaWaiter **link = &g_wa_waiters[b];
        while (*link && *link != &waiter)
            link = &(*link)->next;
        if (*link)
            *link = waiter.next;
    }
    int woken = waiter.woken;
    LeaveCriticalSection(&g_wa_locks[b]);
    CloseHandle(waiter.event);
    if (woken || r == WAIT_OBJECT_0)
        return TRUE;
    if (r == WAIT_TIMEOUT)
        SetLastError(ERROR_TIMEOUT);
    return FALSE;
}

static void wa_wake(const void *address, int all)
{
    if (!address)
        return;
    wa_init();
    unsigned b = wa_bucket(address);
    EnterCriticalSection(&g_wa_locks[b]);
    WaWaiter **link = &g_wa_waiters[b];
    while (*link) {
        WaWaiter *w = *link;
        if (w->address == address) {
            *link = w->next;
            w->woken = 1;
            SetEvent(w->event);
            if (!all)
                break;
        } else {
            link = &w->next;
        }
    }
    LeaveCriticalSection(&g_wa_locks[b]);
}

EXPORT VOID WINAPI WakeByAddressSingle(PVOID address) { wa_wake(address, 0); }
EXPORT VOID WINAPI WakeByAddressAll(PVOID address) { wa_wake(address, 1); }

/* ================================================================== */
/* FLS (fiber-local storage; std thread_local destructors ride on it) */
/*                                                                     */
/* Slots are global; values are per-thread (one TLS slot holds a      */
/* per-thread array). The destructor callback runs from this DLL's    */
/* DLL_THREAD_DETACH, which is how thread exit reaches us on Win2000. */
/* Generation counters stop a freed-and-reallocated slot from         */
/* resurrecting another thread's stale value.                         */
/* ================================================================== */

#define FLS_SLOTS 256
typedef VOID (WINAPI *PFLS_CALLBACK)(PVOID);
typedef struct {
    volatile LONG used;
    PFLS_CALLBACK callback;
    volatile LONG generation;
} FlsSlot;
static FlsSlot g_fls_slots[FLS_SLOTS];

typedef struct {
    void *value;
    LONG generation;
    PFLS_CALLBACK callback;
} FlsValue;

static FlsValue *fls_thread_values(int create)
{
    shim_init();
    if (g_fls_tls == TLS_OUT_OF_INDEXES)
        return NULL;
    FlsValue *vals = (FlsValue *)TlsGetValue(g_fls_tls);
    if (!vals && create) {
        vals = (FlsValue *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                     sizeof(FlsValue) * FLS_SLOTS);
        if (vals)
            TlsSetValue(g_fls_tls, vals);
    }
    return vals;
}

EXPORT DWORD WINAPI FlsAlloc(PFLS_CALLBACK callback)
{
    shim_init();
    EnterCriticalSection(&g_fls_lock);
    for (DWORD i = 0; i < FLS_SLOTS; i++) {
        if (!g_fls_slots[i].used) {
            g_fls_slots[i].used = 1;
            g_fls_slots[i].callback = callback;
            g_fls_slots[i].generation++;
            LeaveCriticalSection(&g_fls_lock);
            return i;
        }
    }
    LeaveCriticalSection(&g_fls_lock);
    SetLastError(ERROR_NO_MORE_ITEMS);
    return FLS_OUT_OF_INDEXES;
}

EXPORT BOOL WINAPI FlsFree(DWORD index)
{
    if (index >= FLS_SLOTS) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    shim_init();
    EnterCriticalSection(&g_fls_lock);
    PFLS_CALLBACK cb = g_fls_slots[index].callback;
    g_fls_slots[index].used = 0;
    g_fls_slots[index].callback = NULL;
    g_fls_slots[index].generation++;
    LeaveCriticalSection(&g_fls_lock);
    FlsValue *vals = fls_thread_values(0);
    if (vals && vals[index].value) {
        void *v = vals[index].value;
        vals[index].value = NULL;
        if (cb)
            cb(v);
    }
    return TRUE;
}

EXPORT BOOL WINAPI FlsSetValue(DWORD index, PVOID value)
{
    if (index >= FLS_SLOTS) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    FlsValue *vals = fls_thread_values(1);
    if (!vals) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    EnterCriticalSection(&g_fls_lock);
    LONG gen = g_fls_slots[index].generation;
    PFLS_CALLBACK cb = g_fls_slots[index].callback;
    LeaveCriticalSection(&g_fls_lock);
    if (vals[index].value && vals[index].generation != gen && vals[index].callback)
        vals[index].callback(vals[index].value); /* stale from freed slot */
    vals[index].value = value;
    vals[index].generation = gen;
    vals[index].callback = cb;
    return TRUE;
}

EXPORT PVOID WINAPI FlsGetValue(DWORD index)
{
    if (index >= FLS_SLOTS) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    FlsValue *vals = fls_thread_values(0);
    if (!vals)
        return NULL;
    if (vals[index].generation != g_fls_slots[index].generation)
        return NULL;
    return vals[index].value;
}

/* Called from DllMain on thread exit. */
static void fls_thread_detach(void)
{
    if (g_fls_tls == TLS_OUT_OF_INDEXES)
        return;
    FlsValue *vals = (FlsValue *)TlsGetValue(g_fls_tls);
    if (!vals)
        return;
    TlsSetValue(g_fls_tls, NULL);
    for (int i = 0; i < FLS_SLOTS; i++) {
        if (vals[i].value && vals[i].callback &&
            vals[i].generation == g_fls_slots[i].generation)
            vals[i].callback(vals[i].value);
    }
    HeapFree(GetProcessHeap(), 0, vals);
}

/* ================================================================== */
/* InitOnce                                                            */
/* State in INIT_ONCE.Ptr: NULL=uninit, 1=in-progress, (ctx|2)=done.  */
/* Waiters poll; initialisation is short and rare.                    */
/* ================================================================== */

#define IO_IN_PROGRESS ((void *)1)
#define IO_DONE_BIT ((ULONG_PTR)2)

EXPORT VOID WINAPI InitOnceInitialize(PINIT_ONCE once)
{
    if (once)
        once->Ptr = NULL;
}

EXPORT BOOL WINAPI InitOnceBeginInitialize(PINIT_ONCE once, DWORD flags,
                                           PBOOL pending, LPVOID *context)
{
    if (!once || !pending) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    for (;;) {
        void *cur = once->Ptr;
        if ((ULONG_PTR)cur & IO_DONE_BIT) {
            *pending = FALSE;
            if (context)
                *context = (void *)((ULONG_PTR)cur & ~IO_DONE_BIT);
            return TRUE;
        }
        if (cur == IO_IN_PROGRESS) {
            if (flags & INIT_ONCE_CHECK_ONLY) {
                *pending = TRUE;
                return TRUE;
            }
            Sleep(1);
            continue;
        }
        if (InterlockedCompareExchangePointer(&once->Ptr, IO_IN_PROGRESS, NULL) == NULL) {
            *pending = TRUE;
            return TRUE;
        }
    }
}

EXPORT BOOL WINAPI InitOnceComplete(PINIT_ONCE once, DWORD flags, LPVOID context)
{
    if (!once) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (flags & INIT_ONCE_INIT_FAILED) {
        InterlockedExchangePointer(&once->Ptr, NULL);
    } else {
        void *done = (void *)(((ULONG_PTR)context & ~IO_DONE_BIT) | IO_DONE_BIT);
        InterlockedExchangePointer(&once->Ptr, done);
    }
    return TRUE;
}

typedef BOOL (WINAPI *PINIT_ONCE_FN)(PINIT_ONCE, PVOID, PVOID *);
EXPORT BOOL WINAPI InitOnceExecuteOnce(PINIT_ONCE once, PINIT_ONCE_FN fn,
                                       PVOID param, LPVOID *context)
{
    BOOL pending = FALSE;
    if (!InitOnceBeginInitialize(once, 0, &pending, context))
        return FALSE;
    if (!pending)
        return TRUE;
    BOOL ok = fn(once, param, context);
    InitOnceComplete(once, ok ? 0 : INIT_ONCE_INIT_FAILED,
                     context ? *context : NULL);
    return ok;
}

/* ================================================================== */
/* Time                                                                */
/* ================================================================== */

EXPORT ULONGLONG WINAPI GetTickCount64(void)
{
    static volatile LONG lock = 0;
    static LONGLONG freq = 0;
    static ULONGLONG base_tick = 0;
    static LONGLONG base_qpc = 0;
    LARGE_INTEGER qpc;
    if (!QueryPerformanceCounter(&qpc))
        return GetTickCount();
    while (InterlockedCompareExchange(&lock, 1, 0) != 0)
        SwitchToThread();
    if (!freq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        freq = f.QuadPart;
        base_tick = GetTickCount();
        base_qpc = qpc.QuadPart;
    }
    ULONGLONG elapsed_ms = freq
        ? (ULONGLONG)(((qpc.QuadPart - base_qpc) * 1000) / freq) : 0;
    ULONGLONG result = base_tick + elapsed_ms;
    InterlockedExchange(&lock, 0);
    return result;
}

EXPORT VOID WINAPI GetSystemTimePreciseAsFileTime(LPFILETIME out)
{
    if (!out)
        return;
    static volatile LONG lock = 0;
    static ULONGLONG anchor_ft = 0;
    static LONGLONG anchor_qpc = 0;
    static LONGLONG freq = 0;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULONGLONG wall = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    LARGE_INTEGER qpc;
    if (!QueryPerformanceCounter(&qpc)) {
        out->dwLowDateTime = ft.dwLowDateTime;
        out->dwHighDateTime = ft.dwHighDateTime;
        return;
    }
    while (InterlockedCompareExchange(&lock, 1, 0) != 0)
        SwitchToThread();
    if (!freq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        freq = f.QuadPart;
    }
    LONGLONG elapsed = qpc.QuadPart - anchor_qpc;
    ULONGLONG result;
    if (!anchor_ft || elapsed < 0 || (freq && elapsed > freq)) {
        anchor_ft = wall;
        anchor_qpc = qpc.QuadPart;
        result = wall;
    } else {
        result = anchor_ft + (ULONGLONG)((elapsed * 10000000LL) / freq);
        if (wall > result + 10000000ULL || result > wall + 10000000ULL) {
            anchor_ft = wall;
            anchor_qpc = qpc.QuadPart;
            result = wall;
        }
    }
    InterlockedExchange(&lock, 0);
    out->dwLowDateTime = (DWORD)result;
    out->dwHighDateTime = (DWORD)(result >> 32);
}

/* ================================================================== */
/* Random: SystemFunction036 (RtlGenRandom, XP+) / ProcessPrng       */
/* Win2000 route is CryptoAPI CryptGenRandom.                         */
/* ================================================================== */

static BOOL fill_random(void *buf, ULONG len)
{
    /* Cache the provider: acquiring per call is slow and, observed on
       Win2000 in QEMU, CryptAcquireContextW with CRYPT_SILENT can
       block. Plain CRYPT_VERIFYCONTEXT, acquired once. */
    static HCRYPTPROV prov = 0;
    static volatile LONG prov_state = 0; /* 0=none 1=doing 2=done 3=failed */
    if (InterlockedCompareExchange(&prov_state, 1, 0) == 0) {
        HCRYPTPROV p = 0;
        if (CryptAcquireContextW(&p, NULL, NULL, PROV_RSA_FULL,
                                 CRYPT_VERIFYCONTEXT)) {
            prov = p;
            InterlockedExchange(&prov_state, 2);
        } else {
            InterlockedExchange(&prov_state, 3);
        }
    } else {
        while (InterlockedCompareExchange(&prov_state, 2, 2) == 1)
            SwitchToThread();
    }
    if (prov_state == 2 && prov) {
        static CRITICAL_SECTION prov_lock;
        static volatile LONG prov_lock_ready = 0;
        if (InterlockedCompareExchange(&prov_lock_ready, 1, 0) == 0) {
            InitializeCriticalSection(&prov_lock);
            InterlockedExchange(&prov_lock_ready, 2);
        } else {
            while (InterlockedCompareExchange(&prov_lock_ready, 2, 2) != 2)
                SwitchToThread();
        }
        EnterCriticalSection(&prov_lock);
        BOOL ok = CryptGenRandom(prov, len, (BYTE *)buf);
        LeaveCriticalSection(&prov_lock);
        if (ok)
            return TRUE;
    }
    /* Fallback: xorshift seeded from QPC/pid/tid/tick. Last resort. */
    static volatile LONG counter = 0;
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    ULONGLONG s = (ULONGLONG)qpc.QuadPart ^ ((ULONGLONG)GetCurrentProcessId() << 32) ^
                  GetCurrentThreadId() ^ GetTickCount() ^
                  ((ULONGLONG)InterlockedIncrement(&counter) << 48);
    if (!s)
        s = 0x9E3779B97F4A7C15ULL;
    BYTE *p = (BYTE *)buf;
    for (ULONG i = 0; i < len; i++) {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        p[i] = (BYTE)(s >> 56);
    }
    return TRUE;
}

EXPORT BOOLEAN WINAPI SystemFunction036(PVOID buf, ULONG len)
{
    return fill_random(buf, len) ? TRUE : FALSE;
}

EXPORT BOOL WINAPI ProcessPrng(PBYTE buf, SIZE_T len)
{
    return fill_random(buf, (ULONG)len);
}

/* ================================================================== */
/* File / process helpers                                              */
/* ================================================================== */

typedef struct { union { LONG Status; void *Pointer; }; ULONG_PTR Information; } IO_STATUS_BLOCK;
typedef LONG (NTAPI *PFN_NtSetInformationFile)(HANDLE, IO_STATUS_BLOCK *, void *, ULONG, ULONG);
typedef ULONG (NTAPI *PFN_RtlNtStatusToDosError)(LONG);

EXPORT BOOL WINAPI SetFileInformationByHandle(HANDLE h, FILE_INFO_BY_HANDLE_CLASS_X cls,
                                              LPVOID info, DWORD size)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    PFN_NtSetInformationFile nt =
        (PFN_NtSetInformationFile)GetProcAddress(ntdll, "NtSetInformationFile");
    PFN_RtlNtStatusToDosError conv =
        (PFN_RtlNtStatusToDosError)GetProcAddress(ntdll, "RtlNtStatusToDosError");
    if (!nt) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    static const ULONG map[] = {4, 5, 6, 10, 13, 19, 20, 43, 52};
    if ((ULONG)cls >= sizeof(map) / sizeof(map[0])) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    IO_STATUS_BLOCK iosb;
    iosb.Status = 0;
    iosb.Information = 0;
    LONG status = nt(h, &iosb, info, size, map[cls]);
    if (status < 0) {
        SetLastError(conv ? conv(status) : ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return TRUE;
}

EXPORT BOOL WINAPI GetFileInformationByHandleEx(HANDLE h, FILE_INFO_BY_HANDLE_CLASS_X cls,
                                                LPVOID info, DWORD size)
{
    BY_HANDLE_FILE_INFORMATION bh;
    if (!GetFileInformationByHandle(h, &bh))
        return FALSE;
    if (cls == FileBasicInfo) {
        if (size < sizeof(FILE_BASIC_INFO_X)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        FILE_BASIC_INFO_X *b = (FILE_BASIC_INFO_X *)info;
        b->CreationTime.QuadPart =
            ((LONGLONG)bh.ftCreationTime.dwHighDateTime << 32) | bh.ftCreationTime.dwLowDateTime;
        b->LastAccessTime.QuadPart =
            ((LONGLONG)bh.ftLastAccessTime.dwHighDateTime << 32) | bh.ftLastAccessTime.dwLowDateTime;
        b->LastWriteTime.QuadPart =
            ((LONGLONG)bh.ftLastWriteTime.dwHighDateTime << 32) | bh.ftLastWriteTime.dwLowDateTime;
        b->ChangeTime = b->LastWriteTime;
        b->FileAttributes = bh.dwFileAttributes;
        return TRUE;
    }
    if (cls == FileStandardInfo) {
        if (size < sizeof(FILE_STANDARD_INFO_X)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        FILE_STANDARD_INFO_X *s = (FILE_STANDARD_INFO_X *)info;
        s->AllocationSize.QuadPart =
            ((LONGLONG)bh.nFileSizeHigh << 32) | bh.nFileSizeLow;
        s->EndOfFile = s->AllocationSize;
        s->NumberOfLinks = bh.nNumberOfLinks;
        s->DeletePending = FALSE;
        s->Directory = (bh.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        return TRUE;
    }
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/* GetFinalPathNameByHandleW via NtQueryObject(ObjectNameInformation),
   translating \Device\HarddiskVolumeN to a drive letter. */
typedef LONG (NTAPI *PFN_NtQueryObject)(HANDLE, ULONG, void *, ULONG, ULONG *);
typedef struct {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
} UNICODE_STRING_X;

EXPORT DWORD WINAPI GetFinalPathNameByHandleW(HANDLE h, LPWSTR path, DWORD len, DWORD flags)
{
    (void)flags;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    PFN_NtQueryObject query =
        (PFN_NtQueryObject)GetProcAddress(ntdll, "NtQueryObject");
    if (!query) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return 0;
    }
    BYTE buf[4096];
    ULONG need = 0;
    LONG status = query(h, 1 /*ObjectNameInformation*/, buf, sizeof(buf), &need);
    if (status < 0) {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    UNICODE_STRING_X *us = (UNICODE_STRING_X *)buf;
    if (!us->Buffer || us->Length == 0) {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    /* us->Buffer points inside buf; copy to a local wide string. */
    WCHAR ntpath[1024];
    DWORD nchars = us->Length / sizeof(WCHAR);
    if (nchars >= 1024)
        nchars = 1023;
    memcpy(ntpath, us->Buffer, nchars * sizeof(WCHAR));
    ntpath[nchars] = 0;

    /* Try each drive letter: QueryDosDevice gives \Device\HarddiskVolumeN */
    WCHAR result[1024];
    result[0] = 0;
    for (WCHAR drive = L'A'; drive <= L'Z'; drive++) {
        WCHAR dev[3] = {drive, L':', 0};
        WCHAR target[512];
        if (!QueryDosDeviceW(dev, target, 512))
            continue;
        DWORD tlen = (DWORD)wcslen(target);
        if (_wcsnicmp(ntpath, target, tlen) == 0 &&
            (ntpath[tlen] == L'\\' || ntpath[tlen] == 0)) {
            _snwprintf(result, 1024, L"%s%s", dev, ntpath + tlen);
            break;
        }
    }
    if (!result[0])
        _snwprintf(result, 1024, L"%s", ntpath);
    DWORD rlen = (DWORD)wcslen(result);
    if (path && len > rlen)
        memcpy(path, result, (rlen + 1) * sizeof(WCHAR));
    return rlen;
}

typedef LONG (NTAPI *PFN_NtQueryInformationProcess)(HANDLE, ULONG, void *, ULONG, ULONG *);
EXPORT DWORD WINAPI GetProcessId(HANDLE process)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    PFN_NtQueryInformationProcess query =
        (PFN_NtQueryInformationProcess)GetProcAddress(ntdll, "NtQueryInformationProcess");
    if (!query)
        return 0;
    struct {
        LONG ExitStatus;
        void *PebBaseAddress;
        ULONG_PTR AffinityMask;
        LONG BasePriority;
        ULONG_PTR UniqueProcessId;
        ULONG_PTR InheritedFromUniqueProcessId;
    } info;
    LONG status = query(process, 0 /*ProcessBasicInformation*/, &info, sizeof(info), NULL);
    if (status < 0)
        return 0;
    return (DWORD)info.UniqueProcessId;
}

EXPORT BOOL WINAPI GetModuleHandleExW(DWORD flags, LPCWSTR name, HMODULE *out)
{
    if (!out) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *out = NULL;
    HMODULE mod = NULL;
    if (flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((LPCVOID)name, &mbi, sizeof(mbi)) || !mbi.AllocationBase) {
            SetLastError(ERROR_MOD_NOT_FOUND);
            return FALSE;
        }
        mod = (HMODULE)mbi.AllocationBase;
    } else {
        mod = GetModuleHandleW(name);
        if (!mod)
            return FALSE;
    }
    if (!(flags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT)) {
        WCHAR path[MAX_PATH];
        if (GetModuleFileNameW(mod, path, MAX_PATH))
            LoadLibraryW(path); /* bump refcount; PIN also just keeps it */
    }
    *out = mod;
    return TRUE;
}

/* ================================================================== */
/* Degradations / equivalents                                          */
/* ================================================================== */

EXPORT PVOID WINAPI AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER fn)
{
    (void)first; (void)fn;
    /* Win2000 kernel has no VEH. std treats NULL as "no handler";
       stack-overflow guard recovery degrades, normal running is fine. */
    return NULL;
}

EXPORT ULONG WINAPI RemoveVectoredExceptionHandler(PVOID handle)
{
    (void)handle;
    return 0;
}

EXPORT int WINAPI CompareStringOrdinal(LPCWSTR a, int alen, LPCWSTR b, int blen,
                                       BOOL ignore_case)
{
    if (alen < 0)
        alen = (int)wcslen(a);
    if (blen < 0)
        blen = (int)wcslen(b);
    int n = alen < blen ? alen : blen;
    for (int i = 0; i < n; i++) {
        WCHAR ca = a[i], cb = b[i];
        if (ignore_case) {
            ca = (WCHAR)(ULONG_PTR)CharUpperW((LPWSTR)(ULONG_PTR)ca);
            cb = (WCHAR)(ULONG_PTR)CharUpperW((LPWSTR)(ULONG_PTR)cb);
        }
        if (ca != cb)
            return ca < cb ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
    }
    if (alen == blen)
        return CSTR_EQUAL;
    return alen < blen ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
}

EXPORT BOOLEAN WINAPI CreateSymbolicLinkW(LPCWSTR link, LPCWSTR target, DWORD flags)
{
    (void)link; (void)target; (void)flags;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

EXPORT HANDLE WINAPI CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES sa, LPCWSTR name,
                                            DWORD flags, DWORD access)
{
    (void)access;
    /* CREATE_WAITABLE_TIMER_MANUAL_RESET = 1; high-resolution flag dropped. */
    return CreateWaitableTimerW(sa, (flags & 1) != 0, name);
}

EXPORT BOOL WINAPI InitializeProcThreadAttributeList(LPPROC_THREAD_ATTRIBUTE_LIST list,
                                                     DWORD count, DWORD flags, PSIZE_T size)
{
    (void)list; (void)count; (void)flags;
    /* Report unsupported so std falls back to a plain STARTUPINFOW
       instead of handing Win2000 an EXTENDED_STARTUPINFO it rejects.
       If a future std does not fall back, Command::spawn is the
       canary in the phase-1 verification program. */
    if (size)
        *size = 0;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

EXPORT BOOL WINAPI UpdateProcThreadAttribute(LPPROC_THREAD_ATTRIBUTE_LIST list,
                                             DWORD flags, DWORD_PTR attr, PVOID value,
                                             SIZE_T size, PVOID prev, PSIZE_T ret)
{
    (void)list; (void)flags; (void)attr; (void)value; (void)size; (void)prev; (void)ret;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

EXPORT VOID WINAPI DeleteProcThreadAttributeList(LPPROC_THREAD_ATTRIBUTE_LIST list)
{
    (void)list;
}

EXPORT BOOL WINAPI IsThreadAFiber(void)
{
    return FALSE;
}

EXPORT BOOL WINAPI SetThreadStackGuarantee(PULONG size)
{
    if (size)
        *size = 0;
    return TRUE;
}

EXPORT BOOL WINAPI CancelIoEx(HANDLE file, LPOVERLAPPED overlapped)
{
    (void)overlapped;
    return CancelIo(file);
}

EXPORT BOOL WINAPI CancelSynchronousIo(HANDLE thread)
{
    (void)thread;
    SetLastError(ERROR_NOT_FOUND);
    return FALSE;
}

EXPORT BOOL WINAPI AttachConsole(DWORD pid)
{
    (void)pid;
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}

EXPORT BOOL WINAPI GetNamedPipeClientProcessId(HANDLE pipe, PULONG pid)
{
    (void)pipe; (void)pid;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

EXPORT BOOL WINAPI GetNamedPipeServerProcessId(HANDLE pipe, PULONG pid)
{
    (void)pipe; (void)pid;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

EXPORT BOOL WINAPI SystemTimeToTzSpecificLocalTime(const TIME_ZONE_INFORMATION *tz,
                                                   const SYSTEMTIME *utc, LPSYSTEMTIME local)
{
    (void)tz; /* approximate with the system zone */
    FILETIME ft, lft;
    if (!SystemTimeToFileTime(utc, &ft))
        return FALSE;
    if (!FileTimeToLocalFileTime(&ft, &lft))
        return FALSE;
    return FileTimeToSystemTime(&lft, local);
}

/* RtlCaptureContext (kernel32 export is XP+; ntdll has it earlier but
   std imports it from kernel32). Capture the integer registers std's
   backtrace walker needs. i386 CONTEXT offsets are ABI-stable. */
#ifdef __i386__
__declspec(naked) EXPORT VOID WINAPI RtlCaptureContext(PCONTEXT ctx)
{
    __asm__ volatile(
        "movl 4(%esp), %eax\n\t"      /* ctx */
        "movl %ebx, 0xA4(%eax)\n\t"   /* Ebx */
        "movl %esi, 0xA0(%eax)\n\t"   /* Esi */
        "movl %edi, 0x9C(%eax)\n\t"   /* Edi */
        "movl %edx, 0x98(%eax)\n\t"   /* Edx */
        "movl %ecx, 0xAC(%eax)\n\t"   /* Ecx */
        "movl %ebp, 0xB4(%eax)\n\t"   /* Ebp */
        "movl (%esp), %ecx\n\t"       /* return address */
        "movl %ecx, 0xB8(%eax)\n\t"   /* Eip */
        "leal 8(%esp), %ecx\n\t"      /* Esp after return (arg popped by ret 4) */
        "movl %ecx, 0xC4(%eax)\n\t"   /* Esp */
        "pushfl\n\t"
        "popl %ecx\n\t"
        "movl %ecx, 0xC0(%eax)\n\t"   /* EFlags */
        "movl $0, 0xB0(%eax)\n\t"     /* Eax = 0 (as if just returned) */
        "movl $0x10007, 0(%eax)\n\t"  /* ContextFlags = CONTEXT_FULL-ish */
        "ret $4\n\t");
}
#else
EXPORT VOID WINAPI RtlCaptureContext(PCONTEXT ctx)
{
    if (ctx)
        memset(ctx, 0, sizeof(*ctx));
}
#endif

/* _setjmp3 (msvcrt XP+): MinGW CRT startup references it. Forward to
   the Win2000 msvcrt _setjmp; the extra SEH arguments are dropped, so
   longjmp does not unwind SEH frames — acceptable for std. */
extern int __cdecl _setjmp(void *env);
EXPORT int __cdecl _setjmp3(void *env, int nargs, ...)
{
    (void)nargs;
    return _setjmp(env);
}

/* _strtoi64 family (msvcrt XP+): MinGW's strtoll/wcstoll map onto
   these; winpty-agent imports _strtoi64. Win2000 msvcrt has none of
   them, so parse manually with saturation on overflow. */
static unsigned __int64 parse_u64(const char *s, char **end, int base,
                                  int *negative)
{
    const char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\v' ||
           *p == '\f' || *p == '\r')
        p++;
    *negative = 0;
    if (*p == '+' || *p == '-') {
        *negative = (*p == '-');
        p++;
    }
    if ((base == 0 || base == 16) && p[0] == '0' &&
        (p[1] == 'x' || p[1] == 'X')) {
        base = 16;
        p += 2;
    } else if (base == 0) {
        base = (p[0] == '0') ? 8 : 10;
    }
    unsigned __int64 value = 0;
    int any = 0, overflow = 0;
    for (;; p++) {
        int digit;
        if (*p >= '0' && *p <= '9')
            digit = *p - '0';
        else if (*p >= 'a' && *p <= 'z')
            digit = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'Z')
            digit = *p - 'A' + 10;
        else
            break;
        if (digit >= base)
            break;
        any = 1;
        if (value > (~(unsigned __int64)0 - (unsigned)digit) /
                        (unsigned)base)
            overflow = 1;
        else
            value = value * (unsigned)base + (unsigned)digit;
    }
    if (end)
        *end = (char *)(any ? p : s);
    return overflow ? ~(unsigned __int64)0 : value;
}

EXPORT __int64 __cdecl _strtoi64(const char *s, char **end, int base)
{
    int negative;
    unsigned __int64 value = parse_u64(s, end, base, &negative);
    const unsigned __int64 limit =
        negative ? (unsigned __int64)0x8000000000000000ULL
                 : (unsigned __int64)0x7fffffffffffffffULL;
    if (value > limit)
        value = limit;
    return negative ? -(__int64)value : (__int64)value;
}

EXPORT unsigned __int64 __cdecl _strtoui64(const char *s, char **end,
                                           int base)
{
    int negative;
    unsigned __int64 value = parse_u64(s, end, base, &negative);
    return negative ? (unsigned __int64)(-(__int64)value) : value;
}

EXPORT __int64 __cdecl _wcstoi64(const wchar_t *s, wchar_t **end, int base)
{
    char narrow[128];
    size_t i = 0;
    while (s[i] && i < sizeof(narrow) - 1) {
        narrow[i] = (char)(s[i] < 128 ? s[i] : '?');
        i++;
    }
    narrow[i] = 0;
    char *narrow_end = NULL;
    __int64 value = _strtoi64(narrow, &narrow_end, base);
    if (end)
        *end = (wchar_t *)s + (narrow_end - narrow);
    return value;
}

EXPORT unsigned __int64 __cdecl _wcstoui64(const wchar_t *s,
                                           wchar_t **end, int base)
{
    char narrow[128];
    size_t i = 0;
    while (s[i] && i < sizeof(narrow) - 1) {
        narrow[i] = (char)(s[i] < 128 ? s[i] : '?');
        i++;
    }
    narrow[i] = 0;
    char *narrow_end = NULL;
    unsigned __int64 value = _strtoui64(narrow, &narrow_end, base);
    if (end)
        *end = (wchar_t *)s + (narrow_end - narrow);
    return value;
}

/* ================================================================== */
/* getaddrinfo / freeaddrinfo (ws2_32 XP+): IPv4 via gethostbyname.   */
/* Enough for std TcpStream/TcpListener on numeric + hostname.        */
/* ================================================================== */

EXPORT void WINAPI freeaddrinfo(struct addrinfo *ai)
{
    while (ai) {
        struct addrinfo *next = ai->ai_next;
        HeapFree(GetProcessHeap(), 0, ai->ai_addr);
        HeapFree(GetProcessHeap(), 0, ai->ai_canonname);
        HeapFree(GetProcessHeap(), 0, ai);
        ai = next;
    }
}

EXPORT int WINAPI getaddrinfo(const char *node, const char *service,
                              const struct addrinfo *hints, struct addrinfo **res)
{
    if (!res)
        return WSAEINVAL;
    *res = NULL;
    int socktype = hints ? hints->ai_socktype : 0;
    int protocol = hints ? hints->ai_protocol : 0;
    int family = hints ? hints->ai_family : AF_UNSPEC;
    if (family != AF_UNSPEC && family != AF_INET)
        return WSAEAFNOSUPPORT;

    unsigned short port = 0;
    if (service && *service) {
        char *end = NULL;
        long p = strtol(service, &end, 10);
        if (end && *end == 0) {
            port = htons((unsigned short)p);
        } else {
            struct servent *se = getservbyname(service,
                socktype == SOCK_DGRAM ? "udp" : "tcp");
            if (!se)
                return WSANO_DATA;
            port = se->s_port;
        }
    }

    /* Collect IPv4 addresses. */
    struct in_addr addrs[16];
    int naddr = 0;
    char canon[256];
    canon[0] = 0;
    if (!node || !*node) {
        addrs[0].s_addr = (hints && (hints->ai_flags & AI_PASSIVE))
                              ? INADDR_ANY : htonl(INADDR_LOOPBACK);
        naddr = 1;
    } else {
        unsigned long numeric = inet_addr(node);
        if (numeric != INADDR_NONE) {
            addrs[0].s_addr = numeric;
            naddr = 1;
        } else {
            struct hostent *he = gethostbyname(node);
            if (!he || he->h_addrtype != AF_INET)
                return WSAHOST_NOT_FOUND;
            if (he->h_name)
                lstrcpynA(canon, he->h_name, sizeof(canon));
            for (int i = 0; he->h_addr_list[i] && naddr < 16; i++) {
                memcpy(&addrs[naddr], he->h_addr_list[i], sizeof(struct in_addr));
                naddr++;
            }
            if (!naddr)
                return WSAHOST_NOT_FOUND;
        }
    }

    int types[2];
    int ntypes = 0;
    if (socktype) {
        types[ntypes++] = socktype;
    } else {
        types[ntypes++] = SOCK_STREAM;
        types[ntypes++] = SOCK_DGRAM;
    }

    struct addrinfo *head = NULL, **tail = &head;
    for (int i = 0; i < naddr; i++) {
        for (int t = 0; t < ntypes; t++) {
            struct addrinfo *ai = (struct addrinfo *)HeapAlloc(
                GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*ai));
            struct sockaddr_in *sin = (struct sockaddr_in *)HeapAlloc(
                GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*sin));
            if (!ai || !sin) {
                HeapFree(GetProcessHeap(), 0, ai);
                HeapFree(GetProcessHeap(), 0, sin);
                freeaddrinfo(head);
                return WSA_NOT_ENOUGH_MEMORY;
            }
            sin->sin_family = AF_INET;
            sin->sin_port = port;
            sin->sin_addr = addrs[i];
            ai->ai_family = AF_INET;
            ai->ai_socktype = types[t];
            ai->ai_protocol = protocol ? protocol
                : (types[t] == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP);
            ai->ai_addrlen = sizeof(*sin);
            ai->ai_addr = (struct sockaddr *)sin;
            if (canon[0] && i == 0 && t == 0) {
                ai->ai_canonname = (char *)HeapAlloc(GetProcessHeap(), 0,
                                                     strlen(canon) + 1);
                if (ai->ai_canonname)
                    strcpy(ai->ai_canonname, canon);
            }
            *tail = ai;
            tail = &ai->ai_next;
        }
    }
    *res = head;
    return 0;
}

/* ================================================================== */
/* NT keyed events (XP+; Win2000 ntdll lacks them)                     */
/*                                                                     */
/* Rust std (win7 target) parks threads with WaitOnAddress when the   */
/* api-ms-win-core-synch-l1-2-0 module is already loaded, and falls   */
/* back to NtWaitForKeyedEvent/NtReleaseKeyedEvent otherwise, both    */
/* resolved dynamically via GetModuleHandleA/GetProcAddress — so the  */
/* import-table redirection alone cannot reach them. Two defences:    */
/*  1. a forwarder DLL named api-ms-win-core-synch-l1-2-0.dll beside  */
/*     the exe, force-imported by the patcher so it is loaded before  */
/*     std's CRT initializer looks for it (std then uses our          */
/*     WaitOnAddress and never touches keyed events);                 */
/*  2. GetProcAddress/GetModuleHandleA/W imports of the exe are       */
/*     redirected here: real lookup first, and only when that fails   */
/*     do the keyed-event trio (and the synch trio) resolve to the    */
/*     implementations below. This also covers parking_lot-style      */
/*     dynamic loading in dependencies.                               */
/*                                                                     */
/* Keyed-event semantics are a rendezvous: NtWaitForKeyedEvent and    */
/* NtReleaseKeyedEvent with the same (handle, key) pair up; whichever */
/* arrives first blocks (subject to timeout) until the other         */
/* arrives, then both return STATUS_SUCCESS. Timeout returns         */
/* STATUS_TIMEOUT. Alertable/APC is ignored (std passes FALSE).       */
/* ================================================================== */

typedef LONG NTSTATUS_X;
#define STATUS_SUCCESS_X ((NTSTATUS_X)0)
#define STATUS_TIMEOUT_X ((NTSTATUS_X)0x00000102L)
#define STATUS_INVALID_HANDLE_X ((NTSTATUS_X)0xC0000008L)
#define STATUS_INVALID_PARAMETER_X ((NTSTATUS_X)0xC000000DL)

typedef struct KeWaiter {
    HANDLE handle;
    const void *key;
    HANDLE event;
    int is_releaser;
    int paired;
    struct KeWaiter *next;
} KeWaiter;

static CRITICAL_SECTION g_ke_lock;
static KeWaiter *g_ke_list = NULL;
static volatile LONG g_ke_ready = 0;

static void ke_init(void)
{
    if (InterlockedCompareExchange(&g_ke_ready, 1, 0) == 0) {
        InitializeCriticalSection(&g_ke_lock);
        InterlockedExchange(&g_ke_ready, 2);
    } else {
        while (InterlockedCompareExchange(&g_ke_ready, 2, 2) != 2)
            SwitchToThread();
    }
}

/* NT timeout: NULL = infinite, negative = relative 100ns units,
   positive = absolute FILETIME, 0 = poll. Returns ms for
   WaitForSingleObject (INFINITE allowed). */
static DWORD ke_timeout_ms(const LARGE_INTEGER *timeout)
{
    if (!timeout)
        return INFINITE;
    LONGLONG t = timeout->QuadPart;
    if (t == 0)
        return 0;
    if (t < 0) {
        ULONGLONG units = (ULONGLONG)(-t);
        ULONGLONG ms = (units + 9999) / 10000;
        return ms >= INFINITE ? INFINITE - 1 : (DWORD)ms;
    }
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULONGLONG now = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    if ((ULONGLONG)t <= now)
        return 0;
    ULONGLONG ms = ((ULONGLONG)t - now + 9999) / 10000;
    return ms >= INFINITE ? INFINITE - 1 : (DWORD)ms;
}

static NTSTATUS_X ke_rendezvous(HANDLE handle, const void *key,
                                const LARGE_INTEGER *timeout, int is_releaser)
{
    if (!handle)
        return STATUS_INVALID_HANDLE_X;
    ke_init();
    DWORD ms = ke_timeout_ms(timeout);
    EnterCriticalSection(&g_ke_lock);
    KeWaiter **link = &g_ke_list;
    while (*link) {
        KeWaiter *w = *link;
        if (w->handle == handle && w->key == key &&
            w->is_releaser != is_releaser) {
            *link = w->next;
            w->paired = 1;
            /* Set under the lock: the partner closes its event only
               after re-acquiring it, so the handle stays valid. */
            SetEvent(w->event);
            LeaveCriticalSection(&g_ke_lock);
            return STATUS_SUCCESS_X;
        }
        link = &w->next;
    }
    if (ms == 0) {
        LeaveCriticalSection(&g_ke_lock);
        return STATUS_TIMEOUT_X;
    }
    KeWaiter self;
    self.handle = handle;
    self.key = key;
    self.is_releaser = is_releaser;
    self.paired = 0;
    self.event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!self.event) {
        LeaveCriticalSection(&g_ke_lock);
        return STATUS_INVALID_HANDLE_X;
    }
    self.next = g_ke_list;
    g_ke_list = &self;
    LeaveCriticalSection(&g_ke_lock);

    WaitForSingleObject(self.event, ms);

    EnterCriticalSection(&g_ke_lock);
    if (!self.paired) {
        KeWaiter **l = &g_ke_list;
        while (*l && *l != &self)
            l = &(*l)->next;
        if (*l)
            *l = self.next;
    }
    int paired = self.paired;
    LeaveCriticalSection(&g_ke_lock);
    CloseHandle(self.event);
    return paired ? STATUS_SUCCESS_X : STATUS_TIMEOUT_X;
}

EXPORT NTSTATUS_X WINAPI NtCreateKeyedEvent(HANDLE *out, DWORD access,
                                            void *attrs, DWORD flags)
{
    (void)access; (void)attrs; (void)flags;
    if (!out)
        return STATUS_INVALID_PARAMETER_X;
    /* A real (never-signalled) event handle as the identity token, so
       CloseHandle on it behaves normally. */
    HANDLE h = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!h)
        return STATUS_INVALID_HANDLE_X;
    *out = h;
    return STATUS_SUCCESS_X;
}

EXPORT NTSTATUS_X WINAPI NtWaitForKeyedEvent(HANDLE handle, const void *key,
                                             BOOLEAN alertable,
                                             LARGE_INTEGER *timeout)
{
    (void)alertable;
    return ke_rendezvous(handle, key, timeout, 0);
}

EXPORT NTSTATUS_X WINAPI NtReleaseKeyedEvent(HANDLE handle, const void *key,
                                             BOOLEAN alertable,
                                             LARGE_INTEGER *timeout)
{
    (void)alertable;
    return ke_rendezvous(handle, key, timeout, 1);
}

/* ------------------------------------------------------------------ */
/* GetProcAddress / GetModuleHandleA/W interception                    */
/*                                                                     */
/* The exe's imports of these three are redirected here. Everything   */
/* passes through to the real kernel32 functions (resolved by parsing */
/* kernel32's export table, since our own names shadow the imports    */
/* in this translation unit — note this DLL's own IAT still binds to  */
/* the real kernel32, only the exe's slots point here). The sole      */
/* deviation: when the real lookup fails for a name we implement      */
/* (keyed-event trio, WaitOnAddress trio), return our implementation; */
/* and GetModuleHandle for the synch api-ms name loads the forwarder  */
/* DLL beside the exe if it is not loaded yet.                        */
/* ------------------------------------------------------------------ */

typedef FARPROC (WINAPI *PFN_GetProcAddress)(HMODULE, LPCSTR);
typedef HMODULE (WINAPI *PFN_GetModuleHandleA)(LPCSTR);
typedef HMODULE (WINAPI *PFN_GetModuleHandleW)(LPCWSTR);

static void *pe_export(HMODULE mod, const char *name)
{
    BYTE *base = (BYTE *)mod;
    if (!base || base[0] != 'M' || base[1] != 'Z')
        return NULL;
    DWORD pe_off = *(DWORD *)(base + 0x3C);
    BYTE *opt = base + pe_off + 24;
    WORD magic = *(WORD *)opt;
    DWORD exp_rva = *(DWORD *)(opt + (magic == 0x20B ? 112 : 96));
    if (!exp_rva)
        return NULL;
    BYTE *exp = base + exp_rva;
    DWORD n_names = *(DWORD *)(exp + 24);
    DWORD *funcs = (DWORD *)(base + *(DWORD *)(exp + 28));
    DWORD *names = (DWORD *)(base + *(DWORD *)(exp + 32));
    WORD *ords = (WORD *)(base + *(DWORD *)(exp + 36));
    for (DWORD i = 0; i < n_names; i++) {
        if (strcmp((const char *)(base + names[i]), name) == 0)
            return base + funcs[ords[i]];
    }
    return NULL;
}

static void *real_kernel32_fn(const char *name)
{
    /* Cannot call GetModuleHandleW here: this TU defines it, so the
       call would recurse. Derive kernel32's base from an imported
       kernel32 function we do not shadow. */
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery((LPCVOID)(ULONG_PTR)CreateEventW, &mbi, sizeof(mbi)) ||
        !mbi.AllocationBase)
        return NULL;
    return pe_export((HMODULE)mbi.AllocationBase, name);
}

/* Exported as GetProcAddress via w2kshim.def alias (defining the
   real name here would clash with the kernel32 import library). */
EXPORT FARPROC WINAPI ShimGetProcAddress(HMODULE mod, LPCSTR name)
{
    PFN_GetProcAddress real =
        (PFN_GetProcAddress)real_kernel32_fn("GetProcAddress");
    FARPROC p = real ? real(mod, name) : NULL;
    if (p || !name || (ULONG_PTR)name < 0x10000)
        return p; /* found, or ordinal lookup: pass through untouched */
    if (strcmp(name, "NtWaitForKeyedEvent") == 0)
        return (FARPROC)NtWaitForKeyedEvent;
    if (strcmp(name, "NtReleaseKeyedEvent") == 0)
        return (FARPROC)NtReleaseKeyedEvent;
    if (strcmp(name, "NtCreateKeyedEvent") == 0)
        return (FARPROC)NtCreateKeyedEvent;
    if (strcmp(name, "WaitOnAddress") == 0)
        return (FARPROC)WaitOnAddress;
    if (strcmp(name, "WakeByAddressSingle") == 0)
        return (FARPROC)WakeByAddressSingle;
    if (strcmp(name, "WakeByAddressAll") == 0)
        return (FARPROC)WakeByAddressAll;
    return NULL;
}

static int is_synch_module_a(const char *name)
{
    return name &&
        (_stricmp(name, "api-ms-win-core-synch-l1-2-0") == 0 ||
         _stricmp(name, "api-ms-win-core-synch-l1-2-0.dll") == 0);
}

EXPORT HMODULE WINAPI ShimGetModuleHandleA(LPCSTR name)
{
    PFN_GetModuleHandleA real =
        (PFN_GetModuleHandleA)real_kernel32_fn("GetModuleHandleA");
    HMODULE h = real ? real(name) : NULL;
    if (!h && is_synch_module_a(name))
        h = LoadLibraryA("api-ms-win-core-synch-l1-2-0.dll");
    return h;
}

EXPORT HMODULE WINAPI ShimGetModuleHandleW(LPCWSTR name)
{
    PFN_GetModuleHandleW real =
        (PFN_GetModuleHandleW)real_kernel32_fn("GetModuleHandleW");
    HMODULE h = real ? real(name) : NULL;
    if (!h && name &&
        (_wcsicmp(name, L"api-ms-win-core-synch-l1-2-0") == 0 ||
         _wcsicmp(name, L"api-ms-win-core-synch-l1-2-0.dll") == 0))
        h = LoadLibraryW(L"api-ms-win-core-synch-l1-2-0.dll");
    return h;
}

/* CreateProcessW: strip verbatim \\?\ prefixes (std resolve_exe
   produces them; Win2000 CreateProcessW rejects them with
   ERROR_INVALID_NAME). Exported via def alias like GetProcAddress. */
typedef BOOL (WINAPI *PFN_CreateProcessW)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES,
    LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW,
    LPPROCESS_INFORMATION);

static LPWSTR strip_verbatim(LPCWSTR path, int is_cmdline)
{
    if (!path)
        return NULL;
    const WCHAR *p = path;
    int quoted = 0;
    if (is_cmdline && *p == L'"') {
        quoted = 1;
        p++;
    }
    if (!(p[0] == L'\\' && p[1] == L'\\' && p[2] == L'?' && p[3] == L'\\'))
        return NULL; /* no change needed */
    DWORD len = (DWORD)wcslen(path);
    LPWSTR out = (LPWSTR)HeapAlloc(GetProcessHeap(), 0, (len + 1) * sizeof(WCHAR));
    if (!out)
        return NULL;
    if (_wcsnicmp(p + 4, L"UNC\\", 4) == 0) {
        /* \\?\UNC\server\share -> \\server\share */
        DWORD o = 0;
        if (quoted)
            out[o++] = L'"';
        out[o++] = L'\\';
        out[o++] = L'\\';
        wcscpy(out + o, p + 8);
    } else {
        DWORD o = 0;
        if (quoted)
            out[o++] = L'"';
        wcscpy(out + o, p + 4);
    }
    return out;
}

EXPORT BOOL WINAPI ShimCreateProcessW(LPCWSTR app, LPWSTR cmd,
    LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta, BOOL inherit,
    DWORD flags, LPVOID env, LPCWSTR dir, LPSTARTUPINFOW si,
    LPPROCESS_INFORMATION pi)
{
    PFN_CreateProcessW real =
        (PFN_CreateProcessW)real_kernel32_fn("CreateProcessW");
    if (!real) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    LPWSTR app2 = strip_verbatim(app, 0);
    LPWSTR cmd2 = strip_verbatim(cmd, 1);
    BOOL ok = real(app2 ? app2 : app, cmd2 ? cmd2 : cmd, pa, ta, inherit,
                   flags, env, dir, si, pi);
    DWORD err = GetLastError();
    if (app2)
        HeapFree(GetProcessHeap(), 0, app2);
    if (cmd2)
        HeapFree(GetProcessHeap(), 0, cmd2);
    if (!ok)
        SetLastError(err);
    return ok;
}

/* GetFullPathNameW: same verbatim-prefix rejection on Win2000
   (std process spawn checks the program path with it and got
   ERROR_INVALID_NAME before CreateProcessW was ever called). */
typedef DWORD (WINAPI *PFN_GetFullPathNameW)(LPCWSTR, DWORD, LPWSTR, LPWSTR *);
EXPORT DWORD WINAPI ShimGetFullPathNameW(LPCWSTR name, DWORD len,
                                         LPWSTR buf, LPWSTR *filepart)
{
    PFN_GetFullPathNameW real =
        (PFN_GetFullPathNameW)real_kernel32_fn("GetFullPathNameW");
    if (!real) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return 0;
    }
    LPWSTR stripped = strip_verbatim(name, 0);
    DWORD r = real(stripped ? stripped : name, len, buf, filepart);
    DWORD err = GetLastError();
    if (stripped)
        HeapFree(GetProcessHeap(), 0, stripped);
    if (!r)
        SetLastError(err);
    return r;
}

/* Anonymous child pipes: std creates them with NtCreateNamedPipeFile
   (empty name, RootDirectory = \Device\NamedPipe\) + NtOpenFile on
   the server handle. Win2000 rejects the empty-name form
   (ERROR_INVALID_NAME), which broke Command::output(). Emulate with
   a uniquely named pipe: NtOpenFile(\Device\NamedPipe\) returns a
   token, NtCreateNamedPipeFile on that token creates
   \\.\pipe\w2kshim-<pid>-<n> (overlapped server end), and
   NtOpenFile on the server handle opens the client end. Anything
   else passes through to real ntdll. */
typedef struct {
    ULONG Length;
    HANDLE RootDirectory;
    UNICODE_STRING_X *ObjectName;
    ULONG Attributes;
    void *SecurityDescriptor;
    void *SecurityQualityOfService;
} OBJECT_ATTRIBUTES_X;
typedef NTSTATUS_X (NTAPI *PFN_NtOpenFile)(HANDLE *, DWORD,
    OBJECT_ATTRIBUTES_X *, IO_STATUS_BLOCK *, DWORD, DWORD);
typedef NTSTATUS_X (NTAPI *PFN_NtCreateNamedPipeFile)(HANDLE *, DWORD,
    OBJECT_ATTRIBUTES_X *, IO_STATUS_BLOCK *, DWORD, DWORD, DWORD, DWORD,
    DWORD, DWORD, DWORD, DWORD, DWORD, LARGE_INTEGER *);

#define PIPE_MAP_MAX 64
static struct {
    HANDLE server;
    WCHAR name[64];
    int ours_readable;
} g_pipe_map[PIPE_MAP_MAX];
static HANDLE g_pipe_fs_token = NULL;
static volatile LONG g_pipe_counter = 0;

static void *real_ntdll_fn(const char *name)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll ? pe_export(ntdll, name) : NULL;
}

static int name_is_empty(UNICODE_STRING_X *us)
{
    return !us || us->Length == 0 || !us->Buffer;
}

EXPORT NTSTATUS_X WINAPI ShimNtOpenFile(HANDLE *out, DWORD access,
    OBJECT_ATTRIBUTES_X *attrs, IO_STATUS_BLOCK *iosb, DWORD share,
    DWORD options)
{
    if (attrs && !attrs->RootDirectory && attrs->ObjectName &&
        attrs->ObjectName->Buffer &&
        attrs->ObjectName->Length == 36 &&
        _wcsnicmp(attrs->ObjectName->Buffer, L"\\Device\\NamedPipe\\", 18) == 0) {
        if (!g_pipe_fs_token)
            g_pipe_fs_token = CreateEventW(NULL, FALSE, FALSE, NULL);
        *out = g_pipe_fs_token;
        if (iosb) { iosb->Status = 0; iosb->Information = 1; }
        return STATUS_SUCCESS_X;
    }
    if (attrs && attrs->RootDirectory && name_is_empty(attrs->ObjectName)) {
        ke_init();
        EnterCriticalSection(&g_ke_lock);
        for (int i = 0; i < PIPE_MAP_MAX; i++) {
            if (g_pipe_map[i].server == attrs->RootDirectory) {
                WCHAR name[64];
                wcscpy(name, g_pipe_map[i].name);
                int readable = g_pipe_map[i].ours_readable;
                LeaveCriticalSection(&g_ke_lock);
                SECURITY_ATTRIBUTES sa;
                sa.nLength = sizeof(sa);
                sa.lpSecurityDescriptor = NULL;
                sa.bInheritHandle = (attrs->Attributes & 0x2) != 0;
                HANDLE h = CreateFileW(name,
                    readable ? GENERIC_WRITE : GENERIC_READ,
                    0, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                if (h == INVALID_HANDLE_VALUE)
                    return STATUS_INVALID_HANDLE_X;
                *out = h;
                if (iosb) { iosb->Status = 0; iosb->Information = 1; }
                return STATUS_SUCCESS_X;
            }
        }
        LeaveCriticalSection(&g_ke_lock);
    }
    PFN_NtOpenFile real = (PFN_NtOpenFile)real_ntdll_fn("NtOpenFile");
    if (!real)
        return STATUS_INVALID_HANDLE_X;
    return real(out, access, attrs, iosb, share, options);
}

EXPORT NTSTATUS_X WINAPI ShimNtCreateNamedPipeFile(HANDLE *out, DWORD access,
    OBJECT_ATTRIBUTES_X *attrs, IO_STATUS_BLOCK *iosb, DWORD share,
    DWORD disposition, DWORD options, DWORD pipe_type, DWORD read_mode,
    DWORD completion_mode, DWORD max_instances, DWORD inbound_quota,
    DWORD outbound_quota, LARGE_INTEGER *timeout)
{
    if (attrs && g_pipe_fs_token &&
        attrs->RootDirectory == g_pipe_fs_token &&
        name_is_empty(attrs->ObjectName)) {
        int readable = (access & GENERIC_READ) != 0;
        WCHAR name[64];
        LONG n = InterlockedIncrement(&g_pipe_counter);
        _snwprintf(name, 64, L"\\\\.\\pipe\\w2kshim-%lu-%ld",
                   GetCurrentProcessId(), n);
        HANDLE h = CreateNamedPipeW(name,
            (readable ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND) |
                FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            1, outbound_quota ? outbound_quota : 65536,
            inbound_quota ? inbound_quota : 65536, 50, NULL);
        if (h == INVALID_HANDLE_VALUE)
            return STATUS_INVALID_HANDLE_X;
        ke_init();
        EnterCriticalSection(&g_ke_lock);
        for (int i = 0; i < PIPE_MAP_MAX; i++) {
            if (!g_pipe_map[i].server) {
                g_pipe_map[i].server = h;
                wcscpy(g_pipe_map[i].name, name);
                g_pipe_map[i].ours_readable = readable;
                break;
            }
        }
        LeaveCriticalSection(&g_ke_lock);
        *out = h;
        if (iosb) { iosb->Status = 0; iosb->Information = 2; }
        return STATUS_SUCCESS_X;
    }
    PFN_NtCreateNamedPipeFile real =
        (PFN_NtCreateNamedPipeFile)real_ntdll_fn("NtCreateNamedPipeFile");
    if (!real)
        return STATUS_INVALID_HANDLE_X;
    return real(out, access, attrs, iosb, share, disposition, options,
                pipe_type, read_mode, completion_mode, max_instances,
                inbound_quota, outbound_quota, timeout);
}


/* ================================================================== */
/* Phase 2: application layer                                           */
/*                                                                     */
/* Everything below covers what winc.exe / winc-pty.exe (i686) import */
/* beyond the phase-1 std foundation. Dispositions, chosen from how   */
/* the Winc source (src-0400) actually uses each function:             */
/*  - really implemented via Win2000 equivalents where the feature    */
/*    matters (window subclassing = titlebar hit-testing, known       */
/*    folders, RegGetValueW/RegDeleteTreeW, reveal-in-Explorer,       */
/*    drag-drop via ole32 DoDragDrop, ILCreateFromPathW via the       */
/*    desktop folder's ParseDisplayName);                             */
/*  - clean failure where the caller has a fallback (dwmapi cloak/    */
/*    corners/flush, touch, raw input, DPI, shell item arrays,        */
/*    credentials, WinRT);                                            */
/*  - truthful no-op where success is harmless (SetWindowTheme,       */
/*    AppUserModelID, CoIncrementMTAUsage).                           */
/* Same-named shim DLLs (dwmapi/combase/propsys/uxtheme/bcrypt/       */
/* api-ms-win-core-path/winrt) forward here; KnownDLL/system-DLL      */
/* functions are import-table redirected here by patch_imports.py.    */
/* ================================================================== */

#define E_NOTIMPL_X ((HRESULT)0x80004001)
#define DWM_E_COMPOSITIONDISABLED_X ((HRESULT)0x80263001)

/* ---- dwmapi (forwarded from dwmapi.dll) --------------------------- */
/* Must FAIL, not succeed: cloak.rs shows the window only if cloaking
   reported success, so S_OK here would flash an unpainted white
   window; display_link.rs sleeps to the frame interval when DwmFlush
   fails, so failure also avoids a busy loop. Corners/blur ignore the
   result. */
EXPORT HRESULT WINAPI DwmEnableBlurBehindWindow(HWND hwnd, const void *blur)
{
    (void)hwnd; (void)blur;
    return DWM_E_COMPOSITIONDISABLED_X;
}
EXPORT HRESULT WINAPI DwmExtendFrameIntoClientArea(HWND hwnd, const void *margins)
{
    (void)hwnd; (void)margins;
    return DWM_E_COMPOSITIONDISABLED_X;
}
EXPORT HRESULT WINAPI DwmFlush(void)
{
    return DWM_E_COMPOSITIONDISABLED_X;
}
EXPORT HRESULT WINAPI DwmSetWindowAttribute(HWND hwnd, DWORD attr,
                                            const void *value, DWORD size)
{
    (void)hwnd; (void)attr; (void)value; (void)size;
    return DWM_E_COMPOSITIONDISABLED_X;
}

/* ---- user32: touch / raw input / DPI / affinity ------------------- */
EXPORT BOOL WINAPI RegisterTouchWindow(HWND hwnd, ULONG flags)
{
    (void)hwnd; (void)flags;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
EXPORT BOOL WINAPI GetTouchInputInfo(HANDLE handle, UINT count, void *inputs,
                                     int size)
{
    (void)handle; (void)count; (void)inputs; (void)size;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
EXPORT BOOL WINAPI CloseTouchInputHandle(HANDLE handle)
{
    (void)handle;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
/* Raw input is XP+ (the 0x0500 header set wrongly listed it as 2000).
   winit falls back to ordinary mouse messages when registration
   fails. */
EXPORT BOOL WINAPI RegisterRawInputDevices(const RAWINPUTDEVICE *devices, UINT count,
                                           UINT size)
{
    (void)devices; (void)count; (void)size;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
EXPORT UINT WINAPI GetRawInputData(HRAWINPUT handle, UINT command, void *data,
                                   UINT *size, UINT header_size)
{
    (void)handle; (void)command; (void)data; (void)size; (void)header_size;
    SetLastError(ERROR_NOT_SUPPORTED);
    return (UINT)-1;
}
EXPORT BOOL WINAPI IsProcessDPIAware(void)
{
    return FALSE; /* truthful: no DPI awareness on Win2000, scale 1.0 */
}
EXPORT BOOL WINAPI SetWindowDisplayAffinity(HWND hwnd, DWORD affinity)
{
    (void)hwnd;
    if (affinity == 0) /* WDA_NONE: already the only state */
        return TRUE;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/* ---- uxtheme (forwarded from uxtheme.dll) ------------------------- */
EXPORT HRESULT WINAPI SetWindowTheme(HWND hwnd, LPCWSTR sub_app, LPCWSTR sub_id)
{
    (void)hwnd; (void)sub_app; (void)sub_id;
    return S_OK; /* no themes to opt out of */
}

/* ---- comctl32 subclassing, via old-style GWLP_WNDPROC hook --------- */
/* Winc's titlebar hit-testing (windows/touch.rs) lives in a subclass
   proc, so this must really work, not degrade. One trampoline wndproc
   per window dispatches to the registered (proc,id,data) entries
   newest-first (comctl32 order); DefSubclassProc walks the snapshot
   taken at dispatch entry, so a proc may remove itself mid-message
   (touch.rs does exactly that on WM_NCDESTROY) and still chain to the
   original wndproc. Removing the last entry restores the original
   proc. Only same-thread windows can be subclassed this way, which
   matches comctl32's own restriction in practice for Winc. */
typedef LRESULT (WINAPI *SUBCLASSPROC_X)(HWND, UINT, WPARAM, LPARAM,
                                         UINT_PTR, DWORD_PTR);
typedef struct {
    SUBCLASSPROC_X proc;
    UINT_PTR id;
    DWORD_PTR data;
} SubEntry;
typedef struct SubWin {
    HWND hwnd;
    WNDPROC orig;
    SubEntry *entries;
    int count, cap;
    struct SubWin *next;
} SubWin;
typedef struct SubFrame {
    HWND hwnd;
    WNDPROC orig;
    SubEntry *snap;
    int count;
    int next_idx;
    struct SubFrame *prev;
} SubFrame;

static SubWin *g_subwins = NULL;

static SubWin *sub_find(HWND hwnd) /* g_sub_lock held */
{
    for (SubWin *w = g_subwins; w; w = w->next)
        if (w->hwnd == hwnd)
            return w;
    return NULL;
}

static LRESULT WINAPI sub_trampoline(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    shim_init();
    EnterCriticalSection(&g_sub_lock);
    SubWin *w = sub_find(hwnd);
    if (!w || w->count == 0) {
        LeaveCriticalSection(&g_sub_lock);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    int count = w->count;
    WNDPROC orig = w->orig;
    SubEntry *snap = (SubEntry *)malloc(sizeof(SubEntry) * count);
    if (!snap) {
        LeaveCriticalSection(&g_sub_lock);
        return CallWindowProcW(orig, hwnd, msg, wp, lp);
    }
    memcpy(snap, w->entries, sizeof(SubEntry) * count);
    LeaveCriticalSection(&g_sub_lock);

    SubFrame frame;
    frame.hwnd = hwnd;
    frame.orig = orig;
    frame.snap = snap;
    frame.count = count;
    frame.next_idx = 1;
    frame.prev = (SubFrame *)TlsGetValue(g_sub_tls);
    TlsSetValue(g_sub_tls, &frame);
    LRESULT r = snap[0].proc(hwnd, msg, wp, lp, snap[0].id, snap[0].data);
    TlsSetValue(g_sub_tls, frame.prev);
    free(snap);

    if (msg == WM_NCDESTROY) {
        /* If the subclass did not remove itself, drop the registry
           entry so a recycled HWND never inherits a stale orig proc.
           The window is gone; do not restore its wndproc. */
        EnterCriticalSection(&g_sub_lock);
        SubWin **pp = &g_subwins;
        while (*pp && (*pp)->hwnd != hwnd)
            pp = &(*pp)->next;
        if (*pp) {
            SubWin *dead = *pp;
            *pp = dead->next;
            free(dead->entries);
            free(dead);
        }
        LeaveCriticalSection(&g_sub_lock);
    }
    return r;
}

EXPORT BOOL WINAPI SetWindowSubclass(HWND hwnd, SUBCLASSPROC_X proc,
                                     UINT_PTR id, DWORD_PTR data)
{
    if (!hwnd || !proc) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    shim_init();
    EnterCriticalSection(&g_sub_lock);
    SubWin *w = sub_find(hwnd);
    if (!w) {
        WNDPROC orig = (WNDPROC)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
        if (!orig || orig == sub_trampoline) {
            LeaveCriticalSection(&g_sub_lock);
            SetLastError(ERROR_INVALID_WINDOW_HANDLE);
            return FALSE;
        }
        w = (SubWin *)calloc(1, sizeof(SubWin));
        if (!w) {
            LeaveCriticalSection(&g_sub_lock);
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        w->hwnd = hwnd;
        w->orig = orig;
        w->next = g_subwins;
        g_subwins = w;
        SetLastError(0);
        LONG_PTR prev = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)sub_trampoline);
        if (!prev && GetLastError() != 0) {
            g_subwins = w->next;
            free(w);
            LeaveCriticalSection(&g_sub_lock);
            return FALSE;
        }
    }
    for (int i = 0; i < w->count; i++) {
        if (w->entries[i].proc == proc && w->entries[i].id == id) {
            w->entries[i].data = data; /* comctl32: re-set updates data */
            LeaveCriticalSection(&g_sub_lock);
            return TRUE;
        }
    }
    if (w->count == w->cap) {
        int cap = w->cap ? w->cap * 2 : 4;
        SubEntry *entries = (SubEntry *)realloc(w->entries,
                                                sizeof(SubEntry) * cap);
        if (!entries) {
            LeaveCriticalSection(&g_sub_lock);
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        w->entries = entries;
        w->cap = cap;
    }
    memmove(&w->entries[1], &w->entries[0], sizeof(SubEntry) * w->count);
    w->entries[0].proc = proc;
    w->entries[0].id = id;
    w->entries[0].data = data;
    w->count++;
    LeaveCriticalSection(&g_sub_lock);
    return TRUE;
}

EXPORT BOOL WINAPI RemoveWindowSubclass(HWND hwnd, SUBCLASSPROC_X proc,
                                        UINT_PTR id)
{
    shim_init();
    EnterCriticalSection(&g_sub_lock);
    SubWin *w = sub_find(hwnd);
    BOOL found = FALSE;
    if (w) {
        for (int i = 0; i < w->count; i++) {
            if (w->entries[i].proc == proc && w->entries[i].id == id) {
                memmove(&w->entries[i], &w->entries[i + 1],
                        sizeof(SubEntry) * (w->count - i - 1));
                w->count--;
                found = TRUE;
                break;
            }
        }
        if (found && w->count == 0) {
            if ((WNDPROC)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_WNDPROC) ==
                sub_trampoline)
                SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)w->orig);
            SubWin **pp = &g_subwins;
            while (*pp && *pp != w)
                pp = &(*pp)->next;
            if (*pp)
                *pp = w->next;
            free(w->entries);
            free(w);
        }
    }
    LeaveCriticalSection(&g_sub_lock);
    return found;
}

EXPORT LRESULT WINAPI DefSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    shim_init();
    SubFrame *frame = (SubFrame *)TlsGetValue(g_sub_tls);
    if (frame && frame->hwnd == hwnd) {
        if (frame->next_idx < frame->count) {
            SubEntry e = frame->snap[frame->next_idx++];
            return e.proc(hwnd, msg, wp, lp, e.id, e.data);
        }
        return CallWindowProcW(frame->orig, hwnd, msg, wp, lp);
    }
    /* Called outside a subclass dispatch: chain to the original proc
       if we know it, else default processing. */
    EnterCriticalSection(&g_sub_lock);
    SubWin *w = sub_find(hwnd);
    WNDPROC orig = w ? w->orig : NULL;
    LeaveCriticalSection(&g_sub_lock);
    if (orig)
        return CallWindowProcW(orig, hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ---- advapi32: credentials (clean failure, feature off) ----------- */
/* credentials/windows.rs: get->None, set->false, names->empty on
   failure; nothing dereferences the output on FALSE. */
EXPORT BOOL WINAPI CredReadW(LPCWSTR target, DWORD type, DWORD flags,
                             void **credential)
{
    (void)target; (void)type; (void)flags;
    if (credential)
        *credential = NULL;
    SetLastError(1168); /* ERROR_NOT_FOUND */
    return FALSE;
}
EXPORT BOOL WINAPI CredWriteW(const void *credential, DWORD flags)
{
    (void)credential; (void)flags;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
EXPORT BOOL WINAPI CredDeleteW(LPCWSTR target, DWORD type, DWORD flags)
{
    (void)target; (void)type; (void)flags;
    SetLastError(1168); /* ERROR_NOT_FOUND */
    return FALSE;
}
EXPORT BOOL WINAPI CredEnumerateW(LPCWSTR filter, DWORD flags, DWORD *count,
                                  void ***credentials)
{
    (void)filter; (void)flags;
    if (count)
        *count = 0;
    if (credentials)
        *credentials = NULL;
    SetLastError(1168); /* ERROR_NOT_FOUND */
    return FALSE;
}
EXPORT VOID WINAPI CredFree(void *buffer)
{
    (void)buffer; /* we never allocate credentials */
}

/* ---- advapi32: RegGetValueW / RegDeleteTreeW (real) -------------- */
#define RRF_RT_ANY_X       0x0000FFFF
#define RRF_NOEXPAND_X     0x10000000
#define RRF_ZEROONFAILURE_X 0x20000000

static DWORD reg_type_bit(DWORD type)
{
    switch (type) {
    case REG_NONE:      return 0x00000001;
    case REG_SZ:        return 0x00000002;
    case REG_EXPAND_SZ: return 0x00000004;
    case REG_BINARY:    return 0x00000008;
    case REG_DWORD:     return 0x00000010;
    case REG_MULTI_SZ:  return 0x00000020;
    case REG_QWORD:     return 0x00000040;
    default:            return 0;
    }
}

EXPORT LONG WINAPI RegGetValueW(HKEY hkey, LPCWSTR subkey, LPCWSTR value,
                                DWORD flags, DWORD *type_out, void *data,
                                DWORD *size_io)
{
    HKEY key = hkey;
    BOOL opened = FALSE;
    LONG status;
    if (subkey && *subkey) {
        status = RegOpenKeyExW(hkey, subkey, 0, KEY_READ, &key);
        if (status != ERROR_SUCCESS)
            goto fail;
        opened = TRUE;
    }
    DWORD type = 0, raw_size = 0;
    status = RegQueryValueExW(key, value, NULL, &type, NULL, &raw_size);
    if (status != ERROR_SUCCESS)
        goto fail_close;
    DWORD rt = flags & RRF_RT_ANY_X;
    if (rt && !(rt & reg_type_bit(type))) {
        status = 1630; /* ERROR_UNSUPPORTED_TYPE */
        goto fail_close;
    }
    /* Read raw value (strings may lack the final NUL in the registry;
       RegGetValueW guarantees NUL termination for string types). */
    BYTE *raw = (BYTE *)malloc(raw_size + 2 * sizeof(WCHAR));
    if (!raw) {
        status = ERROR_NOT_ENOUGH_MEMORY;
        goto fail_close;
    }
    DWORD got = raw_size;
    status = RegQueryValueExW(key, value, NULL, &type, raw, &got);
    if (status != ERROR_SUCCESS) {
        free(raw);
        goto fail_close;
    }
    raw_size = got;
    DWORD out_type = type;
    BYTE *out = raw;
    DWORD out_size = raw_size;
    if (type == REG_EXPAND_SZ && !(flags & RRF_NOEXPAND_X)) {
        /* Expand %VAR% like the real function (callers read PATH-like
           values with RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ). */
        ((WCHAR *)raw)[raw_size / sizeof(WCHAR)] = 0;
        DWORD need = ExpandEnvironmentStringsW((WCHAR *)raw, NULL, 0);
        if (need) {
            WCHAR *expanded = (WCHAR *)malloc(need * sizeof(WCHAR));
            if (expanded) {
                DWORD wrote = ExpandEnvironmentStringsW((WCHAR *)raw,
                                                        expanded, need);
                if (wrote && wrote <= need) {
                    out = (BYTE *)expanded;
                    out_size = wrote * sizeof(WCHAR); /* incl. NUL */
                    out_type = REG_SZ;
                } else {
                    free(expanded);
                }
            }
        }
    }
    if ((out_type == REG_SZ || out_type == REG_EXPAND_SZ ||
         out_type == REG_MULTI_SZ) &&
        (out_size < sizeof(WCHAR) ||
         ((WCHAR *)out)[out_size / sizeof(WCHAR) - 1] != 0)) {
        /* Append the missing terminator (raw has slack; expanded is
           already terminated by ExpandEnvironmentStringsW). */
        if (out == raw) {
            ((WCHAR *)raw)[raw_size / sizeof(WCHAR)] = 0;
            out_size = (raw_size / sizeof(WCHAR) + 1) * sizeof(WCHAR);
        }
    }
    if (type_out)
        *type_out = out_type;
    if (!data) {
        if (size_io)
            *size_io = out_size;
        status = ERROR_SUCCESS;
    } else if (!size_io || *size_io < out_size) {
        if (size_io)
            *size_io = out_size;
        status = ERROR_MORE_DATA;
    } else {
        memcpy(data, out, out_size);
        *size_io = out_size;
        status = ERROR_SUCCESS;
    }
    if (out != raw)
        free(out);
    free(raw);
fail_close:
    if (opened)
        RegCloseKey(key);
fail:
    if (status != ERROR_SUCCESS && (flags & RRF_ZEROONFAILURE_X) &&
        data && size_io)
        memset(data, 0, *size_io);
    return status;
}

static LONG reg_delete_tree(HKEY root, LPCWSTR subkey)
{
    HKEY key;
    LONG status = RegOpenKeyExW(root, subkey, 0, KEY_READ | KEY_WRITE, &key);
    if (status != ERROR_SUCCESS)
        return status;
    /* Collect child names first; deleting while enumerating skips. */
    for (;;) {
        WCHAR name[256];
        DWORD name_len = 256;
        status = RegEnumKeyExW(key, 0, name, &name_len, NULL, NULL, NULL,
                               NULL);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS)
            break;
        status = reg_delete_tree(key, name);
        if (status != ERROR_SUCCESS)
            break;
    }
    RegCloseKey(key);
    if (status != ERROR_SUCCESS && status != ERROR_NO_MORE_ITEMS)
        return status;
    return RegDeleteKeyW(root, subkey);
}

EXPORT LONG WINAPI RegDeleteTreeW(HKEY hkey, LPCWSTR subkey)
{
    if (subkey && *subkey)
        return reg_delete_tree(hkey, subkey);
    /* NULL subkey: delete all subkeys and values of hkey itself. */
    for (;;) {
        WCHAR name[256];
        DWORD name_len = 256;
        LONG status = RegEnumKeyExW(hkey, 0, name, &name_len, NULL, NULL,
                                    NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS)
            return status;
        status = reg_delete_tree(hkey, name);
        if (status != ERROR_SUCCESS)
            return status;
    }
    for (;;) {
        WCHAR name[16384];
        DWORD name_len = 16384;
        LONG status = RegEnumValueW(hkey, 0, name, &name_len, NULL, NULL,
                                    NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS)
            return ERROR_SUCCESS;
        if (status != ERROR_SUCCESS)
            return status;
        status = RegDeleteValueW(hkey, name);
        if (status != ERROR_SUCCESS)
            return status;
    }
}

/* ---- kernel32: GetUserPreferredUILanguages (real, single language)  */
EXPORT BOOL WINAPI GetUserPreferredUILanguages(DWORD flags, ULONG *num,
                                               WCHAR *buffer, ULONG *buffer_len)
{
    WCHAR name[16];
    if (flags & 0x4) { /* MUI_LANGUAGE_ID: hex LCID, e.g. "0409" */
        LCID lcid = GetUserDefaultLCID();
        _snwprintf(name, 16, L"%04x", (unsigned)(lcid & 0xFFFF));
        name[15] = 0;
    } else {           /* MUI_LANGUAGE_NAME: e.g. "en-US" */
        WCHAR lang[9], country[9];
        LCID lcid = GetUserDefaultLCID();
        if (!GetLocaleInfoW(lcid, 0x59 /*LOCALE_SISO639LANGNAME*/,
                            lang, 9) || !lang[0])
            lstrcpyW(lang, L"en");
        if (!GetLocaleInfoW(lcid, 0x5A /*LOCALE_SISO3166CTRYNAME*/,
                            country, 9) || !country[0])
            lstrcpyW(country, L"US");
        _snwprintf(name, 16, L"%s-%s", lang, country);
        name[15] = 0;
    }
    ULONG need = (ULONG)lstrlenW(name) + 2; /* string NUL + list NUL */
    if (num)
        *num = 1;
    if (!buffer) {
        if (buffer_len)
            *buffer_len = need;
        return TRUE;
    }
    if (!buffer_len || *buffer_len < need) {
        if (buffer_len)
            *buffer_len = need;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    lstrcpyW(buffer, name);
    buffer[need - 1] = 0;
    *buffer_len = need;
    return TRUE;
}

/* ---- shell32 ------------------------------------------------------- */
/* Declared by hand: the 0x0500 headers do not all agree, and these
   are plain Win2000 exports of shell32/ole32. */
BOOL WINAPI SHGetSpecialFolderPathW(HWND, LPWSTR, int, BOOL);
BOOL WINAPI SHGetPathFromIDListW(const void *, LPWSTR);
HRESULT WINAPI SHGetDesktopFolder(void **);
HINSTANCE WINAPI ShellExecuteW(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, int);
void *WINAPI CoTaskMemAlloc(SIZE_T);
void WINAPI CoTaskMemFree(void *);

/* SHGetKnownFolderPath via SHGetSpecialFolderPathW + CSIDL (the
   Win2000 shell32 export; SHGetFolderPathW's presence in shell32 5.0
   vs shfolder.dll is murky, and the token argument is unused by
   Winc). GUID values from
   MinGW knownfolders.h; CSIDL values are the shell constants. */
typedef struct {
    GUID id;
    int csidl;          /* -1 = derive from profile + suffix */
    const WCHAR *suffix;
} KnownFolder;
#define KF(g1,g2,g3,b0,b1,b2,b3,b4,b5,b6,b7,csidl,suffix) \
    { { g1, g2, g3, { b0,b1,b2,b3,b4,b5,b6,b7 } }, csidl, suffix }
static const KnownFolder g_known_folders[] = {
    KF(0xb4bfcc3a,0xdb2c,0x424c,0xb0,0x29,0x7f,0xe9,0x9a,0x87,0xc6,0x41, 0x0010, NULL), /* Desktop */
    KF(0xc4aa340d,0xf20f,0x4863,0xaf,0xef,0xf8,0x7e,0xf2,0xe6,0xba,0x25, 0x0019, NULL), /* PublicDesktop */
    KF(0xa77f5d77,0x2e2b,0x44c3,0xa6,0xa2,0xab,0xa6,0x01,0x05,0x4a,0x51, 0x0002, NULL), /* Programs */
    KF(0x0139d44e,0x6afe,0x49f2,0x86,0x90,0x3d,0xaf,0xca,0xe6,0xff,0xb8, 0x0017, NULL), /* CommonPrograms */
    KF(0x3eb685db,0x65f9,0x4cf6,0xa0,0x3a,0xe3,0xef,0x65,0x72,0x9f,0x3d, 0x001a, NULL), /* RoamingAppData */
    KF(0xf1b32785,0x6fba,0x4fcf,0x9d,0x55,0x7b,0x8e,0x7f,0x15,0x70,0x91, 0x001c, NULL), /* LocalAppData */
    KF(0xfdd39ad0,0x238f,0x46af,0xad,0xb4,0x6c,0x85,0x48,0x03,0x69,0xc7, 0x0005, NULL), /* Documents */
    KF(0xed4824af,0xdce4,0x45a8,0x81,0xe2,0xfc,0x79,0x65,0x08,0x36,0x34, 0x002e, NULL), /* PublicDocuments */
    KF(0x5e6c858f,0x0e22,0x4760,0x9a,0xfe,0xea,0x33,0x17,0xb6,0x71,0x73, 0x0028, NULL), /* Profile */
    KF(0x625b53c3,0xab48,0x4ec1,0xba,0x1f,0xa1,0xef,0x41,0x46,0xfc,0x19, 0x000b, NULL), /* StartMenu */
    KF(0xa4115719,0xd62e,0x491d,0xaa,0x7c,0xe7,0x4b,0x8b,0xe3,0xb0,0x67, 0x0016, NULL), /* CommonStartMenu */
    KF(0xb97d20bb,0xf46a,0x4c97,0xba,0x10,0x5e,0x36,0x08,0x43,0x08,0x54, 0x0007, NULL), /* Startup */
    KF(0x82a5ea35,0xd9cd,0x47c5,0x96,0x29,0xe1,0x5d,0x2f,0x71,0x4e,0x6e, 0x0018, NULL), /* CommonStartup */
    KF(0x1777f761,0x68ad,0x4d8a,0x87,0xbd,0x30,0xb7,0x59,0xfa,0x33,0xdd, 0x0006, NULL), /* Favorites */
    KF(0xae50c081,0xebd2,0x438a,0x86,0x55,0x8a,0x09,0x2e,0x34,0x98,0x7a, 0x0008, NULL), /* Recent */
    KF(0x8983036c,0x27c0,0x404b,0x8f,0x08,0x10,0x2d,0x10,0xdc,0xfd,0x74, 0x0009, NULL), /* SendTo */
    KF(0xa63293e8,0x664e,0x48db,0xa0,0x79,0xdf,0x75,0x9e,0x05,0x09,0xf7, 0x0015, NULL), /* Templates */
    KF(0xb94237e7,0x57ac,0x4347,0x91,0x51,0xb0,0x8c,0x6c,0x32,0xd1,0xf7, 0x002d, NULL), /* CommonTemplates */
    KF(0xfd228cb7,0xae11,0x4ae3,0x86,0x4c,0x16,0xf3,0x91,0x0a,0xb8,0xfe, 0x0014, NULL), /* Fonts */
    KF(0x33e28130,0x4e1e,0x4676,0x83,0x5a,0x98,0x39,0x5c,0x3b,0xc3,0xbb, 0x0027, NULL), /* Pictures */
    KF(0x4bd8d571,0x6d19,0x48d3,0xbe,0x97,0x42,0x22,0x20,0x08,0x0e,0x43, 0x000d, NULL), /* Music */
    KF(0x18989b1d,0x99b5,0x455b,0x84,0x1c,0xab,0x7c,0x74,0xe4,0xdd,0xfc, 0x000e, NULL), /* Videos */
    KF(0xb6ebfb86,0x6907,0x413c,0x9a,0xf7,0x4f,0xc2,0xab,0xf0,0x7c,0xc5, 0x0036, NULL), /* PublicPictures */
    KF(0x3214fab5,0x9757,0x4298,0xbb,0x61,0x92,0xa9,0xde,0xaa,0x44,0xff, 0x0035, NULL), /* PublicMusic */
    KF(0x2400183a,0x6185,0x49fb,0xa2,0xd8,0x4a,0x39,0x2a,0x60,0x2b,0xa3, 0x0037, NULL), /* PublicVideos */
    KF(0x62ab5d82,0xfdc1,0x4dc3,0xa9,0xdd,0x07,0x0d,0x1d,0x49,0x5d,0x97, 0x0023, NULL), /* ProgramData */
    KF(0x724ef170,0xa42d,0x4fef,0x9f,0x26,0xb6,0x0e,0x84,0x6f,0xba,0x4f, 0x0030, NULL), /* AdminTools */
    KF(0xd0384e7d,0xbac3,0x4797,0x8f,0x14,0xcb,0xa2,0x29,0xb3,0x92,0xb5, 0x002f, NULL), /* CommonAdminTools */
    KF(0x1ac14e77,0x02e7,0x4e5d,0xb7,0x44,0x2e,0xb1,0xae,0x51,0x98,0xb7, 0x0025, NULL), /* System */
    KF(0xf38bf404,0x1d43,0x42f2,0x93,0x05,0x67,0xde,0x0b,0x28,0xfc,0x23, 0x0024, NULL), /* Windows */
    KF(0x905e63b6,0xc1bf,0x494e,0xb2,0x9c,0x65,0xb7,0x32,0xd3,0xd2,0x1a, 0x0026, NULL), /* ProgramFiles */
    KF(0x7c5a40ef,0xa0fb,0x4bfc,0x87,0x4a,0xc0,0xf2,0xe0,0xb9,0xfa,0x8e, 0x002a, NULL), /* ProgramFilesX86 */
    KF(0x374de290,0x123f,0x4565,0x91,0x64,0x39,0xc4,0x92,0x5e,0x46,0x7b, -1, L"\\Downloads"), /* Downloads: no CSIDL on 2000 */
};
#undef KF

EXPORT HRESULT WINAPI SHGetKnownFolderPath(const GUID *id, DWORD flags,
                                           HANDLE token, LPWSTR *out)
{
    if (!id || !out)
        return E_INVALIDARG;
    *out = NULL;
    for (size_t i = 0; i < sizeof(g_known_folders) / sizeof(g_known_folders[0]); i++) {
        if (memcmp(id, &g_known_folders[i].id, sizeof(GUID)) != 0)
            continue;
        WCHAR path[MAX_PATH];
        int csidl = g_known_folders[i].csidl;
        if (csidl < 0)
            csidl = 0x0028; /* profile, suffix appended below */
        (void)token; /* current user only, as Winc passes NULL */
        if (!SHGetSpecialFolderPathW(NULL, path, csidl,
                                     (flags & 0x8000) != 0))
            return E_FAIL;
        if (g_known_folders[i].suffix) {
            if (lstrlenW(path) + lstrlenW(g_known_folders[i].suffix) >= MAX_PATH)
                return E_FAIL;
            lstrcatW(path, g_known_folders[i].suffix);
            if (flags & 0x8000)
                CreateDirectoryW(path, NULL);
        }
        size_t bytes = (lstrlenW(path) + 1) * sizeof(WCHAR);
        LPWSTR copy = (LPWSTR)CoTaskMemAlloc(bytes);
        if (!copy)
            return E_OUTOFMEMORY;
        memcpy(copy, path, bytes);
        *out = copy;
        return S_OK;
    }
    return E_INVALIDARG; /* unknown folder id: caller treats as absent */
}

/* IShellFolder::ParseDisplayName via vtable (slot 3; Release slot 2).
   ILCreateFromPathW is not exported by Win2000's shell32 5.0, and
   SHParseDisplayName is redirected here too so neither depends on
   the shell version. */
typedef HRESULT (WINAPI *PFN_ParseDisplayName)(void *, HWND, void *, LPWSTR,
                                               ULONG *, void **, ULONG *);
typedef ULONG (WINAPI *PFN_Release)(void *);

EXPORT HRESULT WINAPI SHParseDisplayName(LPCWSTR name, void *bind_ctx,
                                         void **pidl, ULONG sfgao_in,
                                         ULONG *sfgao_out)
{
    if (!name || !pidl)
        return E_INVALIDARG;
    *pidl = NULL;
    if (sfgao_out)
        *sfgao_out = 0;
    void *desktop = NULL;
    HRESULT hr = SHGetDesktopFolder(&desktop);
    if (FAILED(hr) || !desktop)
        return FAILED(hr) ? hr : E_FAIL;
    void **vtbl = *(void ***)desktop;
    /* ParseDisplayName may modify the name buffer; hand it a copy. */
    size_t len = lstrlenW(name) + 1;
    LPWSTR copy = (LPWSTR)malloc(len * sizeof(WCHAR));
    if (!copy) {
        ((PFN_Release)vtbl[2])(desktop);
        return E_OUTOFMEMORY;
    }
    memcpy(copy, name, len * sizeof(WCHAR));
    ULONG attrs = sfgao_in;
    hr = ((PFN_ParseDisplayName)vtbl[3])(desktop, NULL, bind_ctx, copy,
                                         NULL, pidl, sfgao_out ? &attrs : NULL);
    if (sfgao_out)
        *sfgao_out = attrs;
    free(copy);
    ((PFN_Release)vtbl[2])(desktop);
    return hr;
}

EXPORT void *WINAPI ILCreateFromPathW(LPCWSTR path)
{
    void *pidl = NULL;
    if (FAILED(SHParseDisplayName(path, NULL, &pidl, 0, NULL)))
        return NULL;
    return pidl;
}

EXPORT void WINAPI ILFree(void *pidl)
{
    CoTaskMemFree(pidl);
}

/* Reveal via explorer /select (SHOpenFolderAndSelectItems is XP+).
   reveal.rs falls back to opening the parent folder on failure. */
EXPORT HRESULT WINAPI SHOpenFolderAndSelectItems(const void *pidl_folder,
                                                 UINT cidl,
                                                 const void **apidl,
                                                 DWORD flags)
{
    (void)flags;
    const void *target = (cidl > 0 && apidl && apidl[0]) ? apidl[0]
                                                         : pidl_folder;
    WCHAR path[MAX_PATH];
    if (!target || !SHGetPathFromIDListW(target, path) || !path[0])
        return E_FAIL;
    WCHAR args[MAX_PATH + 16];
    _snwprintf(args, MAX_PATH + 16, L"/select,\"%s\"", path);
    args[MAX_PATH + 15] = 0;
    HINSTANCE inst = ShellExecuteW(NULL, L"open", L"explorer.exe", args,
                                   NULL, SW_SHOWNORMAL);
    return (LONG_PTR)inst > 32 ? S_OK : E_FAIL;
}

/* Shell item arrays are Vista+; callers degrade (drag-out returns
   None, drop-in falls back to CF_HDROP which is tried first). */
EXPORT HRESULT WINAPI SHCreateItemFromParsingName(LPCWSTR path, void *bind_ctx,
                                                  const GUID *riid, void **out)
{
    (void)path; (void)bind_ctx; (void)riid;
    if (out)
        *out = NULL;
    return E_NOTIMPL_X;
}
EXPORT HRESULT WINAPI SHCreateShellItemArrayFromDataObject(void *data,
                                                           const GUID *riid,
                                                           void **out)
{
    (void)data; (void)riid;
    if (out)
        *out = NULL;
    return E_NOTIMPL_X;
}
EXPORT HRESULT WINAPI SHCreateShellItemArrayFromIDLists(UINT cidl,
                                                        const void **rgpidl,
                                                        void **out)
{
    (void)cidl; (void)rgpidl;
    if (out)
        *out = NULL;
    return E_NOTIMPL_X;
}
EXPORT HRESULT WINAPI SetCurrentProcessExplicitAppUserModelID(LPCWSTR id)
{
    (void)id;
    return S_OK; /* no taskbar grouping identity on Win2000 */
}
/* SHDoDragDrop is XP+ (drag images); ole32 DoDragDrop is the Win2000
   equivalent without the image. Unreachable while the shell-item
   array above fails, but correct if that ever changes. */
EXPORT HRESULT WINAPI SHDoDragDrop(HWND hwnd, void *data, void *source,
                                   DWORD effect)
{
    (void)hwnd;
    DWORD out_effect = 0;
    return DoDragDrop((IDataObject *)data, (IDropSource *)source,
                      effect, &out_effect);
}

/* ---- combase / winrt / path / propsys / bcrypt forward targets ---- */
EXPORT HRESULT WINAPI CoIncrementMTAUsage(void **cookie)
{
    if (cookie)
        *cookie = (void *)(LONG_PTR)1;
    return S_OK;
}
EXPORT HRESULT WINAPI CoDecrementMTAUsage(void *cookie)
{
    (void)cookie;
    return S_OK;
}
EXPORT HRESULT WINAPI RoGetActivationFactory(void *class_id, const GUID *iid,
                                             void **factory)
{
    (void)class_id; (void)iid;
    if (factory)
        *factory = NULL;
    return E_NOTIMPL_X; /* no WinRT; caller degrades */
}
/* Same semantics as the win7 shim's path.c. */
EXPORT HRESULT WINAPI PathCchStripPrefix(WCHAR *path, SIZE_T size)
{
    if (!path || !size || size > 0x8000)
        return E_INVALIDARG;
    if (!_wcsnicmp(path, L"\\\\?\\UNC\\", 8)) {
        if (size < wcslen(path + 8) + 3)
            return E_INVALIDARG;
        memmove(path + 2, path + 8, (wcslen(path + 8) + 1) * sizeof(WCHAR));
        return S_OK;
    }
    if (!wcsncmp(path, L"\\\\?\\", 4) &&
        ((path[4] >= L'A' && path[4] <= L'Z') ||
         (path[4] >= L'a' && path[4] <= L'z')) && path[5] == L':') {
        if (size < wcslen(path + 4) + 1)
            return E_INVALIDARG;
        memmove(path, path + 4, (wcslen(path + 4) + 1) * sizeof(WCHAR));
        return S_OK;
    }
    return S_FALSE;
}
/* PROPVARIANT layout: vt + 3 reserved WORDs, then the value union. */
typedef struct {
    WORD vt;
    WORD r1, r2, r3;
    union {
        void *ptr;
        LONGLONG ll;
    } u;
} PropVariantX;
BSTR WINAPI SysAllocString(const WCHAR *);
BSTR WINAPI SysAllocStringLen(const WCHAR *, UINT);

EXPORT HRESULT WINAPI PropVariantToBSTR(const PropVariantX *pv, BSTR *out)
{
    if (!pv || !out)
        return E_INVALIDARG;
    *out = NULL;
    switch (pv->vt) {
    case 0: /* VT_EMPTY */
        *out = SysAllocString(L"");
        return *out ? S_OK : E_OUTOFMEMORY;
    case 8:  /* VT_BSTR */
    case 31: /* VT_LPWSTR */
        *out = SysAllocString((const WCHAR *)pv->u.ptr);
        return *out ? S_OK : E_OUTOFMEMORY;
    case 30: { /* VT_LPSTR */
        const char *s = (const char *)pv->u.ptr;
        if (!s) {
            *out = SysAllocString(L"");
            return *out ? S_OK : E_OUTOFMEMORY;
        }
        int need = MultiByteToWideChar(CP_ACP, 0, s, -1, NULL, 0);
        if (!need)
            return E_FAIL;
        *out = SysAllocStringLen(NULL, need - 1);
        if (!*out)
            return E_OUTOFMEMORY;
        MultiByteToWideChar(CP_ACP, 0, s, -1, *out, need);
        return S_OK;
    }
    default:
        return E_NOTIMPL_X;
    }
}
/* bcrypt.dll forward target (winc-pty). */
EXPORT LONG WINAPI BCryptGenRandom(void *alg, BYTE *buf, ULONG len,
                                   ULONG flags)
{
    (void)alg; (void)flags;
    if (!buf && len)
        return (LONG)0xC000000D; /* STATUS_INVALID_PARAMETER */
    return fill_random(buf, len) ? 0 : (LONG)0xC0000001;
}


/* ================================================================== */

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)inst;
    (void)reserved;
    if (reason == DLL_THREAD_DETACH || reason == DLL_PROCESS_DETACH)
        fls_thread_detach();
    return TRUE;
}
