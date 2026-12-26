#include <darling/emulation/xnu_syscall/bsd/impl/bsdthread/bsdthread_terminate.h>

#include <sys/errno.h>
#include <stddef.h>
#include <stdint.h>

#include <darling/emulation/xnu_syscall/bsd/impl/bsdthread/bsdthread_register.h>
#include <darling/emulation/common/base.h>
#include <darling/emulation/conversion/errno.h>
#include <darling/emulation/linux_premigration/linux-syscalls/linux.h>
#include <darling/emulation/linux_premigration/elfcalls_wrapper.h>
#include <darling/emulation/linux_premigration/signal/sigexc.h>
#include <darling/emulation/conversion/mman/duct_mman.h>
#include <darling/emulation/xnu_syscall/bsd/impl/mman/mman.h>
#include <darling/emulation/common/guarded/table.h>
#include <darling/emulation/other/mach/lkm.h>
#include <darling/emulation/xnu_syscall/bsd/impl/psynch/psynch_inproc.h>

int bsdthread_terminate_trap(
                uintptr_t stackaddr,
                unsigned long freesize,
                int thread,
                int sem);
int semaphore_signal_trap_impl(int signal_name);

extern void _xtrace_thread_exit(void);

#if !defined(VARIANT_DYLD) && defined(BSDTHREAD_WRAP_LINUX_PTHREAD)
extern int task_self_trap_impl(void);
extern int _kernelrpc_mach_port_deallocate_trap_impl(int target, int name);

struct thread_exit
{
	void* stackaddr;
	unsigned long freesize;
	void* own_stack; // the stack this runs on, or NULL for the one the thread had
	unsigned long own_stack_size;
	int port;
	int join_sem;
};

// The end of a thread, in the order of XNU's _bsdthread_terminate(): the thread's stack, the joiner's
// semaphore, the thread's name for its own port. A joiner may already have freed the TSD.
static void finish_thread(void* arg)
{
	const struct thread_exit exit = *(const struct thread_exit*) arg;
	void* freeaddr = exit.stackaddr;
	unsigned long freesize = exit.freesize;

	if (exit.own_stack != NULL)
	{
		if (freesize != 0)
			sys_munmap(freeaddr, freesize);
		freeaddr = exit.own_stack;
		freesize = exit.own_stack_size;
	}

	if (exit.join_sem != 0)
		semaphore_signal_trap_impl(exit.join_sem);
	if (exit.port != 0)
		_kernelrpc_mach_port_deallocate_trap_impl(task_self_trap_impl(), exit.port);

	// point of no return; let xtrace know
	_xtrace_thread_exit();

	// we can also unguard the RPC FD for this thread now
	guard_table_remove(mach_driver_get_fd());

	// unmaps what it is given once the thread is on its Linux stack
	__darling_thread_terminate(freeaddr, freesize, pthread_obj_size);
	__builtin_unreachable();
}
#endif

long sys_bsdthread_terminate(void* stackaddr, unsigned long freesize, int port,
		int join_sem)
{
#ifndef VARIANT_DYLD
#ifdef BSDTHREAD_WRAP_LINUX_PTHREAD
	const linux_sigset_t all = ~(linux_sigset_t) 0;
	struct thread_exit exit = {
		.stackaddr = stackaddr, .freesize = freesize, .port = port, .join_sem = join_sem,
	};

	LINUX_SYSCALL(__NR_rt_sigprocmask, 2 /* LINUX_SIG_SETMASK */, &all, NULL, sizeof(all));

	// the in-process psynch state of this thread can go to the next thread
	psynch_inproc_thread_exit();

	// A stack the application allocated is its own again as soon as pthread_join() returns, so the thread
	// must be off it before the joiner is woken. The thread's alternate signal stack serves for the rest,
	// and goes with the thread. The main thread never ends on Linux and keeps both.
	if (LINUX_SYSCALL0(__NR_getpid) != LINUX_SYSCALL0(__NR_gettid)
			&& sigexc_take_exiting_stack(&exit.own_stack, &exit.own_stack_size))
		sigexc_call_on_stack(((uintptr_t) exit.own_stack + exit.own_stack_size) & ~(uintptr_t) 15,
				finish_thread, &exit);
	finish_thread(&exit);
	__builtin_unreachable();
#else
	return bsdthread_terminate_trap((uintptr_t) stackaddr, freesize,
			port, join_sem);
#endif
#else
	return -ENOSYS;
#endif
}
