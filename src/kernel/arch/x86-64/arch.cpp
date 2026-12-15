#include "arch/x86-64/arch.hpp"
#include "arch/x86-64/arch/cpu.hpp"
#include "arch/x86-64/system/gdt.hpp"
#include "arch/x86-64/system/idt.hpp"
#include "arch/x86-64/system/irq.hpp"
#include "util/kernel_logger.hpp"

namespace x86 {
    bool inital_init() {
        Util::klog_init(Util::InitStatus::Starting, "gdt", "configuring segment descriptors and TSS");
        System::Gdt::init_gdt_entries();
        System::Gdt::refresh();
        Util::klog_init(Util::InitStatus::Ready, "gdt", "GDT and TSS loaded");
        return true;
    }

    void exception_load() {
        Util::klog_init(Util::InitStatus::Starting, "interrupts", "configuring legacy PIC and exception handlers");
        Cpu::disable_lapic();
        System::Irq::pic_remap();

        for (int i {0}; i < 16; i++) {
            System::Irq::irq_mask(i);
        }

        Util::klog_init(Util::InitStatus::Ready, "pic", "vectors 0x20-0x2f; all 16 IRQ lines masked; LAPIC disabled");
        System::Idt::idt_init();
        System::Idt::idtr_asm_load();
        Util::klog_init(Util::InitStatus::Ready, "interrupts", "exception handlers installed");
    }
}
