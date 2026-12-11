#include "aimon_alarm_owner.h"

BOOL alarm_owner_open(AlarmOwner *owner, const WCHAR *mutex_name, const WCHAR *request_name)
{
    ZeroMemory(owner, sizeof(*owner));
    owner->mutex = CreateMutexW(NULL, FALSE, mutex_name);
    if (!owner->mutex) return FALSE;
    owner->request = CreateEventW(NULL, FALSE, FALSE, request_name);
    if (!owner->request) { CloseHandle(owner->mutex); owner->mutex = NULL; return FALSE; }
    return TRUE;
}

int alarm_owner_try(AlarmOwner *owner)
{
    DWORD result;
    if (!owner->mutex) return -1;
    if (owner->held) return 1;
    result = WaitForSingleObject(owner->mutex, 0);
    if (result == WAIT_TIMEOUT) return 0;
    if (result != WAIT_OBJECT_0 && result != WAIT_ABANDONED) return -1;
    owner->held = TRUE;
    return 1;
}

BOOL alarm_owner_request(AlarmOwner *owner) { return owner->request && SetEvent(owner->request); }
BOOL alarm_owner_requested(AlarmOwner *owner) { return owner->request && WaitForSingleObject(owner->request, 0) == WAIT_OBJECT_0; }
void alarm_owner_clear_request(AlarmOwner *owner) { if (owner->request) ResetEvent(owner->request); }
void alarm_owner_close(AlarmOwner *owner)
{
    if (owner->held) ReleaseMutex(owner->mutex);
    if (owner->mutex) CloseHandle(owner->mutex);
    if (owner->request) CloseHandle(owner->request);
    ZeroMemory(owner, sizeof(*owner));
}
