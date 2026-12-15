#include "arch/x86-64/arch/cpu.hpp"
#include "sys/syscalls.hpp"
#include "util/kernel_logger.hpp"
#include "arch/x86-64/system/gdt.hpp"

/* 
    ! MSR layout for AMD^$

    63          48 47          32 31                            0
    ┌──────────────┬──────────────┬───────────────────────────────┐
    │  SYSRET_CS   │  SYSCALL_CS  │   SYSCALL target EIP (legacy) │
    └──────────────┴──────────────┴───────────────────────────────┘
 */

using namespace Syscalls; 

namespace Cpu {
    // ? Credit to @RaidTheWeb
    void init_syscall() {
        Util::klog_init(Util::InitStatus::Starting, "syscall", "configuring SYSCALL entry and MSRs");
        write_msr(MSRGSBASE, reinterpret_cast<std::uint64_t>(&bsp_cpu));
        write_msr(MSRKGSBASE, 0);

        std::uint64_t efer = read_msr(MSREFER);
        efer |= 1;
        write_msr(MSREFER, efer);

        std::uint64_t star {};
        star |= static_cast<std::uint64_t>(0x08) << 32;
        star |= static_cast<std::uint64_t>(0x10) << 48;
        write_msr(MSRSTAR, star);

        Util::klog_info("syscall: STAR=0x%llx (syscall cs 0x%llx)",
                   star, (star >> 32) & 0xFFFF);

        write_msr(MSRCSTAR, 0);

        auto entry = reinterpret_cast<std::uintptr_t>(&syscall_hanlder);
        write_msr(MSRLSTAR, entry);
        write_msr(MSRSFMASK, 0x700);

        Util::klog_info("syscall: LSTAR=0x%llx SFMASK=0x%llx EFER.SCE=%u",
                   entry, read_msr(MSRSFMASK),
                   static_cast<unsigned>(read_msr(MSREFER) & 1));

      
        if (read_msr(MSRLSTAR) != entry) {
            Util::klog_panic("syscall: LSTAR readback mismatch\n");
        }

        Util::klog_init(Util::InitStatus::Ready, "syscall", "entry configured; LSTAR readback verified");
    }

    void init_cpu() {
        Util::klog_init(Util::InitStatus::Starting, "cpu", "initializing bootstrap CPU and syscall dispatch");
        Syscalls::init_syscalls();
        bsp_cpu.syscall_kernel_rsp = x86::System::Gdt::tss.rsp0;
        Util::klog_init(Util::InitStatus::Ready, "cpu", "bootstrap CPU state and syscall table initialized");
    }
}
