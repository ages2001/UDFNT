# UDFWIN 1.4 — UDF file system for DOS, Windows 1.x / 2.x / 3.x / 95 / 98 / ME

The complete manual of the DOS and Windows 1.x – ME part. **[README.md](README.md)** has the short
overview, the installation and the Windows NT part (`udfwin.sys`, `bin/NT`), which was
called UDFNT up to 1.1.

UDFWIN brings **UDF** (Universal Disk Format, ECMA-167 / OSTA UDF), the file system of DVDs,
Blu-ray discs, packet-written CD-R/RW and UDF-formatted USB sticks and disks, to older
systems. Reading **and writing** are supported:

* **Versions:** UDF 1.02, 1.50, 2.00, 2.01, 2.50 and 2.60
* **Partition types:** physical (type 1), virtual (**VAT**, UDF 1.50 and 2.00+; write-once
  CD-R / DVD-R / BD-R), **sparable** (sparing tables; CD-RW / DVD-RW) and **metadata** (UDF
  2.50+, with the mirror file)
* **Files:** file entries and extended file entries, ICB strategies 4 and 4096, short / long
  / extended allocation descriptors and their chains (AED), small files embedded in the ICB,
  OSTA compressed Unicode names (8 / 16 / 254 / 255)
* **Logical block size:** 512, 1024, 2048, 4096 bytes; 512 / 2048 / 4096-byte sectors
* **Names:** long names (Windows 95/98/ME) and **8.3 names** made the way the UDF
  specification describes (`LONGNA#3A0.TXT`, not `LONGNA~1`; the same name in DOS and
  Windows), Turkish and the other code pages (437, 850, 852, 857, 860, 863, 865, 866)
* **Writing:** creating, writing, growing / shrinking, deleting, renaming and moving files,
  creating / removing directories, attributes (read-only, hidden, system, archive), date /
  time; the free space bitmap and the metadata bitmap, the integrity descriptor (LVID)
  open / closed
* **Mounted read-only:** VAT (write-once) volumes, volumes that were not closed (open LVID),
  volumes written by a newer UDF version, write-protected media

UDFWIN is one of the four WINDRV packages, each in its own repository and usable alone or
together with the others:

| Package | What it drives |
|---------|----------------|
| [**WINDISK**](https://github.com/ages2001/WINDISK)   | IDE, SATA AHCI and NVMe disks, IDE/AHCI CD/DVD drives, SD card readers and eMMC |
| [**WINUSB**](https://github.com/ages2001/WINUSB)    | USB host controllers and devices, PS/2 mouse and keyboard, touchpads, USB4 / Thunderbolt |
| [**WINAUDIO**](https://github.com/ages2001/WINAUDIO) | HD Audio, AC'97 and the Intel audio DSP (SST / SOF), General MIDI synthesizer, Sound Blaster 16 emulation for DOS programs |
| [**UDFWIN**](https://github.com/ages2001/UDFWIN)    | the UDF file system (DVD, Blu-ray, packet-written CDs, UDF disks), read and write |

---

## Supported systems

| System | UDFWIN |
|--------|------|
| MS-DOS 3.10 – 8.0, FreeDOS | UDF volumes (`UDFWIN.EXE`) |
| Windows 1.0x, 2.x (real mode) | UDF volumes (`UDFWIN.EXE`) |
| Windows/386 2.x | not tried |
| Windows 3.0, 3.1, WfW 3.11 | UDF volumes as network drives (`UDFWIN.EXE`) |
| Windows 95 / 98 / ME | UDF with long names (`UDFWIN.VXD`, IFS Manager file system driver) (§3) |
| Windows NT 3.1 – Server 2003, XP x64 | `udfwin.sys` and its tools (`bin/NT`, see README.md) |

## Repository layout

```
bin/DOS     DOS: the driver, its 32-bit core, tools, installer and uninstaller (also all
            Windows 1.0x / 2.x need)
bin/WIN3X   Windows 3.0, 3.1 and Windows for Workgroups 3.11
bin/WIN9X   Windows 95, 98 and ME (Plug and Play drivers and their INF files: the folder
            to give to "Have Disk" / "Update Driver")
dos9x       the source code of this part (see "Building"); the NT part is in src, boot,
            fmt, chk, inst and tools
bin/NT      Windows NT 3.1 – Server 2003 and XP x64 (see README.md)
```

Files used by several systems are in each of their folders. The installer is run from
`bin\DOS`; it takes the files of the other systems from the folders next to it, so the
`bin` tree has to stay together (copy all of it to a floppy or a directory).

| Folder | Files |
|--------|-------|
| `bin/DOS` | `INSTUDF.EXE`, `MANUAL.TXT`, `README.TXT`, `UNINUDF.EXE`, `UDFWIN.EXE` |
| `bin/WIN3X` | `WINGRP.EXE`, `UDFWIN.TXT` |
| `bin/WIN9X` | `WINGRP.EXE`, `UDFWIN.TXT`, `UDFWIN.VXD` |

## 1. Files

| File | Folder | Purpose |
|------|--------|---------|
| `UDFWIN.EXE`  | DOS | DOS network redirector (INT 2Fh 11h), memory resident (DOS, Windows 1.0x–3.11) |
| `INSTUDF.EXE` | DOS | installer (from DOS or from a DOS box of Windows 95/98/ME) |
| `UNINUDF.EXE` | DOS | uninstaller |
| `README.TXT`  | DOS | the short README (code page 437) |
| `MANUAL.TXT`  | DOS | this manual (code page 437) |
| `WINGRP.EXE`  | WIN3X, WIN9X | creates the Program Manager / Start menu group at the next start of Windows |
| `UDFWIN.TXT`  | WIN3X, WIN9X | this manual for Notepad ("Read Me" item of the group) |
| `UDFWIN.VXD`  | WIN9X | Windows 95 / 98 / ME file system driver (IFS Manager FSD), static VxD |

## 2. DOS and Windows 1.0x–3.11: UDFWIN.EXE

`UDFWIN.EXE` is loaded in AUTOEXEC.BAT **after MSCDEX or SHSUCDX** (any CD-ROM redirector
with the MSCDEX interface; `LH` / `LOADHIGH` loads it into upper memory). At start it scans

* the CD / DVD / BD drives of the CD-ROM redirector (MSCDEX, SHSUCDX; WINDISK's `WINCD.SYS`,
  WINUSB's `WINUCD.SYS` or any CD-ROM device driver): a drive with a UDF disc appears as UDF
  under the redirector's letter, ISO 9660 discs stay with it. A disc change is noticed.
* BIOS disks (INT 13h extensions) and the disks of WINDISK / WINUSB (USB sticks, NVMe, SD):
  when the whole disk is UDF (superfloppy) or MBR / GPT partitions hold UDF, they get letters
  from the first free one (from x with `/L:x`).

Options:

| Option | Meaning |
|--------|---------|
| `/U`      | remove from memory |
| `/R`      | all volumes read-only |
| `/C:n`    | cache of n blocks (4–32, default 8) |
| `/L:x`    | the letters of UDF disks start at x |
| `/NOCD`   | do not look at CD / DVD / BD drives |
| `/NODISK` | do not look at disks |
| `/Q`      | quiet |

CONFIG.SYS needs `LASTDRIVE=Z` (the installer adds it when there is no LASTDRIVE line). DOS
3.10 and later; in Windows 3.x Standard and 386 Enhanced Mode the drives appear inside Windows
too (as network drives), and in Windows 1.0x / 2.x as well.

* **Long file names in DOS:** DOS does not pass the long file name functions (INT 21h
  AX=71xxh) to a redirector, so UDFWIN serves them itself for its drives, as Windows 95/98/ME
  do in their MS-DOS boxes: find first / next / close (714Eh, 714Fh, 71A1h, long and 8.3
  names, FILETIME or DOS times), open / create (716Ch, new files get their long names), make /
  remove / change directory (7139h, 713Ah, 713Bh), delete with wildcards (7141h), attributes
  and times (7143h), current directory (7147h), true name (7160h: full, 8.3 or long path),
  rename / move (7156h), volume information (71A0h: "UDF", case preserved), file information
  by handle (71A6h, 64-bit size), FILETIME / DOS time conversion (71A7h) and the free space
  of MS-DOS 7.1 (7303h). MS-DOS 7.1's COMMAND.COM (DIR, CD, MD, COPY, TYPE with quoted long
  names) and programs that use the LFN API (DOSLFN-aware programs, DJGPP, Open Watcom) see
  the long names. Other drives are passed on (DOSLFN can serve FAT drives at the same time).
* **Files beyond 4 GB:** the 64-bit file position of Enhanced DR-DOS and dosemu2
  (INT 21h AX=7142h, origin in CL, signed 64-bit offset at DS:DX) works for files on UDF
  drives: reading continues beyond 4 GB (Blu-ray video files). An ordinary seek (AH=42h)
  brings the position below 4 GB again; writing stays below 4 GB.
* **Unloading:** `UDFWIN /U` also works when other programs hooked INT 2Fh or INT 21h after
  UDFWIN, as long as they follow the IBM Interrupt Sharing Protocol (both handlers of UDFWIN
  have its header, so other programs can pass UDFWIN by too). The cache block is freed from
  upper memory too, whether UDFWIN was loaded high or not.
* Before it stays resident UDFWIN frees its environment and closes its file handles
  (standard input / output redirected to a file keep no file table entry), and gives its
  start-up code back: the resident part is its code and data only.

### Windows for Workgroups 3.11 and 32-bit file access

On Windows for Workgroups 3.11 UDF volumes are reached through `UDFWIN.EXE`, the same
real-mode redirector as on DOS and Windows 3.0 / 3.1: the drive appears inside Windows as a
network drive and File Manager, the common dialogs and DOS boxes use it. This works whether
or not WfW's **32-bit file access** is turned on: with it on, `VFAT` gives the FAT system
drive the protected-mode path while UDF drives keep going through `UDFWIN.EXE` (tested in
File Manager with `32BitFileAccess=on`, `vfat.386` and `ios.386` loaded and a UDF disk on
E:). So enable 32-bit file access for speed on your FAT drives if you like; it does not
interfere with UDF.

A native 32-bit (protected-mode) IFS file-system driver for UDF — what `UDFWIN.VXD` is on
Windows 95 / 98 / ME (§3) — is **not** provided for WfW 3.11. Its IFS Manager is the first
one Microsoft shipped and differs from the Windows 95 one that `UDFWIN.VXD` is built for:
IFSMgr answers on VMM device id `0484h`, not the `0040h` of Windows 95 and later; several of
its service ordinals differ (for example the BCS↔Unicode and time-zone helpers), the I/O
Supervisor's driver registration differs, and WfW 3.11's IFSMgr was built around `VFAT` and
the network redirector rather than third-party local file systems. `UDFWIN.VXD` now declares
DDB SDK version 3.0A so WfW 3.11 loads it instead of rejecting it as a damaged device file,
but on WfW 3.11 it finds that its IFS Manager is not the one it needs and does nothing; UDF
there is served by `UDFWIN.EXE`. (These device-id and ordinal values were found by running
WfW 3.11 under QEMU and reading its `IFSMGR.386` / `VFAT.386`; a future WfW-specific FSD
would remap them.)

## 3. Windows 95 / 98 / ME: UDFWIN.VXD

Loaded by `device=UDFWIN.VXD` in the `[386Enh]` section of `SYSTEM.INI` (the file is in
`WINDOWS\SYSTEM`). It is a file system driver of the IFS Manager and works on every drive of
the I/O Supervisor: IDE / SATA / SCSI / USB CD-DVD-BD drives (Windows' own drivers, WINDISK
and WINUSB), removable disks (USB sticks) and fixed disks.

* **Long names**, Unicode, `FindFirstFile`, `GetVolumeInformation` (file system name `UDF`,
  serial number, label), `GetDiskFreeSpace(Ex)`, `GetShortPathName`, sharing modes,
  `GetFileInformationByHandle`, DOS boxes (INT 21h)
* **Bridge discs** (ISO 9660 + UDF, e.g. DVD-Video): the UDF side is used (asked before
  CDFS); it also comes before Windows 98 / ME's own `UDF.VXD` (UDF 1.02 only, read-only)
* **Media change:** volume tracking checks the disc, another disc mounts the volume again
* For the MS-DOS mode of Windows 95 / 98 the installer adds `UDFWIN.EXE` to `DOSSTART.BAT`.
* USB sticks: WINUSB's port driver reports removable disks without FAT partitions as
  "removable drives", so a UDF-formatted USB stick gets a letter on Windows 98 / ME.

## 4. Installation

From DOS (or a DOS box of Windows 95/98/ME), from `bin\DOS` of this package:

    INSTUDF [directory] [/W:windir] [/NOWIN] [/O options]

* The files are copied into the directory (default: the newest Windows 3.x directory or
  `C:\WINDRV`).
* DOS / Windows 3.x: a `UDFWIN.EXE` line in AUTOEXEC.BAT after MSCDEX (without MSCDEX before
  the line that starts Windows), `LASTDRIVE=Z` in CONFIG.SYS when needed.
* Windows 95 / 98 / ME: `UDFWIN.VXD` → `WINDOWS\SYSTEM`, `device=UDFWIN.VXD` in SYSTEM.INI,
  `UDFWIN.EXE` in DOSSTART.BAT on Windows 95/98.
* The "UDFWIN" group (Read Me) is created in **Program Manager** on Windows 3.x and in the
  **Start menu** on Windows 95/98/ME at the next start of Windows. On Windows 3.x it also has
  an **Uninstall UDFWIN** item (a disk icon with a red cross): Windows closes, runs
  `UNINUDF.EXE /REBOOT` (a DOS program) and the computer restarts when it is done.
* Installing again does **not duplicate** lines or group items: old lines are removed and the
  new one written, a group item of the same name is deleted first.
* Everything after `/O` becomes options of UDFWIN.EXE (e.g. `INSTUDF /O /L:R`).

Uninstall: `UNINUDF [/K] [/W:windir] [/REBOOT]` — AUTOEXEC.BAT, CONFIG.SYS (LASTDRIVE if it was
added), DOSSTART.BAT, SYSTEM.INI, the groups and the files are restored (`/K`: the files
stay; `/REBOOT`: wait for a key and restart the computer, used by the Uninstall item). The
original of every changed file is saved once with the `.WNF` extension.

## 5. Building

Needed: **Open Watcom v2** (wcc, wcc386, wlink), **NASM** and **Python 3**.

```sh
export WATCOM=/opt/watcom          # the Open Watcom installation
cd dos9x
./build.sh                         # objects in ../obj, the files sorted into ../bin/DOS,
                                   # ../bin/WIN3X and ../bin/WIN9X (dos9x/bin-layout.txt)
```

`dos9x/udf` is the file system (`udfcore.c` reading, `udfwr.c` writing, shared by both
drivers), the DOS redirector (`udfdos.c`, `udfdos.asm`, `udfinit.c`) and the VxD
(`udfvxd.c`, `udfvxd.asm`); `dos9x/tools/winsetup.c` the installer, `dos9x/win/wingrp.c`
WINGRP.EXE, `dos9x/buildtools` the build helpers (`fixvxd.py`, `oslayout.py`). `udftest.c`
is a host test program: it reads, lists, writes and checks UDF images on Linux
(`gcc -o udftest udftest.c udfcore.c udfwr.c`).

Source files and documents are stored with CRLF line ends; `.gitattributes` keeps them so.

## 6. Tests

Verified in QEMU: DOS 6.22 and Windows 3.1 (MSCDEX with WINCD.SYS, DVD and Blu-ray images of
every UDF version and partition type; USB disks); MS-DOS 7.1 with JEMM386 or HIMEM alone,
OAKCDROM with SHSUCDX or MSCDEX (UDF CD, UDF disk with long names: DIR, CD, MD, COPY and
TYPE with long names, the 64-bit seek, `UDFWIN /U` and loading again, `LH`); Windows 95 and 98 with UDFWIN.VXD (CD / DVD /
BD in every variant, bridge discs, writing on a UDF USB disk checked with fsck and CRCs on the
host); INSTUDF / UNINUDF in DOS / Windows 3.1 without duplicate entries.

## 7. Limitations

* File sizes are 32-bit in the Windows 9x and plain DOS APIs: the first 4 GB of larger files
  are read (in DOS the 64-bit seek AX=7142h reaches the rest), writing goes up to 4 GB − 1
  byte.
* UDFWIN.EXE keeps about 70 KB resident (code, data, the stacks of its two handlers) plus
  the cache; load it high (`LH`) when upper memory is free.
* Discs in CD / DVD / BD drives are mounted read-only (writing to the drives needs packet
  writing software); UDF volumes on USB sticks, hard disks and SD cards are writable. VAT
  volumes are read-only on every medium.
* File locks (INT 21h 5Ch) are accepted but not enforced.
* Named streams and extended attributes are kept but not shown.
* On Windows 95 a USB stick without a FAT partition gets no letter (Windows 95's I/O
  Supervisor); CD / DVD and disks work.
* On Windows 95/98/ME names with Unicode letters that have no counterpart in the ANSI code
  page reach programs with `?`; such files open by their 8.3 names.
* On Windows for Workgroups 3.11 UDF is served by the real-mode `UDFWIN.EXE`, not by a
  protected-mode IFS driver; WfW 3.11's IFS Manager differs too much from the Windows 95 one
  `UDFWIN.VXD` targets (see §2, "Windows for Workgroups 3.11 and 32-bit file access").
* Windows ME was not tried.

## Version history

**1.4 (29 November 2026)** — the project was renamed from WINUDF to UDFWIN: the DOS redirector is
`UDFWIN.EXE` and the Windows 95 / 98 / ME driver `UDFWIN.VXD` (DDB version 1.4). The DOS and Windows
1.x – ME drivers are otherwise unchanged; the Windows NT part's changes (ReactOS setup / boot fixes)
are in [changelog.txt](changelog.txt).

**1.3 (22 November 2026)** — merged with UDFNT (now the Windows NT part, see [README.md](README.md) and
[changelog.txt](changelog.txt)); on WfW 3.11 `WINUDF.VXD` now loads (DDB SDK version 3.0A) instead of being
rejected as damaged, and the manual documents 32-bit file access there; the DOS and Windows
1.x – ME drivers are otherwise unchanged.


**1.2 (2 November 2026)**

Changelog:

- Program Manager (Windows 3.x): an **Uninstall WINUDF** item with a red cross on the disk icon (Windows closes, `UNINUDF /REBOOT` runs and restarts the computer). The banner lists the systems (DOS, Windows 1.x/2.x/3.x/95/98/ME).
- Windows 95/98/ME: programs on UDF discs (and WINUDF's own installer) no longer crash with 0xC0000005. The buffer of a read or write is locked before the driver starts: a page of the program's own image could be paged in from the same disc in the middle of the request, and the page-in then used the driver's block cache and transfer buffer, so the program got the data of the page-in.
- Extents of files written or filled are never longer than an extent can describe (just under 1 GB): a hole filled at once was one extent of any size (and its length overflowed into the type bits); merging blocks into the last extent can no longer overflow either.
- DOS: buffers are normalized before device transfers, so a 32 KB transfer never runs past the end of a 64 KB segment.
- Long file names: INT 21h 716Ch passes the caller's mode, attributes and action to DOS as they are (the create action was masked off); on DOS 3.x, which has no function 6Ch, the file is opened with function 3Dh (issues #9, #12).
- INT 21h 7142h accepts negative positions, like DOS's own seek (issue #11).
- The high dword of a file position beyond 4 GB is kept in the file's system file table entry (offset 07h, free for a redirector) instead of a table of eight entries: any number of open files can be beyond 4 GB (issue #10).
- Before staying resident, handles 0-19 are closed without looking at the job file table (issue #8).
- Unloading follows interrupt handlers whose IISP header has a jump of any kind before the 'KB' signature (issue #7).
- The texts of WINUDF.EXE, the VxD and the documentation name Windows 1.0 to ME.


**1.1 (26 October 2026)**

Changelog:

- Added long file names in DOS: WINUDF.EXE answers the long file name API of MS-DOS 7 (INT 21h AX=71xxh: find first / next, open / create, attributes, rename, delete, directories, short / long name, file times), so DIR, COPY and other programs of MS-DOS 7.x show and use the long names of UDF disks; free space (7303h) and 64-bit file positions (7142h) for files of 4 GB and more.
- WINUDF.EXE is a regular DOS program that can be loaded high (`LH`), about 70 KB resident; its interrupt handlers follow the IBM interrupt sharing protocol, so it unloads (`/U`) after other TSRs that hooked the same interrupts.
- Works next to SHSUCDX (UDF DVDs of SHSUCDX's drives) and MSCDEX.
- Fixed unloading and the "already loaded" check.
- Fixed Windows 98 freezing on UDF disks in partitions Windows 9x calls unformatted (they are read through the BIOS path now).
- Fixed the "disk structure is corrupted" error when copying folders to UDF disks in Windows 98.
- Fixed WritePrivateProfileString (INI files) and Explorer writing desktop.ini hanging on UDF drives in Windows 95/98/ME: WINUDF.VXD answers the drive IOCTLs (removable, remote, drive map) itself.
- Added writing to Windows 10 UDF 2.60 disks (metadata bitmap embedded in its file entry).
- The volume is written and closed when the disk is removed safely.
- Added MS-DOS 7.0, 7.1, 8.0 and FreeDOS support; the installer puts WINUDF.EXE into AUTOEXEC.BAT there too (only Windows 95/98/ME use DOSSTART.BAT).
- The documentation is split into [README.md](README.md) (overview, installation) and this manual (all details).

**1.0 (12 October 2026)** — first release: UDF 1.02–2.60 read / write, `WINUDF.EXE` for DOS
and Windows 1.0x–3.11, `WINUDF.VXD` for Windows 95 / 98 / ME.

**1.0 update (14 October 2026):** the package is split into `bin/DOS`, `bin/WIN3X` and
`bin/WIN9X`; English documentation.
