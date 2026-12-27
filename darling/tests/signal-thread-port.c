/* A signal must not change how many references the task has to the port of the thread that takes it.
 *
 * Only mach_thread_self() adds a reference, and its caller gives it back with mach_port_deallocate()
 * (mach_init.h, mach_port_deallocate()). A reference that a signal leaves behind keeps the name of
 * the port in the task after the thread has ended.
 *
 * clang -o signal-thread-port signal-thread-port.c && ./signal-thread-port
 */
#include <mach/mach.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

#define TIMES 500

static int failures;
static volatile sig_atomic_t handled;
static volatile int stop;

static int references(mach_port_t thread)
{
	mach_port_urefs_t count = 0;
	kern_return_t kr = mach_port_get_refs(mach_task_self(), thread, MACH_PORT_RIGHT_SEND, &count);

	return kr == KERN_SUCCESS ? (int) count : -1;
}

static void check(const char* name, int before, int after)
{
	int ok = before > 0 && after == before;

	printf("%s %s: %d references before, %d after\n", ok ? "PASS" : "FAIL", name, before, after);
	failures += !ok;
}

static void handler(int signal)
{
	(void) signal;
	handled++;
}

static void* spin(void* arg)
{
	while (!stop)
		usleep(1000);
	return arg;
}

int main(void)
{
	mach_port_t self = pthread_mach_thread_np(pthread_self());
	int before = references(self);

	signal(SIGUSR1, handler);
	for (int i = 0; i < TIMES; i++)
		raise(SIGUSR1);
	check("handled signals", before, references(self));
	if (handled != TIMES) {
		printf("FAIL %d of %d signals were handled\n", (int) handled, TIMES);
		failures++;
	}

	pthread_t other;
	pthread_create(&other, NULL, spin, NULL);
	mach_port_t port = pthread_mach_thread_np(other);
	before = references(port);
	for (int i = 0; i < TIMES; i++) {
		if (thread_suspend(port) != KERN_SUCCESS || thread_resume(port) != KERN_SUCCESS) {
			printf("FAIL the thread could not be suspended and resumed\n");
			failures++;
			break;
		}
	}
	check("suspensions", before, references(port));
	stop = 1;
	pthread_join(other, NULL);

	printf(failures ? "FAILED\n" : "OK\n");
	return failures != 0;
}
