#include "memory/vmm.hpp"
#include "memory/address_space.hpp"
#include "limine/requests.hpp"
#include "memory/pmm.hpp"
#include <cstddef>
#include <cstdint>
#include "arch/x86-64/arch/cpu.hpp"
#include "util/align.hpp"
#include "util/irq_gaurd.hpp"

extern "C" void* _text_start[];   
extern "C" void* _text_end[];
extern "C" void* _rodata_start[];
extern "C" void* _rodata_end[];
extern "C" void*  _data_start[];
extern "C" void* _data_end[];

namespace Memory::Vmm {
    void init() {
        Util::klog_init(Util::InitStatus::Starting, "vmm", "creating kernel page tables and HHDM mappings");
        g_kernel_page_directory = new_pagemap();
        fill_kernel_entries(g_kernel_page_directory);
      
        const auto* memmap = Limine::memmap.response;

        for (std::size_t i = 0; i < memmap->entry_count; i++) {
            struct limine_memmap_entry* entry = memmap->entries[i];

            if (entry->type == Limine::Memmap::usable||
                entry->type == Limine::Memmap::framebuffer ||
                entry->type == Limine::Memmap::bootloader ||
                entry->type == Limine::Memmap::kernel_and_modules) {

                std::uint64_t v_addr = Limine::get_hhdm() + entry->base;

                map(*g_kernel_page_directory.pml4, entry->base, v_addr, entry->length,PRESENT | WRITEABLE | NX);
            }
        }
        map_limine_kernel_addr(reinterpret_cast<std::uint64_t>(_text_start),
                               reinterpret_cast<std::uint64_t>(_text_end),
                               PRESENT);
        map_limine_kernel_addr(reinterpret_cast<std::uint64_t>(_rodata_start),
                               reinterpret_cast<std::uint64_t>(_rodata_end),
                               PRESENT | NX);
        map_limine_kernel_addr(reinterpret_cast<std::uint64_t>(_data_start),
                               reinterpret_cast<std::uint64_t>(_data_end),
                               PRESENT | WRITEABLE | NX);

        std::uint32_t lo, hi;
        asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(Cpu::MSREFER));
        lo |= (1 << 11);
        asm volatile("wrmsr" :: "c"(Cpu::MSREFER), "a"(lo), "d"(hi));

        load_cr3(g_kernel_page_directory.pml4_pa);
        Util::klog_init(Util::InitStatus::Ready, "vmm", "kernel mappings active; CR3=0x%llx, NX enabled",
                       static_cast<unsigned long long>(g_kernel_page_directory.pml4_pa));
    }

    void reclaim_bootloader_ranges() {
        const auto* memmap = Limine::memmap.response;
        for (std::size_t i = 0; i < memmap->entry_count; i++) {
            auto* entry = memmap->entries[i];

            if (entry->length < PAGE_SIZE) {
                continue;
            }

            auto page_amount = entry->length / PAGE_SIZE;
            Pmm::reclaim_bootloader(entry->type, entry->base, page_amount);
        }
    }

    void map_limine_kernel_addr(std::uint64_t start, std::uint64_t end, std::uint64_t flags) {
        std::size_t length = end - start;
        std::uint64_t pa = start - Limine::kernel_address.response->virtual_base + Limine::kernel_address.response->physical_base;
        
        map(*g_kernel_page_directory.pml4, pa, start, length, flags);
    }

    void map(struct PageMap& pagemap, std::uint64_t pa, std::uint64_t va, 
        std::size_t length, std::uint64_t flags) {
        for (std::size_t off = 0; off < length; off += PAGE_SIZE) {
            std::uint64_t cur_va = Util::Align::align_down(va + off, PAGE_SIZE);
            std::uint64_t cur_pa = Util::Align::align_down(pa + off, PAGE_SIZE);

            // Credit to Mintsuki
            std::size_t pml4_entry = (cur_va & (static_cast<std::uint64_t>(0x1ff) << 39)) >> 39;
            std::size_t pdpt_entry = (cur_va & (static_cast<std::uint64_t>(0x1ff) << 30)) >> 30;
            std::size_t pd_entry   = (cur_va & (static_cast<std::uint64_t>(0x1ff) << 21)) >> 21;
            std::size_t pt_entry   = (cur_va & (static_cast<std::uint64_t>(0x1ff) << 12)) >> 12;

            PageMap* pdpt = get_next_level(pagemap, pml4_entry, flags, true);
            PageMap* pd   = get_next_level(*pdpt,   pdpt_entry, flags, true);
            PageMap* pt   = get_next_level(*pd,     pd_entry,   flags, true);

            pt->entries[pt_entry] = cur_pa | flags;
        }
    }

    void unmap(struct PageMap& pagemap, std::uint64_t va, std::size_t length) {
        for (std::size_t i = 0; i < length; i += PAGE_SIZE) {
            std::uint64_t cur_va = Util::Align::align_down(va + i, PAGE_SIZE);

            std::size_t pml4_entry = (cur_va & (static_cast<std::uint64_t>(0x1ff) << 39)) >> 39;
            std::size_t pdpt_entry = (cur_va & (static_cast<std::uint64_t>(0x1ff) << 30)) >> 30;
            std::size_t pd_entry   = (cur_va & (static_cast<std::uint64_t>(0x1ff) << 21)) >> 21;
            std::size_t pt_entry   = (cur_va & (static_cast<std::uint64_t>(0x1ff) << 12)) >> 12;

            PageMap* pdpt = get_next_level(pagemap, pml4_entry, 0, false);
            PageMap* pd = pdpt ? get_next_level(*pdpt, pdpt_entry, 0, false) : nullptr;
            PageMap* pt = pd ? get_next_level(*pd, pd_entry, 0, false) : nullptr;
            if (pt) {
                pt->entries[pt_entry] = 0;
            }
        }   
    }

    PageMap* get_next_level(struct PageMap& entry, std::size_t cur_level, std::uint64_t flags, bool allocate) {
        std::uint64_t _entry = entry.entries[cur_level];

        if (_entry & PRESENT) {
            std::uint64_t next_pa = _entry & PADDR_MASK;
            std::uint64_t next_va = next_pa + Limine::get_hhdm();
            
            PageMap* next_level = reinterpret_cast<PageMap*>(next_va);
            return next_level;        
        }

        if (allocate) {
            std::uint64_t new_pa = Pmm::alloc(1);
            if (new_pa == 0) {
                Util::klog_panic("Pmm::alloc(1) failed in get_next_level() -- out of physical memory\n");
            }
            PageMap* next_level = reinterpret_cast<PageMap*>(new_pa + Limine::get_hhdm());

            LibC::memset(next_level->entries.data(), 0, PAGE_SIZE);
            asm volatile("sfence" : : : "memory"); // Ensure zeroing is visible before entry is set.
            
            if (flags & USER) {
                entry.entries[cur_level] = new_pa | PRESENT | WRITEABLE | USER;
            } else {
                entry.entries[cur_level] = new_pa | PRESENT | WRITEABLE ;
            }
            
            return next_level;
        } 
        
        return nullptr;
    }

    std::uint64_t va_to_pa(struct PageDirectory& space, std::uint64_t va) {
        std::size_t pml4_entry = (va & (static_cast<std::size_t>(0x1ff) << 39)) >> 39;
        std::size_t pdpt_entry = (va & (static_cast<std::size_t>(0x1ff) << 30)) >> 30;
        std::size_t pd_entry   = (va & (static_cast<std::size_t>(0x1ff) << 21)) >> 21;
        std::size_t pt_entry   = (va & (static_cast<std::size_t>(0x1ff) << 12)) >> 12;

        PageMap* pdpt = get_next_level(*space.pml4, pml4_entry, 0, false);
        PageMap* pd   = get_next_level(*pdpt,      pdpt_entry, 0, false);
        PageMap* pt   = get_next_level(*pd,        pd_entry,   0, false);

        return (pt->entries[pt_entry] & PADDR_MASK) | (va & OFFMASK);
    }

    std::optional<std::uint64_t> user_va_to_pa(const PageDirectory& space, std::uint64_t va) {
        if (!space.pml4 || va >= USER_ADDR_END) {
            return std::nullopt;
        }

        const auto hhdm = Limine::get_hhdm();
        const PageMap* table = space.pml4;
        constexpr auto required = PRESENT | USER;
        constexpr unsigned table_shifts[] = {39, 30, 21};

        for (const auto shift : table_shifts) {
            const auto entry = table->entries[(va >> shift) & 0x1ff];
            if ((entry & required) != required) {
                return std::nullopt;
            }
            table = reinterpret_cast<const PageMap*>((entry & PADDR_MASK) + hhdm);
        }

        const auto entry = table->entries[(va >> 12) & 0x1ff];
        if ((entry & required) != required) {
            return std::nullopt;
        }
        return (entry & PADDR_MASK) | (va & OFFMASK);
    }

    std::optional<std::uint64_t> user_va_to_pa(void* va) {
        Util::IrqRAIGaurd irq {};
        const auto pa = read_cr3() & PADDR_MASK;
        auto* pml4 = reinterpret_cast<PageMap*>(pa + Limine::get_hhdm());
        return user_va_to_pa({pml4, pa}, reinterpret_cast<std::uintptr_t>(va));
    }

    void fill_kernel_entries(struct PageDirectory& vaddr) {
        // Util::klog("kernel_space upper half vaddress init\n");        
        for (std::size_t i = 256; i < 512; i++) {
            std::uint64_t pdpt_pa = Pmm::alloc(1);
            
            if (pdpt_pa == 0) {
                Util::klog_panic("Pmm::alloc(1) failed in fill_kernel_entries() -- out of physical memory\n");
                return;
            }

            auto* pdpt = reinterpret_cast<PageMap*>(pdpt_pa + Limine::get_hhdm());
            LibC::memset(pdpt->entries.data(), 0, sizeof(pdpt->entries)); // ! this would be 4kb ~Pagesize
            asm volatile("sfence" : : : "memory"); // Ensure zeroing is visible before entry is set.
            vaddr.pml4->entries[i] = pdpt_pa | PRESENT | WRITEABLE;
        }
        // Util::klog("finished kernel_space upper half vaddress init\n");
    }

    void free_table(PageMap& table, std::size_t level) {
        if (level == 1) return;
        const auto entries = level == 4 ? 256 : table.entries.size();
        for (std::size_t i = 0; i < entries; ++i) {
            const std::uint64_t entry = table.entries[i];
            if (!(entry & PRESENT)) {
                continue;
            }

            const std::uint64_t pa = entry & PADDR_MASK;
            free_table(*reinterpret_cast<PageMap*>(pa + Limine::get_hhdm()), level - 1);
            table.entries[i] = 0;
            Pmm::free(pa, 1);
        }
    }

    void free_pagemap(struct PageDirectory& space) {
        if (space.pml4 == nullptr || space.pml4_pa == 0) {
            return;
        }
        free_table(*space.pml4);
        Pmm::free(space.pml4_pa, 1);

        space.pml4 = nullptr;
        space.pml4_pa = 0;
    }

    void process_fill_kernel_entries(struct PageDirectory& vaddr) {
        for (std::size_t i = 256; i < 512; i++) {
            vaddr.pml4->entries[i] = g_kernel_page_directory.pml4->entries[i];
        }
    }

    void process_fill_user_entires(struct PageDirectory& page_directory) {
        for (std::size_t i = 0; i < 256; i++) {
            std::uint64_t pdpt_pa = Pmm::alloc(1);
            
            if (pdpt_pa == 0) {
                Util::klog_panic("Pmm::alloc(1) failed in fill_kernel_entries() -- out of physical memory\n");
                return;
            }

            auto* pdpt = reinterpret_cast<PageMap*>(pdpt_pa + Limine::get_hhdm());
            LibC::memset(pdpt->entries.data(), 0, sizeof(pdpt->entries)); // ! this would be 4kb ~Pagesize
            asm volatile("sfence" : : : "memory"); // Ensure zeroing is visible before entry is set.
            page_directory.pml4->entries[i] = pdpt_pa | PRESENT | WRITEABLE | USER ;
        }
    }
}
