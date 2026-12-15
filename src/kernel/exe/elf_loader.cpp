#include"exe/elf_loader.hpp"
#include "arch/x86-64/proc/process.hpp"
#include "exe/elf.hpp"
#include "libc/string.hpp"
#include "memory/vmm.hpp"
#include "util/align.hpp"
#include <cstddef>
#include <cstdint>

using namespace x86::Proc::Process;

namespace Exe::Elf {
    bool elf_check_file(const Elf64_Header& elf_hdr) {
        if (elf_hdr.e_ident[EI_MAG0] != ELFMAG0) {
            return false;
        }

        if (elf_hdr.e_ident[EI_MAG1] != ELFMAG1) {
            return false;
        }
        
        if (elf_hdr.e_ident[EI_MAG2] != ELFMAG2) {
            return false;
        }
        
        if (elf_hdr.e_ident[EI_MAG3] != ELFMAG3) {
            return false;
        }
        
        return true;
    }

    bool elf_check_supported(const Elf64_Header& elf_hdr) {
        if (elf_hdr.e_ident[EI_CLASS] != ELFCLASS64) {
            return false;
        }

        if (elf_hdr.e_ident[EI_DATA] != ELFDATA2LSB) {
            return false;
        }
        
        if (elf_hdr.e_machine != ELFMACHINE) {
            return false;
        }

        if (elf_hdr.e_type != ElfType::Exec && elf_hdr.e_type != ElfType::Rel) {
            return false;
        }

        if (elf_hdr.e_phnum >= 512) {
            return false;   
        }

        if (elf_hdr.e_phentsize >= 512) {
            return false;
        }

        if (elf_hdr.e_phoff >= UINT32_MAX) {
            return false;
        }        

        return true;
    } 
    
    // TODO make sure to add Process and VFS
    std::expected<LoadedElf, ElfLoadError> elf_load(void* data, std::size_t size, ProcessBlock* space) {
        if (data == nullptr || space == nullptr || size < sizeof(Elf64_Header)) {
            return std::unexpected(ElfLoadError::Invalid);
        }

        const auto ehdr = reinterpret_cast<Elf64_Header*>(data); 

        if (!elf_check_file(*ehdr)) {
            return std::unexpected(ElfLoadError::Invalid);
        }


        if (!elf_check_supported(*ehdr)) {
            return std::unexpected(ElfLoadError::Invalid);
        }

        if (ehdr->e_phentsize < sizeof(Elf64_Phdr) ||
            ehdr->e_phoff > size ||
            ehdr->e_phnum > (size - ehdr->e_phoff) / ehdr->e_phentsize) {
            return std::unexpected(ElfLoadError::Invalid);
        }

        std::uint64_t image_base {};
        bool base_found = false;
        std::uint64_t image_end {};
        std::uint64_t prev_page_end {};
        std::uint64_t phdrs_addr {};
        const auto phdrs_size = static_cast<std::uint64_t>(ehdr->e_phnum) * ehdr->e_phentsize;
        auto* bytes = reinterpret_cast<std::uint8_t*>(data);

        for (std::size_t i = 0; i < ehdr->e_phnum; i++) {
            auto phdr = reinterpret_cast<Elf64_Phdr*>(bytes + ehdr->e_phoff + i * ehdr->e_phentsize);

            if (phdr->p_type != ProgramType::Load) {
                continue;
            }

            if (phdr->p_filesz > phdr->p_memsz) {
                return std::unexpected(ElfLoadError::Invalid);
            }

            if (phdr->p_offset > size || phdr->p_filesz > size - phdr->p_offset) {
                return std::unexpected(ElfLoadError::Invalid);
            }

            if (phdr->p_memsz == 0) {
                continue;
            }

            if (phdr->p_vaddr < Memory::Vmm::PAGE_SIZE ||
                phdr->p_vaddr >= Memory::Vmm::USER_ADDR_END ||
                phdr->p_memsz > Memory::Vmm::USER_ADDR_END - phdr->p_vaddr) {
                return std::unexpected(ElfLoadError::Invalid);
            }

            const std::uint64_t page_start = Util::Align::align_down(phdr->p_vaddr, Memory::Vmm::PAGE_SIZE);
            const std::uint64_t page_end = Util::Align::align_up(phdr->p_vaddr + phdr->p_memsz, Memory::Vmm::PAGE_SIZE);

            if (base_found && page_start < prev_page_end) {
                return std::unexpected(ElfLoadError::Invalid);
            }
            prev_page_end = page_end;

            if (!base_found) {
                image_base = phdr->p_vaddr;
                base_found = true;
            }

            if (phdr->p_vaddr + phdr->p_memsz > image_end) {
                image_end = phdr->p_vaddr + phdr->p_memsz;
            }

            if (ehdr->e_phoff >= phdr->p_offset) {
                const auto offset = ehdr->e_phoff - phdr->p_offset;
                if (offset <= phdr->p_filesz && phdrs_size <= phdr->p_filesz - offset) {
                    phdrs_addr = phdr->p_vaddr + offset;
                }
            }
        }

        if (!base_found || ehdr->e_entry < image_base || ehdr->e_entry >= image_end) {
            return std::unexpected(ElfLoadError::Invalid);
        }

        auto& page_dir = space->address_space.page_dir;

        for (std::size_t i = 0; i < ehdr->e_phnum; i++) {
            auto phdr = reinterpret_cast<Elf64_Phdr*>(bytes + ehdr->e_phoff + i * ehdr->e_phentsize);
            
            if (phdr->p_type != ProgramType::Load || phdr->p_memsz == 0) {
                continue;
            }


            std::uint64_t flags = Memory::Vmm::PRESENT | Memory::Vmm::USER;
            if (phdr->p_flags & PF_W) {
                flags |= Memory::Vmm::WRITEABLE;
            }

            if (!(phdr->p_flags & PF_X)) {
                flags |= Memory::Vmm::NX;
            }

            const std::uint64_t page_offset = phdr->p_vaddr % Memory::Vmm::PAGE_SIZE;
            const std::uint64_t aligned_base = phdr->p_vaddr - page_offset;
            const std::uint64_t aligned_size = Util::Align::align_up(phdr->p_memsz + page_offset, Memory::Vmm::PAGE_SIZE);
            const auto location = (phdr->p_flags & PF_X) ? Memory::AddrSpace::VmemLocFlag::CODE : Memory::AddrSpace::VmemLocFlag::DATA;

            auto allocation = space->allocate(
                location, 
                reinterpret_cast<void*>(aligned_base), 
                aligned_size, 
                flags);
            if (!allocation) {
                return std::unexpected(ElfLoadError::NoMemory);
            }

            const auto user_base = *allocation;
            if (user_base != aligned_base) {
                return std::unexpected(ElfLoadError::Invalid);
            }

            for (std::uint64_t offset = 0; offset < aligned_size; offset += Memory::Vmm::PAGE_SIZE) {
                const auto pa = Memory::Vmm::va_to_pa(page_dir, user_base + offset);
                auto* dst = reinterpret_cast<void*>(pa + Limine::get_hhdm());
                LibC::memset(dst, 0, Memory::Vmm::PAGE_SIZE);
            }

            std::uint64_t copied = 0;
            while (copied < phdr->p_filesz) {
                const auto user_addr = user_base + page_offset + copied;
                const auto pa = Memory::Vmm::va_to_pa(page_dir, user_addr);
                
                auto* dst = reinterpret_cast<void*>(pa + Limine::get_hhdm());

                const auto available = Memory::Vmm::PAGE_SIZE - user_addr % Memory::Vmm::PAGE_SIZE;
                const auto remaining = phdr->p_filesz - copied;
                const auto count = remaining < available ? remaining : available;

                LibC::memcpy(dst, bytes + phdr->p_offset + copied, count);
                copied += count;
            }
        }

        return LoadedElf {
            .entry = reinterpret_cast<void (*)(void*)>(ehdr->e_entry),
            .base = image_base,
            .end = image_end,
            .phdrs_addr = phdrs_addr,
            .phdr_count = ehdr->e_phnum,
            .phdr_size = ehdr->e_phentsize,
        };
    }
}
