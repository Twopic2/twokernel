#include "arch/x86-64/dev/keyboard.hpp"
#include "arch/x86-64/system/irq.hpp"
#include "drivers/ps2.hpp"
#include "util/kernel_logger.hpp"

namespace x86::Dev::Keyboard {
    namespace {
        Drivers::Ps2::Ps2Keyboard g_keyboard;
    }
    void isr_keyboard(ArchIrq::IrqFrame*) {
        g_keyboard.on_recieve(g_keyboard.read_data());

        System::Irq::eoi(1);
    }

    void keyboard_init() {
        Util::klog_init(Util::InitStatus::Starting, "keyboard", "configuring PS/2 keyboard");
        g_keyboard.ps2_keyboard_init();
        System::Irq::irq_unmask(1);
        Util::klog_init(Util::InitStatus::Ready, "keyboard", "scan enable command sent; IRQ1 unmasked");
    }

    Drivers::Ps2::Ps2Keyboard& device() {
        return g_keyboard;
    }

    void reset() {
        g_keyboard.write_cmd(Drivers::Ps2::CPU_RESET);
    }
}
