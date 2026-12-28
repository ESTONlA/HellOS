# HellOS

HellOS 0.2 is an original, freestanding x86 operating system for virtual machines.
It has its own two-stage BIOS loader, protected-mode kernel, hardware drivers,
memory allocator, VBE graphics framebuffer, native desktop and RAM filesystem.
No host OS, desktop toolkit or external runtime is needed inside the guest.

## Run HellOS 0.2

On this computer, double-click **Run HellOS.bat**.
The launcher uses the local QEMU runtime in the ignored .vm directory, obtained
from the Windows distributor linked by https://www.qemu.org/download/ and checked
against its published SHA-512. No system-wide QEMU installation is needed.
QEMU uses 64 MiB guest RAM, software emulation, IDE snapshot storage, a relative
PS/2 mouse and keyboard, and no virtual network or host shared folders.

Click a desktop shortcut to open an app. Drag window title bars to move, drag
the left/right/bottom borders to resize, and use the title buttons to minimize,
maximize, restore or close. The taskbar restores minimized apps. The menu offers
the same apps and confirmed guest restart/halt.

- Terminal: the actual original shell, including all commands listed below.
- Files: select a RAM file to preview it, navigate pages, or confirm deletion.
- Notes: type and edit with the physical keyboard; Save (or Ctrl+S) writes
  notes.txt to the actual RAM filesystem. Reload reads from RAM.
- System: actual resolution, timer uptime, memory totals and RAM file count.

The original 0.1 VM disks remain in build/ unchanged. To run that version:

    powershell -File run.ps1 -Legacy

For an independent serial console:

    powershell -File run.ps1 -Serial

To use another VM:

| VM | Virtual disk |
| --- | --- |
| QEMU | build/0.2/HellOS.img |
| VirtualBox | build/0.2/HellOS.vdi |
| VMware | build/0.2/HellOS.vmdk |
| Hyper-V (Generation 1) | build/0.2/HellOS.vhd |

Create an x86 or x86-64 VM, select legacy BIOS (not UEFI), 64 MiB or more RAM, and
attach the existing virtual disk to an IDE controller as the boot disk. For
graphics, use a video adapter that supports a VBE linear framebuffer.
The disk images have been boot-tested in QEMU; other hypervisors have not been
independently tested. The disk is a prototype, not an installer or a physical
disk image for your PC. Do not write it to a real drive.

## Build

Existing Windows toolchain: Python 3 and the GNU GCC/binutils from
C:/msys64/mingw64/bin. Double-click **Build HellOS.bat**, or run:

    python tools/build.py

An alternate compiler directory can be supplied:

    python tools/build.py --toolchain C:/msys64/mingw64/bin

The build assembles the boot stages and kernel entry, compiles all kernel C in
freestanding i386 mode, links at physical 0x10000 and validates the boot/stage
markers. It outputs the 16 MiB raw disk and fixed VHD under build/0.2/.
If qemu-img is available it creates and byte-compares VDI and VMDK containers too.
Use --raw-only to produce just the raw image. Close any running 0.2 VM before
rebuilding its disk image. The original 0.1 disks are not overwritten.

## Commands

| Command | Purpose |
| --- | --- |
| help | list the commands |
| about / version | operating system information |
| uptime | real elapsed PIT timer time |
| mem | managed and available physical memory |
| memtest / fscheck / selftest | actual allocator and RAM filesystem checks |
| ls | list RAM files |
| cat NAME | read a RAM file |
| write NAME TEXT | write or replace a RAM file |
| rm NAME | remove a RAM file |
| echo TEXT | print text |
| clear | clear the terminal |
| reboot / halt | restart or stop the guest |

Try:

    selftest
    write hello.txt Hello from HellOS
    cat hello.txt
    ls
    rm hello.txt

The RAM filesystem is intentionally volatile: files are lost on reboot. It
supports 24 text files with up to 31 characters in a filename and 1023 bytes of
text per file. The physical allocator manages only valid, page-aligned,
E820-reported usable RAM between 1 MiB and 256 MiB.

## Layout

    boot/                BIOS stages, E820, A20, GDT, VBE detection
    kernel/              protected-mode entry, core C kernel and linker script
      framebuffer.c      clipped raster renderer, font, backbuffer, present
      desktop.c          native window manager, cursor, taskbar and menu
      apps.c             terminal, files, notes and system information
      console.c          actual terminal cell buffer and COM1 mirror
      devices.c          interrupt controller, timer, keyboard and PS/2 mouse
      memory.c           E820-backed physical page allocator
      ramfs.c            volatile RAM filesystem
      shell.c            command interpreter
    include/hellos/      kernel subsystem headers
    tests/               executable VM regression tests
    tools/               build and disk packaging
    build/0.2/           generated 0.2 boot stages, kernel and VM disks
    build/               previous 0.1 disk images (preserved)
    .vm/                 local QEMU runtime (not source)

Stage 1 is 512 bytes and loads stage 2 from eight sectors beginning at LBA1.
Stage 2 loads 127 sectors beginning at LBA9 into physical 0x10000, validates the
entry marker, retrieves E820 memory information, optionally copies the BIOS 8x16
font, and negotiates VBE. It prefers 1024x768x32 or 800x600x32; supported
24-bit RGB modes are also accepted. Framebuffer metadata is passed at 0x6000.
If VBE is unavailable, the console remains available via the legacy VGA/COM1
path. The initialized kernel binary must remain <=65024 bytes until the loader
grows. BSS is explicitly zeroed; the linker verifies it stays below the reserved
stack region.

The desktop draws directly into an allocated software backbuffer and presents
to the linear video memory. It uses no OS GUI library. Dirty frames are
limited to 25 FPS, with PIT-driven uptime display updates. COM1 remains
independent from whichever app has physical keyboard focus.

## Regressions

    python tests/vm_smoke.py
    python tests/vbe_smoke.py
    python tests/desktop_smoke.py --screenshot build/0.2/HellOS-desktop-full.png
    python tools/package_vm.py --selftest

QEMU tests use snapshot disks and no virtual network. They boot a real guest,
exercise COM1 and real PS/2 keyboard/mouse events, check timer and memory, verify
native window operations, type and save a Notes file, and confirm GUI deletion
through the shell. The video matrix checks standard VGA 32bpp, Cirrus 24bpp, and
no-VGA fallback. Every test shuts down only its own QEMU instance.

## Next milestones

- Persistent storage: a disk controller driver and on-disk filesystem.
- Virtual memory/paging, a kernel heap, scheduler, and isolated user programs.
- More native apps, filesystem browser improvements and additional display modes.
- A separate UEFI boot path.

0.2 is a single-address-space, ring-0 prototype. It is not yet a general-purpose
desktop operating system, has no networking or persistent writable storage, and
does not run Windows/Linux applications. It is intended for VM experimentation.

