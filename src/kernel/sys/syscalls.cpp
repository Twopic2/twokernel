#include "arch/x86-64/arch/arch_syscalls.hpp"
#include "arch/x86-64/arch/cpu.hpp"
#include "sys/syscalls.hpp"

namespace Syscalls {
    extern "C" x86::ArchIrq::IrqFrame* do_syscall_64(x86::Syscalls::SyscallFrame* frame) {
        auto& scheduler = x86::Proc::Scheduler::g_scheduler;
        scheduler.reclaim_exited_stack();
        auto syscall_num = frame->num();

        if (syscall_num >= MAX_SYSCALLS || !global_syscall[syscall_num]) {
            return nullptr;
        }

        const auto* previous = scheduler.curr_thread;
        *frame->ret() = global_syscall[syscall_num](frame);
        return scheduler.curr_thread != previous ? &scheduler.curr_thread->registers : nullptr;
    }

    // TODO: stubs until user memory mapping lands
    auto write(x86::Syscalls::SyscallFrame*) -> std::uint64_t {
        return 0;
    }

    auto brk(x86::Syscalls::SyscallFrame*) -> std::uint64_t {
        return 0;
    }
}
