#include <darling/emulation/xnu_syscall/bsd/impl/sysv_shm/shm.h>

#include <darling/emulation/common/base.h>
#include <darling/emulation/conversion/errno.h>
#include <darling/emulation/conversion/duct_errno.h>
#include <darling/emulation/conversion/iovec.h>
#include <darling/emulation/linux_premigration/linux-syscalls/linux.h>
#include <darling/emulation/xnu_syscall/bsd/impl/unistd/getuid.h>

// System V shared memory. The keys, the permission bits, IPC_CREAT, IPC_EXCL, SHM_RDONLY, SHM_RND and the three commands
// have the same values on both systems.

#define IPC_CREAT 01000
#define IPC_EXCL 02000
#define IPC_RMID 0
#define IPC_SET 1
#define IPC_STAT 2
#define SHM_RDONLY 010000
#define SHM_RND 020000

#define LINUX_SHM_DEST 01000 // removed, and waiting for the last one to detach
#define SHMSEG_ALLOCATED 0x0800 // bsd/kern/sysv_shm.c leaves this in the mode that IPC_STAT returns

// Copies to or from the caller's buffer, giving EFAULT for a bad one instead of crashing
static long copy_user(int nr, void* local, void* user, unsigned long size)
{
	struct linux_iovec from = { (LINUX_PTR(void*)) local, size };
	struct linux_iovec to = { (LINUX_PTR(void*)) user, size };
	long ret = LINUX_SYSCALL(nr, LINUX_SYSCALL0(__NR_getpid), &from, 1, &to, 1, 0);

	if (ret < 0)
		return errno_linux_to_bsd(ret);
	return ret == (long) size ? 0 : -EFAULT;
}

// A segment that was removed can still be reached by its id on Linux until the last one detaches. For XNU it's gone.
static long find(int id, struct linux_shmid_ds* ds)
{
	long ret = LINUX_SYSCALL(__NR_shmctl, id, IPC_STAT, ds);

	if (ret < 0)
		return errno_linux_to_bsd(ret);
	return (ds->shm_perm.mode & LINUX_SHM_DEST) ? -EINVAL : 0;
}

// The kernel knows the caller by another number than programs do. stat() says of every file that it is the caller's; here
// only what really belongs to the caller does.
static uint32_t owner(uint32_t id, uint32_t kernels, int32_t callers)
{
	return id == kernels ? (uint32_t) callers : id;
}

long sys_shmget(int32_t key, unsigned long size, int flags)
{
	// other bits mean huge pages to Linux
	long ret = LINUX_SYSCALL(__NR_shmget, key, size, flags & (0777 | IPC_CREAT | IPC_EXCL));

	return ret < 0 ? errno_linux_to_bsd(ret) : ret;
}

long sys_shmat(int id, const void* address, int flags)
{
	struct linux_shmid_ds ds = {0};
	long ret = find(id, &ds);

	// who may write but not read, or the other way round, learns that from shmat
	if (ret == -EINVAL)
		return ret;

	ret = LINUX_SYSCALL(__NR_shmat, id, address, flags & (SHM_RDONLY | SHM_RND));
	return ((unsigned long) ret > -4096UL) ? errno_linux_to_bsd(ret) : ret;
}

long sys_shmdt(const void* address)
{
	long ret = LINUX_SYSCALL(__NR_shmdt, address);

	return ret < 0 ? errno_linux_to_bsd(ret) : ret;
}

long sys_shmctl(int id, int cmd, struct bsd_shmid_ds* buf)
{
	struct linux_shmid_ds ds = {0};
	struct bsd_shmid_ds bsd = {0};
	int32_t uid, gid;
	long ret;

	if (cmd != IPC_RMID && cmd != IPC_SET && cmd != IPC_STAT)
		return -EINVAL;

	ret = find(id, &ds);
	if (ret && (cmd == IPC_STAT || ret == -EINVAL))
		return ret;

	__getuidgid(&uid, &gid);
	uint32_t kernel_uid = LINUX_SYSCALL0(__NR_geteuid), kernel_gid = LINUX_SYSCALL0(__NR_getegid);

	switch (cmd)
	{
		case IPC_STAT:
			bsd.shm_perm.uid = owner(ds.shm_perm.uid, kernel_uid, uid);
			bsd.shm_perm.gid = owner(ds.shm_perm.gid, kernel_gid, gid);
			bsd.shm_perm.cuid = owner(ds.shm_perm.cuid, kernel_uid, uid);
			bsd.shm_perm.cgid = owner(ds.shm_perm.cgid, kernel_gid, gid);
			bsd.shm_perm.mode = (ds.shm_perm.mode & 0777) | SHMSEG_ALLOCATED;
			bsd.shm_perm._seq = ds.shm_perm.seq;
			bsd.shm_perm._key = ds.shm_perm.key;
			bsd.shm_segsz = ds.shm_segsz;
			bsd.shm_lpid = ds.shm_lpid;
			bsd.shm_cpid = ds.shm_cpid;
			bsd.shm_nattch = ds.shm_nattch > 0xffff ? 0xffff : ds.shm_nattch;
			bsd.shm_atime = ds.shm_atime;
			bsd.shm_dtime = ds.shm_dtime;
			bsd.shm_ctime = ds.shm_ctime;
			return copy_user(__NR_process_vm_writev, &bsd, buf, sizeof(bsd));

		case IPC_SET:
			ret = copy_user(__NR_process_vm_readv, &bsd, buf, sizeof(bsd));
			if (ret)
				return ret;
			ds.shm_perm.uid = owner(bsd.shm_perm.uid, uid, kernel_uid);
			ds.shm_perm.gid = owner(bsd.shm_perm.gid, gid, kernel_gid);
			ds.shm_perm.mode = bsd.shm_perm.mode & 0777;
			ret = LINUX_SYSCALL(__NR_shmctl, id, IPC_SET, &ds);
			break;

		default:
			ret = LINUX_SYSCALL(__NR_shmctl, id, IPC_RMID, (void*) 0);
	}
	return ret < 0 ? errno_linux_to_bsd(ret) : 0;
}
