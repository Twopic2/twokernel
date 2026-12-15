#include "arch/x86-64/arch/arch_irq.hpp"
#include "arch/x86-64/system/gdt.hpp"
#include "arch/x86-64/system/idt.hpp"
#include "limine/requests.hpp"
#include "memory/pmm.hpp"
#include "util/kernel_logger.hpp"
#include <arch/x86-64/proc/thread.hpp>
#include <arch/x86-64/proc/process.hpp>
#include <arch/x86-64/proc/scheduler.hpp>
#include <cstdint>

namespace x86::Proc::Thread {
    ThreadBlock::ThreadBlock(std::string_view name, Process::ProcessBlock* process, FuncPtr entry, void* args)
    : m_name(name), m_entry(entry), m_process(process) {
        init_kernel_stack();

        scheduled_time = DEFAULT_SCHEDULE_TIME_MS;
        state = ThreadState::Ready;
        
        if (process->is_user) {
            registers.cs = System::Idt::USER_CODE | 3;
            registers.ss = System::Idt::USER_DATA | 3;
        } else {
            registers.cs = System::Idt::KERNEL_CODE;
            registers.ss = System::Idt::KERNEL_DATA;
            // iret enters the function directly: reserve its return-address slot.
            registers.rsp -= sizeof(std::uint64_t);
            *reinterpret_cast<std::uint64_t*>(registers.rsp) = 0;
        }
            
        registers.rflags = SET_RFLAGS;
        registers.rip = reinterpret_cast<std::uint64_t>(entry);
        registers.rdi = reinterpret_cast<std::uintptr_t>(args);

        g_total_tid++;
        thread_id = g_total_tid;

        process->add_thread(this);
    }

    void ThreadBlock::init_kernel_stack() {
       Util::IrqRAIGaurd irq_gaurd {};
        
        auto kernel_pa = Memory::Pmm::alloc(4);
        if (kernel_pa == 0) {
            Util::klog_panic("Pmm::alloc(4) failed in init_kernel_stack() -- out of physical memory\n");
        }

        kernel_stack = reinterpret_cast<std::uint64_t*>(kernel_pa + Limine::get_hhdm());

        auto* top = reinterpret_cast<std::byte*>(kernel_stack) + THREAD_KERNEL_SIZE;
        rsp0 = reinterpret_cast<std::uint64_t*>(top);

        registers.rsp = reinterpret_cast<std::uint64_t>(rsp0);
    } 

    void ThreadBlock::apply_user_stack(std::uint64_t stack_top) {
        user_address_top = stack_top;
        registers.rsp = stack_top - sizeof(std::uint64_t);
    }

    // A syscall can change the current thread before changing the hardware RSP.
    static bool using_kernel_stack(std::uintptr_t base) {
        std::uintptr_t rsp;
        asm volatile("mov %%rsp, %0" : "=r"(rsp));
        return rsp >= base && rsp - base < THREAD_KERNEL_SIZE;
    }

    ThreadBlock::~ThreadBlock() {
        Util::IrqRAIGaurd irq;
        if (kernel_stack && using_kernel_stack(reinterpret_cast<std::uintptr_t>(kernel_stack))) {
            Util::klog_panic("cannot destroy a thread from its own kernel stack\n");
        }
        if (m_process) m_process->remove_thread(this);
        exit();
    }

    void ThreadBlock::exit() {
        Util::IrqRAIGaurd irq;
        if (!kernel_stack) return;
        const auto base = reinterpret_cast<std::uintptr_t>(kernel_stack);
        const auto pa = base - Limine::get_hhdm();
        const auto on_stack = using_kernel_stack(base);
        auto& scheduler = Scheduler::g_scheduler;
        if (on_stack && scheduler.curr_thread == this) {
            Util::klog_panic("cannot release a running thread's kernel stack\n");
        }
        kernel_stack = nullptr;
        rsp0 = nullptr;
        if (on_stack) {
            scheduler.reclaim_exited_stack();
            scheduler.retired_stack_pa = pa;
        } else {
            Memory::Pmm::free(pa, THREAD_KERNEL_SIZE / PAGE_SIZE);
        }
    }

    void ThreadBlock::reset_scheduled_time() {
        scheduled_time = DEFAULT_SCHEDULE_TIME_MS;
    }
        
    void ThreadBlock::update_scheduled_time(std::uint64_t ms) {
        scheduled_time = ms; 
    }
}

void x86::Proc::Scheduler::Schedule::reclaim_exited_stack() {
    Util::IrqRAIGaurd irq;
    if (retired_stack_pa && !Thread::using_kernel_stack(retired_stack_pa + Limine::get_hhdm())) {
        Memory::Pmm::free(retired_stack_pa, Thread::THREAD_KERNEL_SIZE / PAGE_SIZE);
        retired_stack_pa = 0;
    }
}
