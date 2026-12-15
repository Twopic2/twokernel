#pragma once 

#include <cstddef>
#include <cstdint>
#include <expected>
#include <limine/requests.hpp>
#include "util/spinlocks.hpp"
namespace Memory::Pmm {
    inline Util::IrqSpinLock g_pmm_irq_lock {};
    inline std::uint64_t g_ref_alloc = 0;

    struct FreeList {
        struct FreeList* next;
        std::uint64_t num_pages;
        std::uint64_t pa;
    };

    static FreeList* freelist_head {};

    enum class AllocError : std::uint8_t {
        InvalidPageCount,
        OutOfMemory,
    };

    std::uint64_t alloc(std::uint64_t count);
    std::expected<std::uint64_t, AllocError> alloc_zeroed(std::uint64_t count = 1);
    void free(std::uint64_t phys_mem, std::uint64_t size);
    void reclaim_bootloader(std::uint64_t memap_type, std::uint64_t phys_mem, std::uint64_t page_amount);

    void push_list(std::uint64_t phys, std::uint64_t page_amount);
    void set_user_memset(std::uint64_t addr);

    void init_pmm();
}
