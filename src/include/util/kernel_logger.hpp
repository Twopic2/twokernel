#pragma once

#include "arch/x86-64/arch/arch_irq.hpp"
#include <cstddef>
#include <cstdint>
#include <libc/string.hpp>
#include <libc/ctype.h>
#include <string_view>
#include <cstdarg>

namespace Util {
    // Safe before global constructors or framebuffer setup; no allocation.
    void init_logger();
    // Replay early messages once g_tty has a working framebuffer context.
    void klog_replay_boot();

    // Returns the formatted length, excluding NUL, even when truncated.
    int vsnprintf(char *buf, std::size_t size, const char *fmt, va_list args);
    enum class InitStatus { Starting, Ready, Skipped, Failed };
    // Adds status/subsystem labels and a newline to each boot record.
    void klog_init(InitStatus status, const char* subsystem, const char* fmt, ...);
    void klog_panic(const char* fmt);
    void klog(const char* fmt, ...);
    void klog_info(const char* fmt, ...);   
    void dump_registers(const char* label, const x86::ArchIrq::IrqFrame& frame);
}
