#pragma once

#include "arch/x86-64/arch/arch_irq.hpp"
#include "memory/vmm.hpp"
#include "memory/address_space.hpp"
#include "std/single_deque.hpp"
#include <arch/x86-64/proc/thread.hpp>
#include <cstdint>
#include <expected>
#include <string_view>
#include <tuple>

using namespace Memory::AddrSpace;
using namespace Memory::Vmm;

namespace x86::Proc::Process {
    enum class ProcStats : std::uint8_t {
        Ready,
        Running,
		Blocked,
        Sleep,
        Zombie,
        Dead
    };

    enum class AllocationFailed : std::uint8_t {
        Failed,
    };

    inline std::uint16_t total_pid = 0;
    
    /* 
        TODO add STDIN, STDOUT, STDERR
    */
    
    struct ProcessBlock {
        kstd::SingleDeque<Thread::ThreadBlock, &Thread::ThreadBlock::proc_hook> threads;
        Thread::ThreadBlock* curr_thread {}; 
        ProcessBlock* parent {};
        
        // TODO include rwlock to protect it
        AddressSpace address_space;

        ProcStats status; 
        bool is_user;
        bool is_zombie {};
        bool is_orphaned;

        int exit_status {};

        std::string_view m_name;
        std::uint16_t pid;
        std::uint8_t user_thread_size {};

        ProcessBlock(std::string_view name, bool user);
        ProcessBlock();

        void add_thread(Thread::ThreadBlock* thread);
        void remove_thread(Thread::ThreadBlock* thread);        

        std::expected<std::uint64_t, AllocationFailed> allocate(VmemLocFlag vmem_loc, void* base, std::uint64_t size, std::uint64_t page_flags);

        // TODO: Might move this towards address_space.hpp
        inline std::uint64_t user_stack_location() const {
            return USER_STACK_TOP - (std::uint64_t)(user_thread_size) * (USER_STACK_SIZE + PAGE_SIZE);
        }

        // TODO: Might move this towards address_space.hpp
        inline std::tuple<std::uint64_t, std::uint64_t> base_and_bound_calculations(
            std::uint64_t address) const {
            return std::make_tuple(address - USER_STACK_SIZE, USER_STACK_SIZE);
        }

        void exit(int stats = 0);
    };
}
