#include "arch/x86-64/arch/arch_irq.hpp"
#include "arch/x86-64/arch/cpu.hpp"
#include "arch/x86-64/proc/process.hpp"
#include "arch/x86-64/proc/thread.hpp"
#include "arch/x86-64/system/gdt.hpp"
#include "drivers/pit.hpp"
#include "memory/vmm.hpp"
#include "util/kernel_logger.hpp"
#include <arch/x86-64/proc/scheduler.hpp>
#include <cstddef>
#include <cstdint>
#include "util/ansi.hpp"
#include "stats/scheduler.hpp"
#include "stats/trace.hpp"

/* 
    * Linux 3.9 man pages states that the default time quantum is around 100

    * 10-9-2026 update
    * So I decided that the default time allocated to each thread is around 4-6ms
    * But at runtime we can decide how long the task will run, each time it context switches it resets backs to default
    * Listed above is what linux has its time quantum as and if it goes over that we don't 
*/


namespace x86::Proc::Scheduler {
    void Schedule::lock_scheduler() {
        Cpu::cli();
        disable_counter++;
        task_switch_counter++;
    }

    void Schedule::unlock_scheduler() {
        task_switch_counter--;

        if (task_switch_counter == 0) {
            if (task_switch_postponed) {
                task_switch_postponed = false;
                schedule();
            }
        }

        disable_counter--;
        if (disable_counter == 0) {
            Cpu::sti();
        }
    }

    void Schedule::add_ready_threads(Thread::ThreadBlock* thread) {
        const auto now = Stats::Trace::timestamp_us();
        Stats::Scheduling::ready(thread->profiling, now);
        if (ready_threads.empty() && !curr_thread) {
            ready_threads.push_head(thread);
            System::Gdt::tss.rsp0 = reinterpret_cast<std::uint64_t>(thread->rsp0);
            Cpu::bsp_cpu.syscall_kernel_rsp = System::Gdt::tss.rsp0; // ! syscall.S reads this, not the TSS
            Memory::Vmm::load_cr3(thread->m_process->address_space.page_dir.pml4_pa);
            
            curr_thread = thread;
            curr_thread->exec_start_ms = Drivers::Pit::get_time_milliseconds();
            Stats::Scheduling::dispatched(thread->profiling, thread->thread_id,
                                         thread->m_name, now);

            return;
        }

        if (time_quantum_past) {
            thread->state = Thread::ThreadState::Ready;
            ready_threads.push_tail(thread);
            time_quantum_past = false;
            return;
        } 

        thread->state = Thread::ThreadState::Ready;
        thread->reset_scheduled_time();
        ready_threads.push_tail(thread);
    }

    void Schedule::pit_irq_handler(ArchIrq::IrqFrame* frame) {
        if (!curr_thread) {
            return;
        }

        lock_scheduler();
        curr_thread->registers = *frame;

        curr_thread->total_runtime_ms += 1;
        for (auto& sleep_thread : waiting_queue) {
            if (sleep_thread.state == Thread::ThreadState::Blocked) {
                continue;
            }

            if (sleep_thread.sleep_time > 0) {
                sleep_thread.sleep_time -= 1;
            }

            if (sleep_thread.sleep_time == 0) {
                unblock(&sleep_thread);
            }
        }

        auto now = Drivers::Pit::get_time_milliseconds();
        auto delta = now - curr_thread->exec_start_ms;

        if (delta >= curr_thread->scheduled_time) {
            Schedule::schedule();
        } else if (delta == DEFAULT_TIME_QUANTUM) {
            time_quantum_past = true;
            Schedule::schedule();
        }

        unlock_scheduler();
        *frame = curr_thread->registers;
    }

    void Schedule::schedule() {
        if (task_switch_counter) {
            task_switch_postponed = true;
            return;
        }

        if (ready_threads.empty()){
            switch_task(idle_thread);
            return;
        }

        if (time_quantum_past) {
            get_current_thread()->scheduled_time = get_current_thread()->scheduled_time - DEFAULT_TIME_QUANTUM;
            
            if (get_current_thread()->scheduled_time == 0) {
                get_current_thread()->reset_scheduled_time();
            }
        }

        auto next_thread = ready_threads.pop_head();
        next_thread->state = Thread::ThreadState::Running;

        switch_task(next_thread);
    }

    void Schedule::remove_dead_process_threads(Process::ProcessBlock& process) {
        Util::IrqRAIGaurd irq;
        for (auto& thread : waiting_queue) {
            if (thread.m_process == &process) waiting_queue.remove(&thread);
        }
        for (auto& thread : ready_threads) {
            if (thread.m_process == &process) ready_threads.remove(&thread);
        }
        if (curr_thread && curr_thread->m_process == &process) {
            if (task_switch_counter) Util::klog_panic("cannot exit with scheduling disabled\n");
            curr_thread->state = Thread::ThreadState::Dead;
            time_quantum_past = false;
            schedule();
        }
    }

    void Schedule::switch_task(Thread::ThreadBlock* next_thread) {
        const auto now = Stats::Trace::timestamp_us();
        if (curr_thread != next_thread) {
            Stats::Scheduling::stopped(curr_thread->profiling, curr_thread->thread_id, now);
            Stats::Scheduling::dispatched(next_thread->profiling, next_thread->thread_id,
                                         next_thread->m_name, now);
        }
        if (curr_thread->state == Thread::ThreadState::Running && curr_thread != idle_thread) { 
            Schedule::add_ready_threads(curr_thread);
            next_thread->state = Thread::ThreadState::Running;
        }

        if (curr_thread == next_thread) {
            // Continuing on the same thread is not a context switch or queue wait.
            curr_thread->profiling.waiting = false;
        }

        System::Gdt::tss.rsp0 = reinterpret_cast<std::uint64_t>(next_thread->rsp0);
        Cpu::bsp_cpu.syscall_kernel_rsp = System::Gdt::tss.rsp0; // ! syscall.S reads this, not the TSS

        if (next_thread->m_process != curr_thread->m_process) {
            Memory::Vmm::load_cr3(next_thread->m_process->address_space.page_dir.pml4_pa);
        }

        curr_thread = next_thread;
        curr_thread->exec_start_ms = Drivers::Pit::get_time_milliseconds();
    }

    void Schedule::sleep(std::uint64_t milli) {
        lock_scheduler();

        curr_thread->sleep_time = milli;
        curr_thread->state = Thread::ThreadState::Sleep;
        waiting_queue.push_tail(curr_thread);

        schedule();

        unlock_scheduler();
    }

    void Schedule::yield() {
        lock_scheduler();

        curr_thread->state = Thread::ThreadState::Ready;
        Stats::Scheduling::ready(curr_thread->profiling, Stats::Trace::timestamp_us());
        curr_thread->reset_scheduled_time();
        ready_threads.push_tail(curr_thread);

        Schedule::schedule();

        unlock_scheduler();
    }

    void Schedule::block() {
        lock_scheduler();

        curr_thread->state = Thread::ThreadState::Blocked;
        waiting_queue.push_tail(curr_thread);

        schedule();
        unlock_scheduler();
    }

    void Schedule::unblock(Thread::ThreadBlock* task) {
        lock_scheduler();

        waiting_queue.remove(task);
        task->sleep_time = 0;
        task->state = Thread::ThreadState::Ready;
        Stats::Scheduling::ready(task->profiling, Stats::Trace::timestamp_us());

        if (ready_threads.empty() && curr_thread == idle_thread) {
            Schedule::switch_task(task);
        } else {
            ready_threads.push_tail(task);
        }

        unlock_scheduler();
    }
}
