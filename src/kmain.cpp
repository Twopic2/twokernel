#include "arch/x86-64/proc/thread.hpp"
#include "sys/syscalls.hpp"
#include "exe/elf_loader.hpp"
#include "arch/x86-64/dev/timer.hpp"
#include "arch/x86-64/dev/keyboard.hpp"
#include "arch/x86-64/arch/io.hpp"
#include "arch/x86-64/proc/scheduler.hpp"
#include "arch/x86-64/system/irq.hpp"
#include "tests/ktest.hpp"
#include "memory/pmm.hpp"
#include "memory/vmm.hpp"
#include <boot/boot.hpp>
#include <limine/requests.hpp>
#include <util/kernel_logger.hpp>
#include <drivers/terminal.hpp>
#include <drivers/fbtty.hpp>
#include <drivers/framebuffer.hpp>
#include <arch/x86-64/arch/cpu.hpp>
#include <arch/x86-64/arch.hpp>
#include <string_view>
#include "util/ansi.hpp"
#include "stats/trace.hpp"

extern "C" {
#include <flanterm.h>
#include <flanterm_backends/fb.h>
}

using namespace x86::Proc;
using Util::InitStatus;

#ifdef TWOKERNEL_RUN_TESTS
namespace {
    bool run_test_command() {
        const auto* response = Limine::executable_cmdline.response;
        const std::string_view command = response && response->cmdline ? response->cmdline : "";
        if (command.empty() || command == "test") {
            return KTest::run(nullptr, true);
        }
        if (command == "test list") {
            return KTest::list() != 0;
        }
        constexpr std::string_view list_prefix = "test list ";
        if (command.size() > list_prefix.size() && command.starts_with(list_prefix)) {
            return KTest::list(command.data() + list_prefix.size()) != 0;
        }

        constexpr std::string_view run_prefix = "test run ";
        if (command.size() > run_prefix.size() && command.starts_with(run_prefix)) {
            return KTest::run(command.data() + run_prefix.size(), true);
        }

        Util::klog("Unknown kernel test command: %s\n", command.data());
        return false;
    }

    [[noreturn]] void run_kernel_tests() {
        // Scheduler cases drive their own ticks and may briefly enable interrupts.
        Cpu::cli();
        x86::IO::outb(x86::System::Irq::Pic::MASTER_DATA, 0xff);
        x86::IO::outb(x86::System::Irq::Pic::SLAVE_DATA, 0xff);

        // QEMU's debug-exit device turns these values into exit statuses 33 and 35.
        const unsigned result = run_test_command() ? 0x10 : 0x11;
        asm volatile("outl %0, %1" :: "a"(result), "Nd"(static_cast<std::uint16_t>(0xf4)));
        for (;;) asm volatile("cli; hlt");
    }
}
#endif

extern "C" void kmain() {
    Util::init_logger();
    Util::klog_init(InitStatus::Starting, "boot", "TwoKernel; checking Limine base revision");
    // Ensures the proper base revision (see spec).
    Limine::base_revision_check();

    Memory::Pmm::init_pmm();
    Memory::Vmm::init();

    CxxRuntime::run_global_ctors();

    Util::klog_init(InitStatus::Starting, "framebuffer", "initializing framebuffer terminal");
    if (Limine::framebuffer_request.response == NULL
     || Limine::framebuffer_request.response->framebuffer_count < 1) {
        Util::klog_init(InitStatus::Failed, "framebuffer", "bootloader supplied no framebuffer");
        Util::klog_panic("cannot start framebuffer terminal\n");
    }

    limine_framebuffer *framebuffer = Limine::framebuffer_request.response->framebuffers[0];
    
    Drivers::FbTty fbtty(framebuffer);
    fbtty.fb_init();
    Drivers::g_tty = &fbtty;
    Util::klog_replay_boot();
    Util::klog_init(InitStatus::Ready, "framebuffer", "%llux%llu, %u bpp; early log replayed",
                   static_cast<unsigned long long>(framebuffer->width),
                   static_cast<unsigned long long>(framebuffer->height),
                   static_cast<unsigned>(framebuffer->bpp));

    auto first_init = x86::inital_init();
    
    if (first_init) {
        x86::exception_load();
    } else {
        Util::klog_init(InitStatus::Failed, "arch", "initial x86-64 setup failed");
        Util::klog_panic("cannot initialize x86-64 architecture\n");
    }

    x86::Dev::Timer::timer_init();

    x86::Dev::Keyboard::keyboard_init();

    Cpu::init_cpu();
    Cpu::init_syscall();

#ifdef TWOKERNEL_RUN_TESTS
    run_kernel_tests();
#endif

    Util::klog_init(InitStatus::Starting, "init", "creating initial process and thread");
    auto init_proc = Process::ProcessBlock("init", true);
    auto user_thread = Thread::ThreadBlock {"init_thread", &init_proc, NULL, NULL};
    Util::klog_init(InitStatus::Ready, "init", "process and thread created");

    Cpu::cli();
    if (Stats::Trace::enabled()) {
        Util::klog_init(InitStatus::Starting, "trace", "starting trace exporter");
        Stats::Trace::start();
        Util::klog_init(InitStatus::Ready, "trace", "exporter thread queued");
    } else {
        Util::klog_init(InitStatus::Skipped, "trace", "disabled; enable with --trace");
    }
    Drivers::Terminal::start();
    Util::klog_init(InitStatus::Ready, "boot", "initialization complete; enabling interrupts");

    for (;;) {
        asm volatile("sti; hlt" ::: "memory");
    }
}
