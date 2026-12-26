/* What a thread leaves behind when it ends, and when pthread_join() may return.
 *
 * - no memory: the task's VM regions are counted before and after many threads
 * - no Mach port name: the kernel drops the name the thread had for itself
 *   (_bsdthread_terminate() in libpthread's kern/kern_support.c)
 * - a stack given with pthread_attr_setstack() belongs to the program again once pthread_join()
 *   has returned (POSIX), so it can be unmapped at once
 * - sigaltstack() still works in the destructors of a thread that is ending
 *
 * clang -o thread-exit-resources thread-exit-resources.c && ./thread-exit-resources
 */
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define THREADS 500
#define STACK_SIZE (256 * 1024)

static int failures;
static int ended;
static pthread_key_t key;
static int altstack_errors;

static void check(int ok, const char* name, const char* kind, long before, long after)
{
	printf("%s %s (%s): %ld before, %ld after\n", ok ? "PASS" : "FAIL", name, kind, before, after);
	failures += !ok;
}

static long regions(void)
{
	mach_vm_address_t address = 0;
	mach_vm_size_t size;
	long count = 0;

	for (;; address += size, count++) {
		vm_region_basic_info_data_64_t info;
		mach_msg_type_number_t length = VM_REGION_BASIC_INFO_COUNT_64;
		mach_port_t object;

		if (mach_vm_region(mach_task_self(), &address, &size, VM_REGION_BASIC_INFO_64,
				(vm_region_info_t) &info, &length, &object) != KERN_SUCCESS)
			return count;
	}
}

static long port_names(void)
{
	mach_port_name_array_t names;
	mach_port_type_array_t types;
	mach_msg_type_number_t names_count, types_count;

	if (mach_port_names(mach_task_self(), &names, &names_count, &types, &types_count) != KERN_SUCCESS)
		return -1;
	vm_deallocate(mach_task_self(), (vm_address_t) names, names_count * sizeof(*names));
	vm_deallocate(mach_task_self(), (vm_address_t) types, types_count * sizeof(*types));
	return names_count;
}

enum kind { JOINED, DETACHED, EXITS, CANCELLED, OWN_ALTSTACK, KINDS };
static const char* const kind_names[] = { "joined", "detached", "pthread_exit", "cancelled", "own sigaltstack" };

/* The alternate stack this thread installed is still reported, and can be taken away. */
static void remove_altstack(void* memory)
{
	stack_t current, off = { .ss_flags = SS_DISABLE, .ss_size = SIGSTKSZ };

	if (sigaltstack(NULL, &current) != 0 || (current.ss_flags & SS_DISABLE) || current.ss_sp != memory)
		altstack_errors++;
	if (sigaltstack(&off, NULL) != 0 || sigaltstack(NULL, &current) != 0 || !(current.ss_flags & SS_DISABLE))
		altstack_errors++;
	free(memory);
}

static void* body(void* arg)
{
	enum kind kind = (enum kind) (long) arg;

	if (kind == OWN_ALTSTACK) {
		stack_t stack = { .ss_sp = malloc(SIGSTKSZ), .ss_size = SIGSTKSZ };
		if (sigaltstack(&stack, NULL) != 0)
			altstack_errors++;
		pthread_setspecific(key, stack.ss_sp);
	}
	__atomic_add_fetch(&ended, 1, __ATOMIC_RELEASE);
	if (kind == EXITS)
		pthread_exit(NULL);
	while (kind == CANCELLED)
		sleep(100);
	return NULL;
}

static void run(enum kind kind, int count)
{
	ended = 0;
	for (int i = 0; i < count; i++) {
		pthread_t thread;
		int error = pthread_create(&thread, NULL, body, (void*) (long) kind);

		if (error != 0) {
			printf("FAIL pthread_create: %s\n", strerror(error));
			exit(1);
		}
		if (kind == DETACHED)
			pthread_detach(thread);
		if (kind == DETACHED || kind == CANCELLED) {
			while (__atomic_load_n(&ended, __ATOMIC_ACQUIRE) <= i)
				usleep(20);
		}
		if (kind == CANCELLED)
			pthread_cancel(thread);
		if (kind != DETACHED)
			pthread_join(thread, NULL);
	}
	usleep(200000); /* a detached thread may still be ending */
}

static void* on_own_stack(void* arg)
{
	usleep((useconds_t) (long) arg); /* so that the joiner is waiting when the thread ends */
	return arg;
}

static void* own_stacks(void* arg)
{
	for (long i = 0; i < 1500; i++) {
		char* stack = mmap(NULL, STACK_SIZE, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
		pthread_attr_t attr;
		pthread_t thread;
		void* result = NULL;

		pthread_attr_init(&attr);
		pthread_attr_setstack(&attr, stack, STACK_SIZE);
		if (pthread_create(&thread, &attr, on_own_stack, (void*) (100 + i % 100)) != 0
				|| pthread_join(thread, &result) != 0 || result != (void*) (100 + i % 100))
			return (void*) 1;
		munmap(stack, STACK_SIZE);
		pthread_attr_destroy(&attr);
	}
	return NULL;
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	pthread_key_create(&key, remove_altstack);

	for (int kind = 0; kind < KINDS; kind++) {
		run((enum kind) kind, 20); /* what is allocated once */
		long names = port_names(), memory = regions();
		run((enum kind) kind, THREADS);
		long names_after = port_names(), memory_after = regions();
		check(memory_after < memory + THREADS / 10, "memory regions", kind_names[kind], memory, memory_after);
		check(names_after < names + THREADS / 10, "port names", kind_names[kind], names, names_after);
	}
	check(altstack_errors == 0, "sigaltstack in a destructor", "errors", 0, altstack_errors);

	pthread_t makers[4];
	long errors = 0;
	for (int i = 0; i < 4; i++)
		pthread_create(&makers[i], NULL, own_stacks, NULL);
	for (int i = 0; i < 4; i++) {
		void* result;
		pthread_join(makers[i], &result);
		errors += (long) result;
	}
	check(errors == 0, "stack unmapped right after pthread_join", "errors", 0, errors);

	printf(failures ? "FAILED\n" : "OK\n");
	return failures != 0;
}
