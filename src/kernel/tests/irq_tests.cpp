#include <tests/ktest.hpp>
#include <arch/x86-64/proc/scheduler.hpp>
#include <arch/x86-64/system/irq.hpp>
#include <drivers/pit.hpp>
#include <util/irq_gaurd.hpp>

namespace x86::System::Irq {
    extern "C" void arch_interrupt_handler(ArchIrq::IrqFrame* frame, std::uint32_t vector);
}

namespace Tests {
    TEST_CASE("idt_init registers the exception handlers", "[irq]") {
        // spot check a few known ones
        CHECK(x86::System::Irq::irq_handlers[0]  != nullptr); // divide error
        CHECK(x86::System::Irq::irq_handlers[14] != nullptr); // page fault
        CHECK(x86::System::Irq::irq_handlers[13] != nullptr); // GPF

        // vectors with no handler (nullptrs in x86_exception_handlers)
        CHECK(x86::System::Irq::irq_handlers[15] == nullptr); // reserved
    }

    TEST_CASE("deregister_handler clears the slot", "[irq]") {
        namespace Irq = x86::System::Irq;
        Util::IrqRAIGaurd irq {};
        constexpr auto vector = 15;
        const auto previous = Irq::irq_handlers[vector];
        Irq::register_exception_handler(vector, +[](x86::ArchIrq::IrqFrame*) {});
        CHECK(Irq::irq_handlers[vector] != nullptr);
        Irq::deregister_handler(vector);
        CHECK(Irq::irq_handlers[vector] == nullptr);
        Irq::irq_handlers[vector] = previous;
    }

    TEST_CASE("vector 32 dispatches to the PIT timer", "[irq]") {
        namespace Pit = Drivers::Pit;
        namespace Irq = x86::System::Irq;
        Util::IrqRAIGaurd irq {};
        auto& scheduler = x86::Proc::Scheduler::g_scheduler;
        auto* const current = scheduler.curr_thread;
        const auto tick = Pit::tick;
        const auto clocks = Pit::pit_clocks;
        const auto seconds = Pit::seconds;
        const auto milliseconds = Pit::milli_seconds;

        scheduler.curr_thread = nullptr;
        Irq::arch_interrupt_handler(nullptr, Irq::Pic::IRQ_MASTER);
        CHECK(Pit::tick == tick + 1);
        CHECK(Pit::pit_clocks == clocks + Pit::RELOAD);
        scheduler.curr_thread = current;
        Pit::tick = tick;
        Pit::pit_clocks = clocks;
        Pit::seconds = seconds;
        Pit::milli_seconds = milliseconds;
    }
}
