#include <windows.h>
#include <string.h>
/* api-ms-win-core-synch-l1-2-0 (Win8+) shim for Win7/2008R2:
   WaitOnAddress / WakeByAddressSingle / WakeByAddressAll.
   That API set contains exactly these three functions; Rust std's
   parking lot (Mutex/Condvar) imports them, so official Winc code
   plugins fail to load on 2008 R2 without this DLL.
   Implementation: hashed buckets of waiter nodes, each waiter sleeps
   on its own auto-reset event. The value comparison and the enqueue
   happen under the bucket lock, and wakers dequeue under the same
   lock, so a wakeup cannot be lost between check and wait. */

#define BUCKETS 64

typedef struct Waiter {
    const void *address;
    HANDLE event;
    int woken;
    struct Waiter *next;
} Waiter;

static CRITICAL_SECTION g_locks[BUCKETS];
static Waiter *g_waiters[BUCKETS];
static volatile LONG g_ready = 0;

static void init_once(void)
{
    if (InterlockedCompareExchange(&g_ready, 1, 0) == 0) {
        for (int i = 0; i < BUCKETS; i++)
            InitializeCriticalSection(&g_locks[i]);
        InterlockedExchange(&g_ready, 2);
    } else {
        while (InterlockedCompareExchange(&g_ready, 2, 2) != 2)
            SwitchToThread();
    }
}

static unsigned bucket_of(const void *address)
{
    ULONG_PTR v = (ULONG_PTR)address >> 4;
    v ^= v >> 16;
    return (unsigned)(v & (BUCKETS - 1));
}

__declspec(dllexport) BOOL WINAPI WaitOnAddress(volatile VOID *address,
                                                PVOID compare,
                                                SIZE_T size,
                                                DWORD milliseconds)
{
    if (!address || !compare ||
        (size != 1 && size != 2 && size != 4 && size != 8)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    init_once();
    unsigned b = bucket_of(address);
    EnterCriticalSection(&g_locks[b]);
    if (memcmp((const void *)address, compare, size) != 0) {
        LeaveCriticalSection(&g_locks[b]);
        return TRUE;
    }
    if (milliseconds == 0) {
        LeaveCriticalSection(&g_locks[b]);
        SetLastError(ERROR_TIMEOUT);
        return FALSE;
    }
    Waiter waiter;
    waiter.address = address;
    waiter.woken = 0;
    waiter.event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!waiter.event) {
        LeaveCriticalSection(&g_locks[b]);
        return FALSE;
    }
    waiter.next = g_waiters[b];
    g_waiters[b] = &waiter;
    LeaveCriticalSection(&g_locks[b]);

    DWORD result = WaitForSingleObject(waiter.event, milliseconds);

    EnterCriticalSection(&g_locks[b]);
    if (!waiter.woken) {
        /* Timed out (or wait failed) while still queued: dequeue.
           A waker needs this lock to find the node, so after removal
           nobody else can touch the event and closing it is safe. */
        Waiter **link = &g_waiters[b];
        while (*link && *link != &waiter)
            link = &(*link)->next;
        if (*link)
            *link = waiter.next;
    }
    int woken = waiter.woken;
    LeaveCriticalSection(&g_locks[b]);
    CloseHandle(waiter.event);

    if (woken || result == WAIT_OBJECT_0)
        return TRUE;
    if (result == WAIT_TIMEOUT)
        SetLastError(ERROR_TIMEOUT);
    return FALSE;
}

static void wake(const void *address, int all)
{
    if (!address)
        return;
    init_once();
    unsigned b = bucket_of(address);
    EnterCriticalSection(&g_locks[b]);
    Waiter **link = &g_waiters[b];
    while (*link) {
        Waiter *waiter = *link;
        if (waiter->address == address) {
            *link = waiter->next;
            waiter->woken = 1;
            /* Set under the lock: the waiter closes the event only
               after re-acquiring it, so the handle stays valid. */
            SetEvent(waiter->event);
            if (!all)
                break;
        } else {
            link = &waiter->next;
        }
    }
    LeaveCriticalSection(&g_locks[b]);
}

__declspec(dllexport) VOID WINAPI WakeByAddressSingle(PVOID address)
{
    wake(address, 0);
}

__declspec(dllexport) VOID WINAPI WakeByAddressAll(PVOID address)
{
    wake(address, 1);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p)
{
    (void)h; (void)r; (void)p;
    return TRUE;
}
