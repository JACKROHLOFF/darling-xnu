#ifndef LINUX_SYSV_SHM_H
#define LINUX_SYSV_SHM_H

#include <stdint.h>

#include <darling/emulation/conversion/sysv_shm/shmctl.h>

long sys_shmget(int32_t key, unsigned long size, int flags);
long sys_shmat(int id, const void* address, int flags);
long sys_shmdt(const void* address);
long sys_shmctl(int id, int cmd, struct bsd_shmid_ds* buf);

#endif // LINUX_SYSV_SHM_H
