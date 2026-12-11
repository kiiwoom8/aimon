/* Uses private per-process names; does not touch a running Aimon instance. */
#include "../aimon_alarm_owner.h"
#include <stdio.h>

typedef struct {
    WCHAR mutex_name[96], event_name[96];
    HANDLE tried, released;
    int first, second;
} Fixture;

static DWORD WINAPI contender(LPVOID arg)
{
    Fixture *f = (Fixture *)arg;
    AlarmOwner owner;
    if (!alarm_owner_open(&owner, f->mutex_name, f->event_name)) return 1;
    f->first = alarm_owner_try(&owner);
    alarm_owner_request(&owner);
    SetEvent(f->tried);
    if (WaitForSingleObject(f->released, 5000) != WAIT_OBJECT_0) { alarm_owner_close(&owner); return 2; }
    f->second = alarm_owner_try(&owner);
    alarm_owner_close(&owner);
    return 0;
}

/* Leave the mutex owned when this thread exits: another owner must recover it. */
static DWORD WINAPI abandon(LPVOID arg)
{
    Fixture *f = (Fixture *)arg;
    AlarmOwner owner;
    if (!alarm_owner_open(&owner, f->mutex_name, f->event_name)) return 1;
    if (alarm_owner_try(&owner) != 1) { alarm_owner_close(&owner); return 2; }
    CloseHandle(owner.mutex);
    CloseHandle(owner.request);
    return 0;
}

int main(void)
{
    Fixture f;
    AlarmOwner owner;
    HANDLE worker;
    DWORD code = 1;
    int ok = 1;
    ZeroMemory(&f, sizeof(f));
    _snwprintf(f.mutex_name, 96, L"Local\\AimonOwnerTest-%lu", (unsigned long)GetCurrentProcessId());
    _snwprintf(f.event_name, 96, L"Local\\AimonOwnerRequestTest-%lu", (unsigned long)GetCurrentProcessId());
    f.tried = CreateEventW(NULL, TRUE, FALSE, NULL);
    f.released = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!f.tried || !f.released || !alarm_owner_open(&owner, f.mutex_name, f.event_name)) return 1;
    if (alarm_owner_try(&owner) != 1) return 1;
    worker = CreateThread(NULL, 0, contender, &f, 0, NULL);
    if (!worker) return 1;
    ok = WaitForSingleObject(f.tried, 5000) == WAIT_OBJECT_0 && f.first == 0 && alarm_owner_requested(&owner);
    alarm_owner_close(&owner);
    SetEvent(f.released);
    if (WaitForSingleObject(worker, 5000) != WAIT_OBJECT_0 || !GetExitCodeThread(worker, &code)) ok = 0;
    if (code != 0 || f.second != 1) ok = 0;
    CloseHandle(worker); CloseHandle(f.tried); CloseHandle(f.released);

    /* A crashed owner releases the kernel mutex as abandoned. */
    if (!alarm_owner_open(&owner, f.mutex_name, f.event_name)) return 1;
    worker = CreateThread(NULL, 0, abandon, &f, 0, NULL);
    if (!worker || WaitForSingleObject(worker, 5000) != WAIT_OBJECT_0 ||
        !GetExitCodeThread(worker, &code) || code != 0 || alarm_owner_try(&owner) != 1) ok = 0;
    if (worker) CloseHandle(worker);
    alarm_owner_close(&owner);

    /* The event is only a hint: it remains signalled after a requester exits.
       Guard integration must check a live requester before acting on it. */
    {
        AlarmOwner old, successor, requester;
        if (!alarm_owner_open(&old, f.mutex_name, f.event_name) || alarm_owner_try(&old) != 1 ||
            !alarm_owner_open(&successor, f.mutex_name, f.event_name) ||
            !alarm_owner_open(&requester, f.mutex_name, f.event_name)) return 1;
        if (!alarm_owner_request(&requester)) ok = 0;
        alarm_owner_close(&requester);
        alarm_owner_close(&old);
        if (alarm_owner_try(&successor) != 1 || !alarm_owner_requested(&successor)) ok = 0;
        alarm_owner_close(&successor);
    }
    printf("alarm owner handoff: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
