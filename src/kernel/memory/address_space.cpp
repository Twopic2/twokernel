#include "libc/string.hpp"
#include "memory/heap.hpp"
#include "memory/pmm.hpp"
#include "memory/vmm.hpp"
#include "stats/memory.hpp"
#include "util/kernel_logger.hpp"
#include <cstdint>
#include <memory/address_space.hpp>
#include <algorithm>

namespace Memory::AddrSpace {
    bool AddressSpace::include_new_vaddr_place(VmemLocFlag vmem_loc, std::uint64_t base,
        const std::uint64_t size, const std::uint64_t page_flags) {
        auto* new_vaddr_space = new VmRegion {
            vmem_loc, (uint64_t) base, size, page_flags          
        };

        vmem.push_tail(new_vaddr_space);

        auto comp = [](VmRegion a, VmRegion b) {
            return a.m_base < b.m_base; 
        };

        kstd::sort(vmem, comp);

        auto pa = Pmm::alloc(size / PAGE_SIZE);
        new_vaddr_space->m_physical = pa;
        map(*page_dir.pml4, pa, base, size, page_flags);

        return true;
    }

    void AddressSpace::cleanup_address() {
        free_pagemap(page_dir);
        while (auto* region = vmem.pop_head()) {
            Pmm::free(region->m_physical, region->m_length / PAGE_SIZE);
            delete region;
        }
    }
}
