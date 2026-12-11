#ifndef AIMON_ALARM_OWNER_H
#define AIMON_ALARM_OWNER_H

#include <windows.h>

/* Ownership must be acquired and released by the same thread. Names identify one
   Windows session; tests pass private names so they never affect the running app. */
typedef struct { HANDLE mutex, request; BOOL held; } AlarmOwner;
BOOL alarm_owner_open(AlarmOwner *owner, const WCHAR *mutex_name, const WCHAR *request_name);
int alarm_owner_try(AlarmOwner *owner);  /* 1 acquired, 0 busy, -1 error */
BOOL alarm_owner_request(AlarmOwner *owner);
BOOL alarm_owner_requested(AlarmOwner *owner);
void alarm_owner_clear_request(AlarmOwner *owner);
void alarm_owner_close(AlarmOwner *owner);

#endif
