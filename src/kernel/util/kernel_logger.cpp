#include "arch/x86-64/arch/arch_irq.hpp"
#include "arch/x86-64/arch/cpu.hpp"
#include "arch/x86-64/arch/io.hpp"
#include "libc/ctype.h"
#include "util/ansi.hpp"
#include <cstdarg>
#include <cstdint>
#include <string_view>
#include <util/kernel_logger.hpp>
#include <libc/string.hpp>
#include <drivers/fbtty.hpp>
#include "util/spinlocks.hpp"

namespace Util {
    namespace {
        constexpr std::uint16_t serial_port = 0x3f8;
        constinit IrqSpinLock log_lock {};
        constinit bool serial_ready = false;
        constinit char boot_log[4096] {};
        constinit std::size_t boot_length = 0;
        constinit bool boot_truncated = false;

        struct LogGuard {
            LogGuard() { log_lock.acquire(); }
            ~LogGuard() { log_lock.release(); }
        };

        struct Buffer {
            char* bytes;
            std::size_t size;
            std::size_t length = 0;

            void put(char ch) {
                if (size && length < size - 1) bytes[length] = ch;
                ++length;
            }
            void append(const char* text) {
                if (text) while (*text) put(*text++);
            }
            void number(unsigned long long value, unsigned base) {
                char digits[20];
                unsigned count = 0;
                do {
                    digits[count++] = "0123456789abcdef"[value % base];
                    value /= base;
                } while (value);
                while (count) put(digits[--count]);
            }
            std::size_t finish() {
                const auto written = size == 0 ? 0 : (length < size ? length : size - 1);
                if (size) bytes[written] = '\0';
                return written;
            }
        };

        void write_serial(const char* bytes, std::size_t length) {
            if (!serial_ready) return;
            for (std::size_t i = 0; i < length; ++i) {
                unsigned retries = 100000;
                while (!(x86::IO::inb(serial_port + 5) & 0x20)) {
                    // Missing or stalled UARTs must not hang the kernel.
                    if (--retries == 0) {
                        serial_ready = false;
                        return;
                    }
                    asm volatile("pause");
                }
                x86::IO::outb(serial_port, bytes[i]);
            }
        }

        void write_log(const char* bytes, std::size_t length) {
            LogGuard guard;
            write_serial(bytes, length);
            if (Drivers::g_tty && Drivers::g_tty->ft_ctx) {
                Drivers::g_tty->write_terminal(bytes, length);
            } else {
                for (std::size_t i = 0; i < length; ++i) {
                    if (boot_length == sizeof(boot_log)) {
                        boot_truncated = true;
                        break;
                    }
                    boot_log[boot_length++] = bytes[i];
                }
            }
        }

        void vlog(const char* label, const char* subsystem, const char* fmt, va_list args) {
            char message[896];
            vsnprintf(message, sizeof(message), fmt, args);
            char record[1024];
            Buffer output {record, sizeof(record)};
            if (label) {
                output.put('[');
                output.append(label);
                output.append("] ");
            }
            if (subsystem) {
                output.put('[');
                output.append(subsystem);
                output.append("] ");
            }
            output.append(message);
            auto length = output.finish();
            if (label && (length == 0 || record[length - 1] != '\n')) {
                // Keep even a truncated record on its own line.
                if (length > sizeof(record) - 3) length = sizeof(record) - 3;
                record[length++] = '\r';
                record[length++] = '\n';
            }
            write_log(record, length);
        }
    }

    void init_logger() {
        LogGuard guard;
        // Probe the scratch register before configuring a polled 115200 8N1 UART.
        const auto scratch = x86::IO::inb(serial_port + 7);
        x86::IO::outb(serial_port + 7, 0x5a);
        serial_ready = x86::IO::inb(serial_port + 7) == 0x5a;
        x86::IO::outb(serial_port + 7, scratch);
        if (!serial_ready) return;
        x86::IO::outb(serial_port + 1, 0x00); // Disable UART interrupts.
        x86::IO::outb(serial_port + 3, 0x80); // Divisor latch.
        x86::IO::outb(serial_port, 0x01);
        x86::IO::outb(serial_port + 1, 0x00);
        x86::IO::outb(serial_port + 3, 0x03); // 8 bits, no parity, one stop bit.
        x86::IO::outb(serial_port + 2, 0xc7); // Enable and clear FIFOs.
        x86::IO::outb(serial_port + 4, 0x03); // DTR and RTS; IRQ output disabled.
    }

    void klog_replay_boot() {
        LogGuard guard;
        if (!Drivers::g_tty || !Drivers::g_tty->ft_ctx) return;
        Drivers::g_tty->write_terminal(boot_log, boot_length);
        if (boot_truncated) {
            constexpr char notice[] = "\r\n[WARN] early framebuffer log truncated; see serial output\r\n";
            Drivers::g_tty->write_terminal(notice, sizeof(notice) - 1);
        }
        boot_length = 0;
        boot_truncated = false;
    }

    int vsnprintf(char* buf, std::size_t size, const char* fmt, va_list args) {
        Buffer output {buf, size};
        while (*fmt) {
            if (*fmt != '%') {
                if (*fmt == '\n') output.put('\r');
                output.put(*fmt++);
                continue;
            }
            ++fmt;
            unsigned longs = 0;
            while (*fmt == 'l' && longs < 2) { ++longs; ++fmt; }
            switch (*fmt) {
                case 's': output.append(va_arg(args, const char*)); break;
                case 'd': {
                    const long long value = longs == 2 ? va_arg(args, long long)
                        : longs == 1 ? va_arg(args, long) : va_arg(args, int);
                    if (value < 0) output.put('-');
                    const auto magnitude = value < 0
                        ? static_cast<unsigned long long>(-(value + 1)) + 1
                        : static_cast<unsigned long long>(value);
                    output.number(magnitude, 10);
                    break;
                }
                case 'u':
                case 'x': {
                    const auto value = longs == 2 ? va_arg(args, unsigned long long)
                        : longs == 1 ? va_arg(args, unsigned long) : va_arg(args, unsigned int);
                    output.number(value, *fmt == 'x' ? 16 : 10);
                    break;
                }
                case '%': output.put('%'); break;
                default:
                    output.put('%');
                    for (unsigned i = 0; i < longs; ++i) output.put('l');
                    if (*fmt) output.put(*fmt);
                    break;
            }
            if (*fmt) ++fmt;
        }
        output.finish();
        return static_cast<int>(output.length);
    }

    void dump_registers(const char* label, const x86::ArchIrq::IrqFrame& r) {
        klog("%s registers:\n", label);
        klog("  rax=%llx rbx=%llx rcx=%llx rdx=%llx\n", r.rax, r.rbx, r.rcx, r.rdx);
        klog("  rsi=%llx rdi=%llx rbp=%llx rsp=%llx\n", r.rsi, r.rdi, r.rbp, r.rsp);
        klog("  r8 =%llx r9 =%llx r10=%llx r11=%llx\n", r.r8, r.r9, r.r10, r.r11);
        klog("  r12=%llx r13=%llx r14=%llx r15=%llx\n", r.r12, r.r13, r.r14, r.r15);
        klog("  rip=%llx cs=%llx ss=%llx rflags=%llx\n", r.rip, r.cs, r.ss, r.rflags);
        klog("  error=%llx\n", r.error);
    }

    void klog(const char* fmt, ...) {
        va_list args;
        va_start(args, fmt);
        vlog(nullptr, nullptr, fmt, args);
        va_end(args);
    }

    void klog_info(const char* fmt, ...) {
        va_list args;
        va_start(args, fmt);
        vlog("INFO", nullptr, fmt, args);
        va_end(args);
    }

    void klog_init(InitStatus status, const char* subsystem, const char* fmt, ...) {
        const char* label = "START";
        switch (status) {
            case InitStatus::Starting: break;
            case InitStatus::Ready: label = "READY"; break;
            case InitStatus::Skipped: label = "SKIP"; break;
            case InitStatus::Failed: label = "FAIL"; break;
        }
        va_list args;
        va_start(args, fmt);
        vlog(label, subsystem, fmt, args);
        va_end(args);
    }

    void klog_panic(const char *fmt) {
        klog("%s%s[kernel]: PANIC%s\n", BOLD, RED, RESET);
        klog("%s", fmt);
        
        Cpu::cli();

        while (true) {
            asm volatile("hlt");
        }
    }
}
