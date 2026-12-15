# TwoKernel

A hobbyist monolithic kernel written in c++. Trying to be posix style.

# Tooling

See [Tooling.md](Tooling.md) for building, testing, debugging, and profiling.

The `TwoOs>` console accepts PS/2 keyboard input with a US layout, Shift,
Caps Lock, Num Lock, Backspace, and Tab. Enter completes a line; Ctrl+U erases
the pending line and Ctrl+W erases the previous word. It currently displays
and consumes lines without executing commands.

The framebuffer TTY buffers completed lines for `read_input()`. Kernel readers
can select raw input with `set_input_mode(false, false)` to receive control
characters and VT navigation sequences without echo. Input is nonblocking;
userspace terminal file descriptors and signal handling remain unimplemented.

# Resources

Limine-c++-template:
https://codeberg.org/Limine/limine-cxx-template/src/branch/trunk/limine.conf

# Roadmap

## Completed

### 01 — Boot & C++ runtime
- [x] Limine config + base revision check
- [x] C++ global constructor invocation
- [x] `hcf` halt routine
- [x] Linker script

### 02 — Output & logging
- [x] Framebuffer driver
- [x] Flanterm-backed TTY
- [x] `klog` printf-style kernel logger
- [x] Minimal libc (memset/memcpy/strlen, etc.)

### 03 — CPU descriptors & interrupts
- [x] GDT load
- [x] IDT + ISR stubs
- [x] Exception handlers
- [x] PIC remap + IRQ mask scaffolding

### 04 — Memory
- [x] PMM with free-list allocator
- [x] VMM: 4-level paging, kernel HHDM mapping, kernel section mapping with NX, EFER.NX, CR3 load
- [x] Reclaim `bootloader_reclaimable` memory after VMM init (stub exists, not wired into `kmain`)

## 05 — Scheduling
- [x] `Thread`/`Task` struct (registers, kernel stack, state)
- [x] Context switch in asm (save/restore GPRs, RFLAGS, RIP, RSP)
- [x] Ready queue + round-robin scheduler
- [x] Timer-driven preemption (PIC timer ISR → `schedule()`)
- [x] `sleep`/wait queues, blocking primitives
- [x] Idle thread

## 06 — Userspace
- [x] User CS/DS/TSS in GDT, IST stacks
- [x] Per-process address space (clone kernel-half PML4 entries into new pagemap)
- [x] User page mapping flags (USER bit) in VMM
- [x] ELF64 loader (program headers → mmap into address space)
- [x] `iretq`-based ring 3 entry
- [x] Syscall entry: SYSCALL/SYSRET, MSR setup (STAR/LSTAR/SFMASK)
- [?] Initial syscall set (write, exit, getpid, mmap, brk)
    ### 06 - Impl userspace memory
        - [x] Kernel heap (`kmalloc`/`kfree`, slab or bump-then-free-list on top of PMM)
        - [?] Set up proper vaddr class for user process 
        - [?] Makes it so that process has an allocate function 
        - [?] Set up regions for where the start/end of the VM region are
        - [?] Set up where user threads points to the user vaddr rather than kernel
        - [ ] Set up process file descriptors (0, 1, 2)
        - [ ] Make an Init process
- [x] PS/2 keyboard input connected to the framebuffer TTY

### 06 - Impl User Programs
- [ ] Set up some user programs like ls, cat, echo
- [ ] Set up User Shell 
- [ ] Set up User syscalls: Fork, exec, wait


## 07 — IPC
- [ ] Pipes or message ports
- [ ] Shared memory regions (VMM API for shared mappings)
- [ ] Signals or equivalent async notification
- [ ] Synchronization primitives exposed to userspace (futex-like)

## 08 — Virtual File System
- [ ] VFS node abstraction (`vnode`/`inode`, ops table)
- [ ] Mountpoint + path resolution
- [ ] In-memory `tmpfs` as first backend
- [ ] File descriptor table per process
- [ ] `open`/`read`/`write`/`close`/`stat` syscalls
- [ ] A real disk FS (FAT32 or ext2) and a block driver (AHCI/virtio-blk) when ready

