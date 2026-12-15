#include <tests/ktest.hpp>
#include <arch/x86-64/proc/process.hpp>
#include <exe/elf_loader.hpp>
#include <libc/string.hpp>
#include <memory/address_space.hpp>
#include <memory/pmm.hpp>
#include <memory/vmm.hpp>
#include <stats/memory.hpp>
#include <util/align.hpp>
#include <util/irq_gaurd.hpp>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

// Exercise user stack setup and ELF loading from ring 0.
namespace Tests {
    namespace {
        namespace Vmm = Memory::Vmm;
        namespace Elf = Exe::Elf;
        constexpr auto PAGE = Vmm::PAGE_SIZE;
        constexpr auto USER_RX = Vmm::PRESENT | Vmm::USER;
        constexpr auto USER_RW_NX = Vmm::PRESENT | Vmm::USER | Vmm::WRITEABLE | Vmm::NX;
        constexpr std::uint64_t CODE_BASE = 0x400000;
        constexpr std::uint64_t DATA_BASE = 0x404000;
        constexpr auto HIGH_DATA_BASE = USER_HEAP_END - 3 * PAGE;

        // Unlike va_to_pa(), this probe can inspect an absent intermediate
        // table. Keep guard-page assertions from dereferencing a null table.
        std::uint64_t entry_at(Vmm::PageDirectory& space, std::uint64_t va) {
            auto* table = space.pml4;
            for (unsigned shift : {39u, 30u, 21u, 12u}) {
                const auto entry = table->entries[(va >> shift) & 0x1FF];
                if (!(entry & Vmm::PRESENT) || shift == 12) {
                    return entry;
                }
                table = reinterpret_cast<Vmm::PageMap*>((entry & Vmm::PADDR_MASK)
                                                       + Limine::get_hhdm());
            }
            return 0;
        }

        void check_user_path(Vmm::PageDirectory& space, std::uint64_t va,
                             std::uint64_t leaf_flags) {
            auto* table = space.pml4;
            for (unsigned shift : {39u, 30u, 21u, 12u}) {
                const auto entry = table->entries[(va >> shift) & 0x1FF];
                CHECK((entry & (Vmm::PRESENT | Vmm::USER)) == (Vmm::PRESENT | Vmm::USER));
                if (!(entry & Vmm::PRESENT)) {
                    return;
                }
                if (shift == 12) {
                    constexpr auto permissions = Vmm::PRESENT | Vmm::USER | Vmm::WRITEABLE | Vmm::NX;
                    CHECK((entry & permissions) == leaf_flags);
                } else {
                    CHECK((entry & Vmm::WRITEABLE) != 0);
                    CHECK((entry & Vmm::NX) == 0);
                    table = reinterpret_cast<Vmm::PageMap*>((entry & Vmm::PADDR_MASK)
                                                           + Limine::get_hhdm());
                }
            }
        }

        struct TestImage {
            Elf::Elf64_Header header;
            Elf::Elf64_Phdr phdrs[2];
            std::uint8_t code[16];
            std::uint8_t data[16];
        };

        TestImage make_image() {
            TestImage image {};
            auto& header = image.header;
            header.e_ident[Elf::EI_MAG0] = Elf::ELFMAG0;
            header.e_ident[Elf::EI_MAG1] = Elf::ELFMAG1;
            header.e_ident[Elf::EI_MAG2] = Elf::ELFMAG2;
            header.e_ident[Elf::EI_MAG3] = Elf::ELFMAG3;
            header.e_ident[Elf::EI_CLASS] = Elf::ELFCLASS64;
            header.e_ident[Elf::EI_DATA] = Elf::ELFDATA2LSB;
            header.e_ident[Elf::EI_VERSION] = Elf::EV_CURRENT;
            header.e_type = Elf::ElfType::Exec;
            header.e_machine = Elf::ELFMACHINE;
            header.e_version = Elf::EV_CURRENT;
            header.e_entry = CODE_BASE;
            header.e_phoff = offsetof(TestImage, phdrs);
            header.e_ehsize = sizeof(header);
            header.e_phentsize = sizeof(Elf::Elf64_Phdr);
            header.e_phnum = 2;

            image.phdrs[0] = {
                .p_type = Elf::ProgramType::Load,
                .p_flags = Elf::PF_R | Elf::PF_X,
                .p_offset = offsetof(TestImage, code),
                .p_vaddr = CODE_BASE,
                .p_paddr = 0,
                .p_filesz = sizeof(image.code),
                .p_memsz = PAGE + 16,
                .p_align = 1,
            };
            image.phdrs[1] = {
                .p_type = Elf::ProgramType::Load,
                .p_flags = Elf::PF_R | Elf::PF_W,
                .p_offset = offsetof(TestImage, data),
                .p_vaddr = DATA_BASE,
                .p_paddr = 0,
                .p_filesz = sizeof(image.data),
                .p_memsz = PAGE + 32,
                .p_align = 1,
            };
            for (std::size_t i = 0; i < sizeof(image.code); ++i) {
                image.code[i] = static_cast<std::uint8_t>(0x80 + i);
                image.data[i] = static_cast<std::uint8_t>(0x40 + i);
            }
            return image;
        }

        struct MemoryBalance {
            Util::IrqRAIGaurd irq;
            const Stats::MemorySnapshot before = Stats::memory_snapshot();
            const std::uint64_t allocations_before = Memory::Pmm::g_ref_alloc;

            void check() const {
                CHECK(Stats::memory_snapshot().allocated_pages == before.allocated_pages);
                CHECK(Memory::Pmm::g_ref_alloc == allocations_before);
            }

            ~MemoryBalance() { check(); }
        };

        struct RegionSpace {
            Memory::AddrSpace::AddressSpace address {true};

            bool map_code_and_data() {
                using Memory::AddrSpace::VmemLocFlag;
                return address.include_new_vaddr_place(VmemLocFlag::CODE, CODE_BASE, 2 * PAGE, USER_RX)
                    && address.include_new_vaddr_place(VmemLocFlag::DATA, HIGH_DATA_BASE, 3 * PAGE, USER_RW_NX);
            }

            ~RegionSpace() { address.cleanup_address(); }
        };

        struct UserProcess {
            Util::IrqRAIGaurd irq;
            const std::uint16_t pid_before = x86::Proc::Process::total_pid;
            x86::Proc::Process::ProcessBlock process {"vma_test", true};

            struct Backing {
                std::uint64_t va;
                std::uint64_t pa;
                std::uint64_t bytes;
            };
            Backing backing[3] {};
            std::size_t backing_count = 0;

            UserProcess() = default;
            UserProcess(const UserProcess&) = delete;
            UserProcess& operator=(const UserProcess&) = delete;

            Vmm::PageDirectory& space() { return process.address_space.page_dir; }

            // Remember whole allocation runs: the PMM counts allocations,
            // rather than pages, so freeing each leaf individually is wrong.
            void remember(std::uint64_t va, std::uint64_t bytes) {
                const auto entry = entry_at(space(), va);
                if (!(entry & Vmm::PRESENT)) {
                    return;
                }
                for (std::size_t i = 0; i < backing_count; ++i) {
                    if (backing[i].va == va) {
                        return;
                    }
                }
                CHECK(backing_count < 3);
                if (backing_count < 3) {
                    backing[backing_count++] = {va, entry & Vmm::PADDR_MASK, bytes};
                }
            }

            std::uint64_t map_stack() {
                const auto pa = Memory::Pmm::alloc(USER_STACK_SIZE / PAGE);
                if (pa != 0) {
                    Vmm::map(*space().pml4, pa, USER_STACK_BOTTOM, USER_STACK_SIZE, USER_RW_NX);
                    remember(USER_STACK_BOTTOM, USER_STACK_SIZE);
                }
                return pa;
            }

            auto load(TestImage& image, std::size_t size = sizeof(TestImage)) {
                auto result = Elf::elf_load(&image, size, &process);
                // Also capture partial mappings if a later segment fails.
                // The image is a trusted test fixture, even in rejection cases.
                for (const auto& phdr : image.phdrs) {
                    if (phdr.p_type != Elf::ProgramType::Load || phdr.p_memsz == 0) {
                        continue;
                    }
                    const auto base = Util::Align::align_down(phdr.p_vaddr, PAGE);
                    const auto end = Util::Align::align_up(phdr.p_vaddr + phdr.p_memsz, PAGE);
                    remember(base, end - base);
                }
                return result;
            }

            // This fixture also installs stack mappings directly through VMM,
            // so it tracks and releases their backing runs itself.
            static void free_private_tables(Vmm::PageMap& table, unsigned level = 4) {
                if (level == 1) {
                    return; // Backing runs are released separately.
                }
                const std::size_t limit = level == 4 ? 256 : 512;
                for (std::size_t i = 0; i < limit; ++i) {
                    const auto entry = table.entries[i];
                    if (!(entry & Vmm::PRESENT)) {
                        continue;
                    }
                    const auto pa = entry & Vmm::PADDR_MASK;
                    auto* child = reinterpret_cast<Vmm::PageMap*>(pa + Limine::get_hhdm());
                    free_private_tables(*child, level - 1);
                    Memory::Pmm::free(pa, 1);
                    table.entries[i] = 0;
                }
            }

            ~UserProcess() {
                for (std::size_t i = 0; i < backing_count; ++i) {
                    Vmm::unmap(*space().pml4, backing[i].va, backing[i].bytes);
                    Memory::Pmm::free(backing[i].pa, backing[i].bytes / PAGE);
                }
                while (auto* region = process.address_space.vmem.pop_head()) {
                    delete region;
                }
                free_private_tables(*space().pml4);
                Memory::Pmm::free(space().pml4_pa, 1);
                space() = {};
                x86::Proc::Process::total_pid = pid_before;
            }
        };

        struct ActiveSpace {
            const std::uint64_t previous = Vmm::read_cr3();
            explicit ActiveSpace(Vmm::PageDirectory& space) { Vmm::load_cr3(space.pml4_pa); }
            ~ActiveSpace() { Vmm::load_cr3(previous); }
            ActiveSpace(const ActiveSpace&) = delete;
            ActiveSpace& operator=(const ActiveSpace&) = delete;
        };

        bool bytes_equal(const std::uint8_t* a, const std::uint8_t* b, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) {
                if (a[i] != b[i]) {
                    return false;
                }
            }
            return true;
        }

        bool all_zero(const std::uint8_t* bytes, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) {
                if (bytes[i] != 0) {
                    return false;
                }
            }
            return true;
        }

        constexpr std::uint64_t ELF_POISON_PAGES = 16;

        std::uint64_t poison_free_run(std::uint64_t pages = ELF_POISON_PAGES) {
            // Seed reused memory so a missing loader memset cannot pass just
            // because QEMU supplied initially zeroed RAM. Leave room for the
            // segment allocations and the intervening page-table allocations.
            const auto pa = Memory::Pmm::alloc(pages);
            if (pa != 0) {
                LibC::memset(reinterpret_cast<void*>(pa + Limine::get_hhdm()), 0xA5, pages * PAGE);
                Memory::Pmm::free(pa, pages);
            }
            return pa;
        }
    }

    TEST_CASE("a user address space shares kernel tables and starts without user mappings", "[vma]") {
        MemoryBalance balance;
        UserProcess fixture;
        auto& space = fixture.space();
        CHECK(fixture.process.address_space.vmem.empty());
        CHECK(space.pml4_pa != Vmm::g_kernel_page_directory.pml4_pa);
        for (std::size_t i = 0; i < 256; ++i) {
            CHECK((space.pml4->entries[i] & (Vmm::PRESENT | Vmm::USER | Vmm::WRITEABLE))
                  == (Vmm::PRESENT | Vmm::USER | Vmm::WRITEABLE));
        }
        for (std::size_t i = 256; i < 512; ++i) {
            CHECK(space.pml4->entries[i] == Vmm::g_kernel_page_directory.pml4->entries[i]);
            CHECK((space.pml4->entries[i] & Vmm::USER) == 0);
        }
        CHECK_FALSE(entry_at(space, CODE_BASE) & Vmm::PRESENT);
        CHECK_FALSE(entry_at(space, USER_STACK_BOTTOM) & Vmm::PRESENT);
    }

    TEST_CASE("the user stack fits below the canonical boundary with a heap guard page", "[vma][userstack]") {
        CHECK(USER_STACK_TOP < Vmm::USER_ADDR_END);
        CHECK(USER_STACK_TOP % PAGE == 0);
        CHECK(USER_STACK_BOTTOM % PAGE == 0);
        CHECK(USER_STACK_TOP - USER_STACK_BOTTOM == USER_STACK_SIZE);
        CHECK(USER_STACK_SIZE >= PAGE);
        CHECK(USER_HEAP_END + PAGE == USER_STACK_BOTTOM);
        CHECK(USER_ALLOC_BASE >= PAGE);
        CHECK(USER_ALLOC_BASE < USER_HEAP_END);
    }

    TEST_CASE("user_address_top identifies the mapped stack for a new user thread", "[vma][userstack]") {
        MemoryBalance balance;
        UserProcess fixture;
        constexpr auto poison_pages = (USER_STACK_SIZE + THREAD_KERNEL_SIZE) / PAGE + 1;
        const auto dirty_pa = poison_free_run(poison_pages);
        REQUIRE(dirty_pa != 0);
        struct UserThread {
            x86::Proc::Thread::ThreadBlock thread;
            ~UserThread() { thread.exit(); }
        } user {{"vma thread", &fixture.process, nullptr, nullptr}};
        REQUIRE(user.thread.user_address_top.has_value());
        const auto top = *user.thread.user_address_top;
        const auto base = top - USER_STACK_SIZE;
        fixture.remember(base, USER_STACK_SIZE);
        CHECK(top == USER_STACK_TOP);
        CHECK(user.thread.m_process == &fixture.process);
        CHECK(user.thread.registers.rsp == top - sizeof(std::uint64_t));
        CHECK(user.thread.registers.rsp % 16 == 8);
        CHECK((user.thread.registers.cs & 3) == 3);
        CHECK((user.thread.registers.ss & 3) == 3);

        const auto pa = Vmm::user_va_to_pa(fixture.space(), base);
        REQUIRE(pa.has_value());
        CHECK(*pa >= dirty_pa && *pa + USER_STACK_SIZE <= dirty_pa + poison_pages * PAGE);
        CHECK(all_zero(reinterpret_cast<const std::uint8_t*>(*pa + Limine::get_hhdm()), USER_STACK_SIZE));
        const auto expected_sp_pa = *pa + USER_STACK_SIZE - sizeof(std::uint64_t);
        CHECK(Vmm::user_va_to_pa(fixture.space(), user.thread.registers.rsp) == expected_sp_pa);
        CHECK_FALSE(Vmm::user_va_to_pa(fixture.space(), base - PAGE));
        CHECK_FALSE(Vmm::user_va_to_pa(fixture.space(), top));
        check_user_path(fixture.space(), user.thread.registers.rsp, USER_RW_NX);

        ActiveSpace active(fixture.space());
        CHECK(Vmm::user_va_to_pa(reinterpret_cast<void*>(user.thread.registers.rsp)) == expected_sp_pa);
        CHECK_FALSE(Vmm::user_va_to_pa(user.thread.rsp0));
    }

    TEST_CASE("the first two user stacks occupy the initial VM slots with a guard between them", "[vma][userstack][cleanup]") {
        MemoryBalance balance;
        struct StackProcess {
            const std::uint16_t pid_before = x86::Proc::Process::total_pid;
            x86::Proc::Process::ProcessBlock process {"stack slots", true};
            ~StackProcess() {
                process.address_space.cleanup_address();
                x86::Proc::Process::total_pid = pid_before;
            }
        } fixture;

        auto& process = fixture.process;
        auto& address = process.address_space;
        ThreadBlock first {"first", &process, nullptr, nullptr};
        ThreadBlock second {"second", &process, nullptr, nullptr};
        constexpr auto second_top = USER_STACK_BOTTOM - PAGE;
        REQUIRE(address.vmem.size() == 2);

        // The VMA list is sorted from the lower stack to the higher one.
        auto region = address.vmem.begin();
        for (const auto* thread : {&second, &first}) {
            const auto top = thread == &first ? USER_STACK_TOP : second_top;
            const auto base = top - USER_STACK_SIZE;
            CHECK(thread->user_address_top == top);
            CHECK(thread->registers.rsp == top - sizeof(std::uint64_t));
            CHECK(region->m_location == Memory::AddrSpace::VmemLocFlag::STACK);
            CHECK(region->m_base == base);
            CHECK(region->m_length == USER_STACK_SIZE);
            check_user_path(address.page_dir, base, USER_RW_NX);
            CHECK(Vmm::user_va_to_pa(address.page_dir, base) == region->m_physical);
            CHECK(Vmm::user_va_to_pa(address.page_dir, top - 1) == region->m_physical + USER_STACK_SIZE - 1);
            CHECK_FALSE(Vmm::user_va_to_pa(address.page_dir, top));
            ++region;
        }
        CHECK_FALSE(Vmm::user_va_to_pa(address.page_dir, second_top - USER_STACK_SIZE - PAGE));

        process.exit();
        CHECK(address.vmem.empty());
        CHECK(address.page_dir.pml4 == nullptr);
        balance.check();
    }

    TEST_CASE("VMM maps every user stack page writable and non-executable with unmapped guards", "[vma][userstack]") {
        MemoryBalance balance;
        UserProcess fixture;
        const auto pa = fixture.map_stack();
        REQUIRE(pa != 0);
        for (std::uint64_t offset = 0; offset < USER_STACK_SIZE; offset += PAGE) {
            const auto va = USER_STACK_BOTTOM + offset;
            check_user_path(fixture.space(), va, USER_RW_NX);
            CHECK(Vmm::va_to_pa(fixture.space(), va) == pa + offset);
        }
        CHECK(Vmm::va_to_pa(fixture.space(), USER_STACK_TOP - 1) == pa + USER_STACK_SIZE - 1);
        CHECK_FALSE(entry_at(fixture.space(), USER_STACK_BOTTOM - PAGE) & Vmm::PRESENT);
        CHECK_FALSE(entry_at(fixture.space(), USER_STACK_TOP) & Vmm::PRESENT);
        CHECK_FALSE(entry_at(fixture.space(), USER_HEAP_END) & Vmm::PRESENT);
        CHECK_FALSE(entry_at(fixture.space(), CODE_BASE) & Vmm::PRESENT);
    }

    TEST_CASE("CPU writes through user stack addresses reach the correct physical bytes", "[vma][userstack]") {
        MemoryBalance balance;
        UserProcess fixture;
        const auto pa = fixture.map_stack();
        REQUIRE(pa != 0);
        const std::uint64_t offsets[] = {0, PAGE - 1, PAGE, USER_STACK_SIZE / 2, USER_STACK_SIZE - 1};
        auto* physical = reinterpret_cast<volatile std::uint8_t*>(pa + Limine::get_hhdm());
        ActiveSpace active(fixture.space());
        for (std::size_t i = 0; i < 5; ++i) {
            auto* user = reinterpret_cast<volatile std::uint8_t*>(USER_STACK_BOTTOM + offsets[i]);
            *user = static_cast<std::uint8_t>(0x31 + i);
            CHECK(physical[offsets[i]] == static_cast<std::uint8_t>(0x31 + i));
        }
    }

    TEST_CASE("unmapping a stack page preserves its neighbors and executable mappings", "[vma][userstack][exec]") {
        MemoryBalance balance;
        UserProcess fixture;
        auto image = make_image();
        auto loaded = fixture.load(image);
        REQUIRE(loaded.has_value());
        const auto pa = fixture.map_stack();
        REQUIRE(pa != 0);
        const auto code_entry = entry_at(fixture.space(), CODE_BASE);
        const auto hole = USER_STACK_BOTTOM + PAGE;
        Vmm::unmap(*fixture.space().pml4, hole, PAGE);
        CHECK_FALSE(entry_at(fixture.space(), hole) & Vmm::PRESENT);
        CHECK(Vmm::va_to_pa(fixture.space(), hole - 1) == pa + PAGE - 1);
        CHECK(Vmm::va_to_pa(fixture.space(), hole + PAGE) == pa + 2 * PAGE);
        CHECK(entry_at(fixture.space(), CODE_BASE) == code_entry);
    }

    TEST_CASE("elf_load returns image bounds and maps code and data with distinct permissions", "[vma][exec]") {
        MemoryBalance balance;
        UserProcess fixture;
        auto image = make_image();
        auto loaded = fixture.load(image);
        REQUIRE(loaded.has_value());
        CHECK(reinterpret_cast<std::uintptr_t>(loaded->entry) == image.header.e_entry);
        CHECK(loaded->base == CODE_BASE);
        CHECK(loaded->end == DATA_BASE + image.phdrs[1].p_memsz);
        CHECK(loaded->phdrs_addr == 0);
        CHECK(loaded->phdr_count == 2);
        CHECK(loaded->phdr_size == sizeof(Elf::Elf64_Phdr));
        for (std::uint64_t offset : {0ul, PAGE}) {
            check_user_path(fixture.space(), CODE_BASE + offset, Vmm::PRESENT | Vmm::USER);
            check_user_path(fixture.space(), DATA_BASE + offset, USER_RW_NX);
        }
        CHECK_FALSE(entry_at(fixture.space(), CODE_BASE - PAGE) & Vmm::PRESENT);
        CHECK_FALSE(entry_at(fixture.space(), CODE_BASE + 2 * PAGE) & Vmm::PRESENT);
        CHECK_FALSE(entry_at(fixture.space(), DATA_BASE + 2 * PAGE) & Vmm::PRESENT);
        CHECK_FALSE(entry_at(fixture.space(), USER_STACK_BOTTOM) & Vmm::PRESENT);
    }

    TEST_CASE("elf_load returns the mapped address of the complete program header table", "[vma][exec]") {
        MemoryBalance balance;
        UserProcess fixture;
        auto image = make_image();
        // Place the table in the data segment, with an unaligned virtual base,
        // so neither image_base + e_phoff nor a page-aligned address is correct.
        image.phdrs[1].p_offset = 0;
        image.phdrs[1].p_vaddr = DATA_BASE + 0x123;
        image.phdrs[1].p_filesz = image.header.e_phoff + sizeof(image.phdrs);
        auto loaded = fixture.load(image);
        REQUIRE(loaded.has_value());
        CHECK(loaded->phdrs_addr == image.phdrs[1].p_vaddr + image.header.e_phoff);
        const auto pa = Vmm::va_to_pa(fixture.space(), loaded->phdrs_addr);
        CHECK(bytes_equal(reinterpret_cast<const std::uint8_t*>(pa + Limine::get_hhdm()),
                          reinterpret_cast<const std::uint8_t*>(image.phdrs), sizeof(image.phdrs)));
    }

    TEST_CASE("elf_load does not return a program header table that extends into BSS", "[vma][exec]") {
        MemoryBalance balance;
        UserProcess fixture;
        auto image = make_image();
        image.phdrs[1].p_offset = 0;
        image.phdrs[1].p_filesz = image.header.e_phoff + sizeof(image.phdrs) - 1;
        auto loaded = fixture.load(image);
        REQUIRE(loaded.has_value());
        CHECK(loaded->phdrs_addr == 0);
    }

    TEST_CASE("elf_load copies file bytes and clears BSS and page padding", "[vma][exec]") {
        MemoryBalance balance;
        UserProcess fixture;
        auto image = make_image();
        const auto dirty_pa = poison_free_run();
        REQUIRE(dirty_pa != 0);
        auto loaded = fixture.load(image);
        REQUIRE(loaded.has_value());
        // Region metadata can consume the first page of the poisoned run.
        const auto code_pa = Vmm::va_to_pa(fixture.space(), CODE_BASE);
        CHECK(code_pa >= dirty_pa && code_pa + 2 * PAGE <= dirty_pa + ELF_POISON_PAGES * PAGE);
        for (const auto& phdr : image.phdrs) {
            const auto pa = Vmm::va_to_pa(fixture.space(), phdr.p_vaddr);
            auto* bytes = reinterpret_cast<const std::uint8_t*>(pa + Limine::get_hhdm());
            auto* source = reinterpret_cast<const std::uint8_t*>(&image) + phdr.p_offset;
            CHECK(bytes_equal(bytes, source, phdr.p_filesz));
            CHECK(all_zero(bytes + phdr.p_filesz, 2 * PAGE - phdr.p_filesz));
        }
    }

    TEST_CASE("elf_load copies an unaligned segment across a page boundary", "[vma][exec]") {
        MemoryBalance balance;
        UserProcess fixture;
        auto image = make_image();
        image.phdrs[0].p_vaddr += PAGE - 8;
        image.header.e_entry = image.phdrs[0].p_vaddr;
        const auto dirty_pa = poison_free_run();
        REQUIRE(dirty_pa != 0);
        auto loaded = fixture.load(image);
        REQUIRE(loaded.has_value());
        CHECK(loaded->base == image.phdrs[0].p_vaddr);
        const auto base_pa = Vmm::va_to_pa(fixture.space(), CODE_BASE);
        CHECK(base_pa >= dirty_pa && base_pa + 3 * PAGE <= dirty_pa + ELF_POISON_PAGES * PAGE);
        auto* bytes = reinterpret_cast<const std::uint8_t*>(base_pa + Limine::get_hhdm());
        CHECK(all_zero(bytes, PAGE - 8));
        CHECK(bytes_equal(bytes + PAGE - 8, image.code, sizeof(image.code)));
        CHECK(all_zero(bytes + PAGE + 8, 2 * PAGE - 8));
        CHECK(Vmm::va_to_pa(fixture.space(), CODE_BASE + PAGE) == base_pa + PAGE);
        check_user_path(fixture.space(), CODE_BASE + 2 * PAGE, Vmm::PRESENT | Vmm::USER);
    }

    TEST_CASE("elf_load maps a BSS-only segment without file bytes", "[vma][exec]") {
        MemoryBalance balance;
        UserProcess fixture;
        auto image = make_image();
        image.phdrs[1].p_filesz = 0;
        image.phdrs[1].p_offset = sizeof(image);
        REQUIRE(poison_free_run() != 0);
        auto loaded = fixture.load(image);
        REQUIRE(loaded.has_value());
        const auto pa = Vmm::va_to_pa(fixture.space(), DATA_BASE);
        CHECK(all_zero(reinterpret_cast<const std::uint8_t*>(pa + Limine::get_hhdm()), 2 * PAGE));
        check_user_path(fixture.space(), DATA_BASE + PAGE, USER_RW_NX);
    }

    TEST_CASE("elf_load ignores non-LOAD segments", "[vma][exec]") {
        MemoryBalance balance;
        UserProcess fixture;
        auto image = make_image();
        image.phdrs[1].p_type = Elf::ProgramType::Null;
        image.phdrs[1].p_offset = ~std::uint64_t{0};
        auto loaded = fixture.load(image);
        REQUIRE(loaded.has_value());
        CHECK(loaded->end == CODE_BASE + image.phdrs[0].p_memsz);
        CHECK_FALSE(entry_at(fixture.space(), DATA_BASE) & Vmm::PRESENT);
    }

    TEST_CASE("elf_load rejects malformed images before installing any segment", "[vma][exec]") {
        MemoryBalance balance;
        UserProcess fixture;
        // In particular, a bad second LOAD must not leave the first mapped.
        for (unsigned scenario = 0; scenario < 8; ++scenario) {
            auto image = make_image();
            std::size_t size = sizeof(image);
            switch (scenario) {
                case 0: size = sizeof(Elf::Elf64_Header) - 1; break;
                case 1: image.header.e_ident[Elf::EI_MAG0] = 0; break;
                case 2: image.header.e_phoff = sizeof(image); break;
                case 3: image.phdrs[1].p_filesz = image.phdrs[1].p_memsz + 1; break;
                case 4: image.phdrs[1].p_offset = sizeof(image); break;
                case 5: image.phdrs[1].p_vaddr = CODE_BASE + PAGE; break;
                case 6: image.phdrs[1].p_vaddr = 0; break;
                case 7: image.header.e_entry = DATA_BASE + image.phdrs[1].p_memsz; break;
            }
            const auto before = Stats::memory_snapshot().allocated_pages;
            auto loaded = fixture.load(image, size);
            REQUIRE_FALSE(loaded.has_value());
            CHECK(loaded.error() == Elf::ElfLoadError::Invalid);
            CHECK_FALSE(entry_at(fixture.space(), CODE_BASE) & Vmm::PRESENT);
            CHECK_FALSE(entry_at(fixture.space(), DATA_BASE) & Vmm::PRESENT);
            CHECK(Stats::memory_snapshot().allocated_pages == before);
        }
    }

    TEST_CASE("two processes keep code, data, and user stacks isolated at identical addresses", "[vma][userstack][exec]") {
        MemoryBalance balance;
        UserProcess first;
        UserProcess second;
        auto image = make_image();
        REQUIRE(first.load(image).has_value());
        REQUIRE(second.load(image).has_value());
        REQUIRE(first.map_stack() != 0);
        REQUIRE(second.map_stack() != 0);
        for (const auto va : {CODE_BASE, DATA_BASE, USER_STACK_BOTTOM}) {
            const auto first_pa = Vmm::user_va_to_pa(first.space(), va);
            const auto second_pa = Vmm::user_va_to_pa(second.space(), va);
            REQUIRE(first_pa.has_value());
            REQUIRE(second_pa.has_value());
            CHECK(*first_pa != *second_pa);
        }
        for (const auto va : {DATA_BASE, USER_STACK_TOP - sizeof(std::uint64_t)}) {
            {
                ActiveSpace active(first.space());
                *reinterpret_cast<volatile std::uint64_t*>(va) = 0x1111222233334444;
            }
            {
                ActiveSpace active(second.space());
                *reinterpret_cast<volatile std::uint64_t*>(va) = 0xAAAABBBBCCCCDDDD;
            }
            {
                ActiveSpace active(first.space());
                CHECK(*reinterpret_cast<volatile std::uint64_t*>(va) == 0x1111222233334444);
            }
            {
                ActiveSpace active(second.space());
                CHECK(*reinterpret_cast<volatile std::uint64_t*>(va) == 0xAAAABBBBCCCCDDDD);
            }
        }
    }

    TEST_CASE("address space cleanup frees user code and data and clears the region list", "[vma][cleanup]") {
        MemoryBalance balance;
        RegionSpace fixture;
        auto& address = fixture.address;
        REQUIRE(fixture.map_code_and_data());
        REQUIRE(address.vmem.size() == 2);
        CHECK(Stats::memory_snapshot().allocated_pages > balance.before.allocated_pages);
        check_user_path(address.page_dir, CODE_BASE, USER_RX);
        check_user_path(address.page_dir, HIGH_DATA_BASE + 2 * PAGE, USER_RW_NX);

        address.cleanup_address();
        CHECK(address.vmem.empty());
        CHECK(address.page_dir.pml4 == nullptr);
        CHECK(address.page_dir.pml4_pa == 0);
        balance.check();
        // The fixture destructor calls cleanup again, then balance is checked again.
    }

    TEST_CASE("cleanup frees partially unmapped code without touching another address space", "[vma][cleanup]") {
        MemoryBalance balance;
        RegionSpace survivor;
        REQUIRE(survivor.map_code_and_data());
        const auto code_pa = Vmm::user_va_to_pa(survivor.address.page_dir, CODE_BASE);
        const auto data_pa = Vmm::user_va_to_pa(survivor.address.page_dir, HIGH_DATA_BASE);
        REQUIRE(code_pa.has_value());
        REQUIRE(data_pa.has_value());
        *reinterpret_cast<std::uint8_t*>(*code_pa + Limine::get_hhdm()) = 0xa5;

        MemoryBalance survivor_balance;
        RegionSpace exiting;
        REQUIRE(exiting.map_code_and_data());
        Vmm::unmap(*exiting.address.page_dir.pml4, CODE_BASE, PAGE);
        CHECK_FALSE(Vmm::user_va_to_pa(exiting.address.page_dir, CODE_BASE));
        REQUIRE(Vmm::user_va_to_pa(exiting.address.page_dir, CODE_BASE + PAGE).has_value());

        ActiveSpace active(survivor.address.page_dir);
        auto* data = reinterpret_cast<volatile std::uint8_t*>(HIGH_DATA_BASE);
        *data = 0x5a;
        exiting.address.cleanup_address();

        CHECK(exiting.address.vmem.empty());
        CHECK(exiting.address.page_dir.pml4 == nullptr);
        REQUIRE(Vmm::read_cr3() == survivor.address.page_dir.pml4_pa);
        REQUIRE(Vmm::user_va_to_pa(survivor.address.page_dir, CODE_BASE) == code_pa);
        REQUIRE(Vmm::user_va_to_pa(survivor.address.page_dir, HIGH_DATA_BASE) == data_pa);
        CHECK(*reinterpret_cast<const volatile std::uint8_t*>(CODE_BASE) == 0xa5);
        CHECK(*data == 0x5a);
        survivor_balance.check();
    }

}
