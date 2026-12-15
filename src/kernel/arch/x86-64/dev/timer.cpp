#include "arch/x86-64/dev/timer.hpp"
#include "arch/x86-64/arch/arch_irq.hpp"
#include "arch/x86-64/proc/scheduler.hpp"
#include "drivers/pit.hpp"
#include "util/kernel_logger.hpp"
#include "arch/x86-64/system/irq.hpp"

namespace x86::Dev::Timer {
    void isr_timer(ArchIrq::IrqFrame* frame) {
        Proc::Scheduler::g_scheduler.reclaim_exited_stack();
        Drivers::Pit::increase_tick();
        Drivers::Pit::increase_time();
      
        Proc::Scheduler::g_scheduler.pit_irq_handler(frame);
        
        System::Irq::eoi(0);
    }

    void timer_init() {
        Util::klog_init(Util::InitStatus::Starting, "timer", "programming PIT channel 0");

        Drivers::Pit::init_pit(Drivers::Pit::CHANNEL0_CMD,
        Drivers::Pit::ACCESSLH, Drivers::Pit::MODE3);

        Drivers::Pit::reset_tick();
        System::Irq::irq_unmask(0);

        Util::klog_init(Util::InitStatus::Ready, "timer", "PIT at %u Hz; IRQ0 unmasked",
                       static_cast<unsigned>(Drivers::Pit::FREQUENCY));
    }

    void sleep(std::uint64_t milli) {
        std::uint64_t target = Drivers::Pit::get_time_milliseconds() + milli;
        while (Drivers::Pit::get_time_milliseconds() < target) {
            asm volatile("hlt");
        }
    }
}
