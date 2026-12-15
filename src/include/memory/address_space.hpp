#pragma once

#include "arch/x86-64/proc/thread.hpp"
#include "single_deque.hpp"
#include "vmm.hpp"
#include <cstdint>
#include <new>
#include <string_view>

/* 
    *Close to how SerientyOs does things with AddressSpace.h handles
    * Stores the pagedirectory

    *Currently all the regions are managed through a deque but should change it to a tree

      * address space:  [--obj A--]      [----obj B----]          [-obj C-]
    *                            ^^^^^^^^             ^^^^^^^^^^
    *                             free gap             free gap   (implicit — no nodes)
    

    * This is meant to be a region list including User Heap, User Stack, Code, and Data
    
    * vmem → [Code] → [Data] → [User Heap] → [User Stack] → nullptr

    * If we need user stack memory with let's say call stack, we begin at 0x7FFFFFFFF000 and allocate downwards
*/

using namespace Memory::Vmm;
using namespace x86::Proc::Thread;

inline constexpr std::uint64_t USER_ALLOC_BASE = 0x4000; 
// ! Note: This isn't a good solution since there might be many user threads 
inline constexpr std::uint64_t USER_HEAP_END = USER_STACK_TOP - USER_STACK_SIZE - Memory::Vmm::PAGE_SIZE;
 
namespace Memory::AddrSpace {
    enum class VmemLocFlag : std::uint8_t {
        HEAP,
        STACK,
        CODE,
        DATA 
    };
    struct VmRegion {
        std::uint64_t m_base;
        std::uint64_t m_length;
        std::uint64_t m_flags;
        VmemLocFlag m_location;
        std::uint64_t m_physical {};

        VmRegion(VmemLocFlag flag, std::uint64_t base,
            std::uint64_t length, std::uint64_t flags) :
        m_base(base), m_length(length), m_flags(flags), m_location(flag) {
        }

        auto operator<=>(const VmRegion& other) const;

        kstd::SingleNode hook; 
    };

    // TODO Add userheap
    struct AddressSpace {
        PageDirectory page_dir;
        kstd::SingleDeque<VmRegion, &VmRegion::hook> vmem;

        AddressSpace(bool user) {
            page_dir = new_pagemap();

            process_fill_kernel_entries(page_dir);
            if (user) {
                process_fill_user_entires(page_dir);
            }
        }

        bool include_new_vaddr_place(VmemLocFlag vmem_loc,
            const uint64_t base, const std::uint64_t size, const std::uint64_t page_flags);

        void cleanup_address();
    }; 
}
