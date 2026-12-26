/* System V shared memory: shmget, shmat, shmdt, shmctl.
 *
 * Expected results: XSI and XNU's bsd/kern/sysv_shm.c, for example that a segment marked for removal
 * can no longer be reached by its id although it still has users.
 *
 * clang -o sysv-shared-memory sysv-shared-memory.c && ./sysv-shared-memory
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #cond, errno); failures++; } } while (0)
#define CHECK_ERR(call, err) do { errno = 0; long r_ = (long)(call); if (r_ != -1 || errno != (err)) { printf("FAIL line %d: %s: got %ld errno %d, want errno %d\n", __LINE__, #call, r_, errno, (err)); failures++; } } while (0)

int main(void) {
	key_t key = 0x50504000 | (getpid() & 0xfff);
	CHECK_ERR(shmget(key, 100, 0600), ENOENT);
	int id = shmget(key, 5000, IPC_CREAT | IPC_EXCL | 0600);
	CHECK(id >= 0);
	if (id < 0) return 1;
	CHECK(shmget(key, 100, 0600) == id);
	CHECK(shmget(key, 5000, IPC_CREAT | 0600) == id);
	CHECK_ERR(shmget(key, 5000, IPC_CREAT | IPC_EXCL | 0600), EEXIST);
	CHECK_ERR(shmget(key, 5001 + 3 * getpagesize(), 0600), EINVAL); // larger than it is
	CHECK_ERR(shmget(IPC_PRIVATE, 0, IPC_CREAT | 0600), EINVAL);

	char *a = shmat(id, NULL, 0), *b = shmat(id, NULL, SHM_RDONLY);
	CHECK(a != (void *)-1 && b != (void *)-1 && a != b);
	CHECK(a[0] == 0 && a[4999] == 0);
	strcpy(a, "from the parent");
	CHECK(!strcmp(b, "from the parent"));

	struct shmid_ds ds; time_t now = time(NULL);
	memset(&ds, 0xee, sizeof ds);
	CHECK(shmctl(id, IPC_STAT, &ds) == 0);
	CHECK(ds.shm_segsz == 5000 && ds.shm_nattch == 2 && ds.shm_cpid == getpid() && ds.shm_lpid == getpid());
	CHECK(ds.shm_perm.uid == geteuid() && ds.shm_perm.cuid == geteuid() && (ds.shm_perm.mode & 0777) == 0600);
	CHECK(ds.shm_atime >= now - 5 && ds.shm_atime <= now + 5 && ds.shm_dtime == 0 && ds.shm_ctime >= now - 5);

	pid_t child = fork();
	if (child == 0) { // the attachments are inherited, and another process finds it by the key
		char *c = shmat(shmget(key, 1, 0600), NULL, 0);
		int bad = strcmp(a, "from the parent") || c == (void *)-1 || strcmp(c, "from the parent");
		if (!bad) { strcpy(c, "from the child"); bad = shmdt(c) != 0; }
		_exit(bad);
	}
	int status = -1;
	CHECK(waitpid(child, &status, 0) == child && status == 0);
	CHECK(!strcmp(a, "from the child"));

	ds.shm_perm.mode = 0640;
	CHECK(shmctl(id, IPC_SET, &ds) == 0 && shmctl(id, IPC_STAT, &ds) == 0 && (ds.shm_perm.mode & 0777) == 0640);
	CHECK(shmdt(b) == 0);
	CHECK_ERR(shmdt(b), EINVAL);
	CHECK(shmctl(id, IPC_STAT, &ds) == 0 && ds.shm_nattch == 1 && ds.shm_dtime != 0);
	CHECK_ERR(shmctl(id, 77, &ds), EINVAL);
	CHECK_ERR(shmctl(id, IPC_STAT, (struct shmid_ds *)8), EFAULT);

	CHECK(shmctl(id, IPC_RMID, NULL) == 0);
	CHECK(!strcmp(a, "from the child")); // whoever has it keeps it
	CHECK_ERR(shmat(id, NULL, 0), EINVAL);
	CHECK_ERR(shmctl(id, IPC_STAT, &ds), EINVAL);
	CHECK_ERR(shmctl(id, IPC_RMID, NULL), EINVAL);
	CHECK_ERR(shmget(key, 100, 0600), ENOENT);
	CHECK(shmdt(a) == 0);
	CHECK_ERR(shmat(-1, NULL, 0), EINVAL);
	if (!failures) printf("ok\n");
	return failures != 0;
}
