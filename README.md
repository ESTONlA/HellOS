# HellOS

HellOS 0.3 is an original freestanding i386 operating system for virtual machines.
It has its own BIOS bootloader, protected-mode kernel, hardware drivers, memory
allocator, native desktop and small text filesystem. No host OS, desktop toolkit
or external runtime is needed inside the guest.

## Run HellOS 0.3

Double-click **Run HellOS.bat**. It uses the project-local QEMU runtime in the
ignored .vm directory, 64 MiB of guest RAM and a separate writable virtual data
disk. The boot disk runs in snapshot mode. No virtual network or host shared
folders are enabled.

The desktop has a live clock, real memory/file statistics, native application dock,
window controls and a working terminal. Drag title bars to move windows, drag the
left/right/bottom edges to resize and use the colour controls to minimize, maximize
or close. Select the app icon in the dock to reopen or restore it.

- Terminal: the original interactive HellOS shell.
- Files: browse, preview and delete text files.
- Settings: system information and a wallpaper selector. Choose Autumn, Galaxy or
  the built-in gradient. The selected wallpaper is saved when the data disk is writable.
- Notes: edit text with the physical keyboard; Save (or Ctrl+S) writes notes.txt.

Previous versions are retained:

    powershell -File run.ps1 -Version 0.2
    powershell -File run.ps1 -Legacy

For an independent serial console:

    powershell -File run.ps1 -Serial

## Virtual machine disks

| VM | Boot disk |
| --- | --- |
| QEMU | build/0.3/HellOS.img |
| VirtualBox | build/0.3/HellOS.vdi |
| VMware | build/0.3/HellOS.vmdk |
| Hyper-V (Generation 1) | build/0.3/HellOS.vhd |

Choose legacy BIOS (not UEFI), 64 MiB or more RAM, and IDE as the boot disk
controller. Use a VBE-capable video adapter for graphics. QEMU is the tested runtime;
the other supported disk formats are not independently tested in their own
hypervisors. Do not write the disk image to a physical drive.

The normal launcher creates data/HellOS-data.img if it does not exist and preserves
the existing file. For another VM, an equivalent dedicated 16 MiB data disk can be
created with tools/create_data.py; attach it as the primary controller's second IDE
disk. Do not use any existing unrelated disk as the data disk.

## Build

Existing Windows toolchain: Python 3 and GNU GCC/binutils from
C:/msys64/mingw64/bin. Double-click **Build HellOS.bat**, or run:

    powershell -File build.ps1

An alternate compiler directory can be supplied:

    powershell -File build.ps1 -Toolchain C:/msys64/mingw64/bin

The build assembles the boot stages and kernel entry, compiles all kernel C in
freestanding i386 mode, links at physical 0x10000 and validates the boot/stage
markers. It packages the native desktop atlas and built-in wallpapers into the
16 MiB boot disk under build/0.3/. It also creates a VHD; if qemu-img is available,
it creates and byte-compares VDI and VMDK containers. The Python build supports
--raw-only. Close any running 0.3 VM before rebuilding its image. Older VM images
and the 0.3 data disk are not overwritten by the boot image build.

## Commands

| Command | Purpose |
| --- | --- |
| help | list the commands |
| about / version | operating system information |
| uptime | real elapsed PIT timer time |
| mem | managed and available physical memory |
| memtest / fscheck / selftest | live allocator and filesystem checks |
| storage | current storage status |
| ls | list files |
| cat NAME | read a text file |
| write NAME TEXT | write or replace a text file |
| rm NAME | remove a file |
| echo TEXT | print text |
| clear | clear the terminal |
| reboot / halt | restart or stop the guest |

Try:

    selftest
    write hello.txt Hello from HellOS
    cat hello.txt
    ls
    rm hello.txt

The filesystem supports 24 text files with up to 31 characters in a filename and
1023 bytes of text per file. With a verified, writable HellOS data disk, it uses two
checksummed banks; the previous bank is not modified during a commit. Without one,
storage is volatile RAM. The physical allocator only manages valid, page-aligned,
E820-reported usable RAM between 1 MiB and 256 MiB.

## Layout

    boot/                BIOS stages, E820, A20, GDT, VBE detection
    kernel/              protected-mode entry, core C kernel and linker script
      framebuffer.c      clipped raster renderer, font, backbuffer, present
      desktop.c          native window manager, cursor, dock, clock and menu
      apps.c             terminal, files, notes and settings
      wallpaper.c        native wallpaper decoder and selection
      console.c          terminal cell buffer and COM1 mirror
      devices.c          interrupt controller, timer, keyboard and PS/2 mouse
      memory.c           E820-backed physical page allocator
      ata.c              IDE sector I/O
      ramfs.c            text filesystem and data-disk banks
      rtc.c              hardware real-time clock
      shell.c            command interpreter
    include/hellos/      kernel subsystem headers
    assets/              packed wallpapers and desktop atlas
    tests/               executable VM regression tests
    tools/               build, artwork conversion, and VM disk packaging
    build/0.3/           generated 0.3 boot stages, kernel and VM disks
    build/0.2/           previous 0.2 VM disks (preserved)
    data/                persistent guest data disk (not source)
    .vm/                 local QEMU runtime (not source)

Stage 1 is 512 bytes and loads stage 2 from eight sectors beginning at LBA1.
Stage 2 loads 127 sectors beginning at LBA9 into physical 0x10000, validates the
entry marker, retrieves E820 memory information and negotiates VBE. Wide modes
are preferred, with 4:3 and 24-bit RGB fallbacks. If VBE is unavailable, the
legacy VGA/COM1 console remains available. The initialized kernel binary must
remain at most 65024 bytes until the loader grows.

The desktop draws directly into an allocated software backbuffer and presents
to the linear video memory. It uses no OS GUI library. COM1 remains independent
from whichever native app has physical keyboard focus.

## Regressions

    python tests/boot_modes_03.py
    python tests/wallpaper_smoke.py
    python tools/package_vm.py --selftest

The earlier vm_smoke.py, vbe_smoke.py and desktop_smoke.py suites cover the
legacy versions. The 0.3 video matrix boots a real guest in wide standard VGA,
Cirrus VGA and no-VGA configurations. VM tests use isolated disk snapshots; do
not use your live data disk for experimentation.

## Next milestones

- Virtual memory/paging, a kernel heap, scheduler and isolated user programs.
- More native apps, filesystem browser improvements and additional display modes.
- A separate UEFI boot path.

0.3 is a single-address-space, ring-0 prototype. It is not yet a general-purpose
desktop operating system, has no networking and does not run Windows/Linux
applications. It is intended for VM experimentation.
