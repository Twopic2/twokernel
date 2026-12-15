#pragma once

#include "memory/vmm.hpp"
#include <cstdint>
#include <string_view>
#include <arch/x86-64/arch/arch_irq.hpp>
#include <std/single_deque.hpp>
#include <util/irq_gaurd.hpp>
#include <optional>
#include "stats/scheduler.hpp"


/*  
    * Note

    * So my original plan was to have a 1mb stack sizes as mentioned in a guide 
    * but that involved either allocating 1mb worth of pages which or demand paging them
    * this design wasn't the best do we decided to use 128 kb for user memory

*/

namespace x86::Proc::Process { struct ProcessBlock; }

using namespace Stats::Scheduling;
using namespace Memory::Vmm;

namespace x86::Proc::Thread {
    inline constexpr std::uint64_t DEFAULT_SCHEDULE_TIME_MS = 6; 
    inline std::uint64_t g_total_tid {};
    
    inline constexpr auto SET_RFLAGS = 0x202;
    inline constexpr auto THREAD_KERNEL_SIZE = 4 * PAGE_SIZE;
    
    inline constexpr std::uint64_t USER_STACK_TOP = 0x7FFFFFFFF000;
    inline constexpr std::uint64_t USER_STACK_SIZE = 128 * PAGE_SIZE;
    inline constexpr std::uint64_t USER_STACK_BOTTOM = USER_STACK_TOP - USER_STACK_SIZE;


    enum class ThreadState : std::uint8_t {
        Ready,
        Running,
		Blocked,
        Sleep,
        Dead,
    };

    using FuncPtr = void (*)(void*);   
    struct ThreadBlock {
        std::string_view m_name {};

        std::uint64_t* rsp0; // Points highest
        std::uint64_t* kernel_stack; // Points Lowest 

        ThreadState state;
        std::uint16_t thread_id;
        ArchIrq::IrqFrame registers {};
        
        std::uint64_t exec_start_ms {}; // * Time when it enters the ready queue
        std::uint64_t total_runtime_ms {}; // * Total time within running state  
        std::uint64_t scheduled_time; // * So far default is 6ms as suggested by ilobilo
        std::uint64_t sleep_time {};
        // std::uint64_t prev_runtime {}; 

        std::uint64_t userspace_time_ms = 0;
        std::uint64_t kernelspace_time_ms = 0;
        ThreadStats profiling {};

        std::optional<std::uintptr_t> user_address_top {};

        FuncPtr m_entry {};

        Process::ProcessBlock* m_process {};

        kstd::SingleNode hook {};
        kstd::SingleNode proc_hook {};

        void exit();
        void reset_scheduled_time();
        void init_kernel_stack();
        void init_user_stack();
        void update_scheduled_time(std::uint64_t ms);

        ThreadBlock(std::string_view name, Process::ProcessBlock* process, FuncPtr entry, void* args);
        ~ThreadBlock();
        ThreadBlock(const ThreadBlock&) = delete;
        ThreadBlock& operator=(const ThreadBlock&) = delete;
        
        void apply_user_stack(std::uint64_t va);
    };  
}
