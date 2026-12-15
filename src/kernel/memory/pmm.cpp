#include "limine.h"
#include "limine/requests.hpp"
#include "memory/vmm.hpp"
#include "util/kernel_logger.hpp"
#include <cstddef>
#include <cstdint>
#include <memory/pmm.hpp>
#include "stats/memory.hpp"

namespace Memory::Pmm {
    std::uint64_t alloc(std::uint64_t count) {
        if (count == 0) {
            return 0;
        }

        g_pmm_irq_lock.acquire();

        FreeList* prev = nullptr;
        FreeList* curr = freelist_head;

        while (curr) {
            if (curr->num_pages >= count) {
                if (prev) { 
                    prev->next = curr->next;
                } else {
                    freelist_head = curr->next;
                }

                if (curr->num_pages > count) {
                    auto page_amount = (count * Vmm::PAGE_SIZE);
                    std::uint64_t phys_offset = curr->pa + page_amount;
                    std::uint64_t page_offset = curr->num_pages - count;
                    
                    push_list(phys_offset, page_offset);
                }
                
                g_ref_alloc += 1;
                Stats::pmm_allocated(count);

                g_pmm_irq_lock.release();
                return curr->pa;
            }

            prev = curr;
            curr = curr->next;
        }
        
        Stats::pmm_failed();
        g_pmm_irq_lock.release();
        return 0;
    }

    /* 
        ! Inspired by Pintos 

        * void *kpage = palloc_get_page(PAL_USER | PAL_ZERO)
        * install_page(PHYS_BASE - PGSIZE, kpage, true)
    */
    std::expected<std::uint64_t, AllocError> alloc_zeroed(std::uint64_t count) {
        if (count == 0) {
            return std::unexpected(AllocError::InvalidPageCount);
        }

        const auto pa = alloc(count);
        if (pa == 0) {
            return std::unexpected(AllocError::OutOfMemory);
        }

        for (std::uint64_t page = 0; page < count; ++page) {
            set_user_memset(pa + page * Vmm::PAGE_SIZE);
        }
        return pa;
    }

    void set_user_memset(std::uint64_t addr) {
        LibC::memset(reinterpret_cast<void*>(addr + Limine::get_hhdm()), 0, Vmm::PAGE_SIZE);
    }

    void free(std::uint64_t phys_mem, std::uint64_t count) {
        if (phys_mem == 0 || count == 0) {
            return;
        }

        g_pmm_irq_lock.acquire();

        if (g_ref_alloc == 0) {
            g_pmm_irq_lock.release();
            return;
        }

        push_list(phys_mem, count);
        g_ref_alloc -= 1;
        Stats::pmm_freed(count);

        g_pmm_irq_lock.release();
    }

    void init_pmm() {
        Util::klog_init(Util::InitStatus::Starting, "pmm", "building physical page free list");
        const auto memmaps = Limine::memmap.response->entries;

        for (std::size_t i {0}; i < Limine::memmap.response->entry_count; i++) {
            auto* entry = memmaps[i];

            if (entry->type == Limine::Memmap::usable) {
                // entry->base would be starting physical address
                // entry->length: size of memory    
                std::uint64_t entry_page_amount = static_cast<uint64_t>(entry->length / Vmm::PAGE_SIZE);         
                
                push_list(entry->base, entry_page_amount);
                Stats::pmm_added(entry_page_amount);
            }
        }
        const auto memory = Stats::memory_snapshot();
        Util::klog_init(Util::InitStatus::Ready, "pmm", "%llu pages (%llu MiB) managed",
                       static_cast<unsigned long long>(memory.managed_pages),
                       static_cast<unsigned long long>(memory.managed_pages * Vmm::PAGE_SIZE / (1024 * 1024)));
    }

    void push_list(std::uint64_t phys, std::uint64_t page_amount) {
        FreeList* node = reinterpret_cast<FreeList*>(phys + Limine::get_hhdm());
        
        node->pa = phys;
        node->num_pages = page_amount;

        node->next = freelist_head;
        freelist_head = node;        
    }

    void reclaim_bootloader(std::uint64_t memap_type, std::uintptr_t phys_mem, std::uintptr_t page_amount) {
        if (memap_type == Limine::Memmap::bootloader && memap_type && page_amount != 0) {
            push_list(phys_mem, page_amount);
            Stats::pmm_added(page_amount);
        }
    }
}
