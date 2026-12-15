#include "arch/x86-64/proc/process.hpp"
#include "arch/x86-64/arch/arch_irq.hpp"
#include "arch/x86-64/proc/scheduler.hpp"
#include "arch/x86-64/proc/thread.hpp"
#include "libc/string.hpp"
#include "limine/requests.hpp"
#include "memory/address_space.hpp"
#include "memory/vmm.hpp"
#include "util/kernel_logger.hpp"
#include <cstdint>

using namespace x86::Proc::Scheduler;
using namespace Memory::Vmm;
using namespace Memory::AddrSpace;

namespace x86::Proc::Process {
    ProcessBlock::ProcessBlock(std::string_view name, bool user) :
    address_space(user), is_user(user), m_name(name) {
        Util::IrqRAIGaurd irq {};

        status = ProcStats::Ready;
        total_pid++;
        pid = total_pid;
    }

    ProcessBlock::ProcessBlock() : ProcessBlock({}, false) {}

    void ProcessBlock::add_thread(Thread::ThreadBlock* thread) {
        Util::IrqRAIGaurd irq {};
        if (is_user) {
            const auto stack_top = user_stack_location();
            const auto [base, size] = base_and_bound_calculations(stack_top);

            const auto stack = allocate(VmemLocFlag::STACK, reinterpret_cast<void*>(base), size, PRESENT | USER | WRITEABLE | NX);
            
            const auto pa = va_to_pa(address_space.page_dir, *stack);

            LibC::memset(reinterpret_cast<void*>(pa + Limine::get_hhdm()), 0, size);
            thread->apply_user_stack(stack_top);
            user_thread_size++;
        }

        thread->m_process = this;
        threads.push_tail(thread);
    }

    void ProcessBlock::remove_thread(Thread::ThreadBlock* thread) {
        Util::IrqRAIGaurd irq;
        threads.remove(thread);
        thread->m_process = nullptr;
    }

    std::expected<std::uint64_t, AllocationFailed> ProcessBlock::allocate(VmemLocFlag vmem_loc, void* base,
        std::uint64_t size, std::uint64_t page_flags) {
        const auto va = reinterpret_cast<std::uintptr_t>(base);
        if (!address_space.include_new_vaddr_place(vmem_loc, va, size, page_flags)) {
            return std::unexpected(AllocationFailed::Failed);
        }
        return va;
    }

    void ProcessBlock::exit(int stats) {
        Util::IrqRAIGaurd irq {};
        if (!is_user || status == ProcStats::Zombie || status == ProcStats::Dead) return;

        exit_status = stats;
        status = parent ? ProcStats::Zombie : ProcStats::Dead;
        is_zombie = status == ProcStats::Zombie;

        g_scheduler.remove_dead_process_threads(*this);
        while (auto* thread = threads.pop_head()) {
            thread->state = Thread::ThreadState::Dead;
            thread->m_process = nullptr;
            thread->exit();
        }
        curr_thread = nullptr;
        address_space.cleanup_address();
    }
}
